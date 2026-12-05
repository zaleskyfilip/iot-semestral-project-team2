#include "network.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "secrets.h"
#include "sensors.h"

namespace {

constexpr uint32_t kWifiRetryMs = 30000UL;
constexpr uint32_t kRtcResyncMs = 6UL * 60UL * 60UL * 1000UL;
constexpr uint32_t kRtcRetryMs = 30000UL;

char liveNums[kSensorCount][16];
char batchNums[kTelemetryBatchLimit][kSensorCount][16];

uint32_t lastWifiBeginMs = 0;
bool wifiUpLogged = false;
bool rtcSynced = false;
uint32_t lastRtcSyncMs = 0;
uint32_t lastRtcAttemptMs = 0;

bool apiIsHttps() {
  return strncmp(API_BASE_URL, "https://", 8) == 0;
}

bool makeUrl(char* out, size_t outLen, const char* suffix) {
  int wrote = snprintf(out, outLen, "%s%s", API_BASE_URL, suffix);
  return wrote > 0 && (size_t)wrote < outLen;
}

void formatTimestamp(uint32_t epoch, char* out, size_t outLen) {
  time_t stamp = (time_t)epoch;
  struct tm broken {};
  if (gmtime_r(&stamp, &broken) == nullptr) {
    snprintf(out, outLen, "1970-01-01T00:00:00Z");
    return;
  }
  strftime(out, outLen, "%Y-%m-%dT%H:%M:%SZ", &broken);
}

void writeMeasurements(JsonObject measurements, const TelemetrySample& sample, char nums[][16]) {
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    const char* key = sensorIdToJsonKey(static_cast<SensorId>(i));
    float val = sample.values[i];
    if ((sample.validMask & static_cast<uint8_t>(1u << i)) == 0 || !isfinite(val)) {
      measurements[key] = nullptr;
      continue;
    }
    snprintf(nums[i], 16, "%.1f", val);
    measurements[key] = serialized(nums[i]);
  }
}

bool parseHm(const char* text, uint16_t& minuteOut) {
  if (text == nullptr) {
    return false;
  }
  int hour = 0;
  int minute = 0;
  if (sscanf(text, "%d:%d", &hour, &minute) != 2) {
    return false;
  }
  if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
    return false;
  }
  minuteOut = (uint16_t)(hour * 60 + minute);
  return true;
}

bool readI32(JsonVariant value, int& out) {
  if (value.is<int>()) {
    out = value.as<int>();
    return true;
  }
  if (value.is<long>()) {
    out = (int)value.as<long>();
    return true;
  }
  return false;
}

void readU16Field(JsonVariant value, uint16_t& dest) {
  int number = 0;
  if (!readI32(value, number)) {
    return;
  }
  if (number < 0) {
    number = 0;
  }
  if (number > 65535) {
    number = 65535;
  }
  dest = (uint16_t)number;
}

bool parseDeviceConfig(JsonObject obj, DeviceConfig& cfg) {
  cfg = makeDefaultDeviceConfig();
  JsonVariant version = obj["configVersion"];
  if (version.is<uint32_t>()) {
    cfg.configVersion = version.as<uint32_t>();
  } else {
    int asInt = 0;
    if (!readI32(version, asInt) || asInt < 0) {
      return false;
    }
    cfg.configVersion = (uint32_t)asInt;
  }

  OperatingMode mode = OperatingMode::StandardOffice;
  if (!operatingModeFromString(obj["operatingMode"].as<const char*>(), mode)) {
    return false;
  }
  cfg.operatingMode = mode;

  readU16Field(obj["sendIntervalSec"], cfg.sendIntervalSec);
  int tz = 0;
  if (readI32(obj["timezoneOffsetMin"], tz)) {
    if (tz < -720) {
      tz = -720;
    }
    if (tz > 840) {
      tz = 840;
    }
    cfg.timezoneOffsetMin = (int16_t)tz;
  }

  JsonObject masks = obj["masks"].as<JsonObject>();
  if (!masks.isNull()) {
    for (uint8_t i = 0; i < kSensorCount; ++i) {
      const char* key = sensorIdToJsonKey(static_cast<SensorId>(i));
      SensorMask mask = SensorMask::ACTIVE;
      if (sensorMaskFromString(masks[key].as<const char*>(), mask)) {
        cfg.masks[i] = mask;
      }
    }
  }

  JsonObject thresholds = obj["thresholds"].as<JsonObject>();
  if (!thresholds.isNull()) {
    readU16Field(thresholds["co2Warn"], cfg.co2Warn);
    readU16Field(thresholds["co2Crit"], cfg.co2Crit);
    readU16Field(thresholds["co2VentOk"], cfg.co2VentOk);
    readU16Field(thresholds["luxMin"], cfg.luxMin);
  }

  if (obj["schedule"].is<JsonArray>()) {
    uint8_t count = 0;
    for (JsonObject slot : obj["schedule"].as<JsonArray>()) {
      if (count >= kScheduleCapacity) {
        break;
      }
      uint16_t fromMin = 0;
      uint16_t toMin = 0;
      OperatingMode slotMode = OperatingMode::StandardOffice;
      if (!parseHm(slot["from"].as<const char*>(), fromMin) || !parseHm(slot["to"].as<const char*>(), toMin) ||
          !operatingModeFromString(slot["mode"].as<const char*>(), slotMode)) {
        continue;
      }
      cfg.schedule[count].fromMin = fromMin;
      cfg.schedule[count].toMin = toMin;
      cfg.schedule[count].mode = slotMode;
      count++;
    }
    cfg.scheduleCount = count;
  }
  return true;
}

uint32_t readRemainingSec(JsonVariant value) {
  int number = 0;
  if (!readI32(value, number) || number < 0) {
    return 0;
  }
  return (uint32_t)number;
}

bool parseDownlink(const String& resp, Downlink& out) {
  out = Downlink{};
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, resp);
  if (err) {
    Serial.printf("downlink JSON %s\n", err.c_str());
    return false;
  }

  out.configChanged = doc["configChanged"] == true;
  out.serviceModeRemainingSec = 0;
  if (doc["config"].is<JsonObject>()) {
    JsonObject cfgObj = doc["config"].as<JsonObject>();
    out.serviceModeRemainingSec = readRemainingSec(cfgObj["serviceModeRemainingSec"]);
    if (out.configChanged) {
      out.hasConfig = parseDeviceConfig(cfgObj, out.config);
    }
  }

  if (doc["commands"].is<JsonArray>()) {
    for (JsonObject cmd : doc["commands"].as<JsonArray>()) {
      if (out.commandCount >= kMaxDownlinkCommands) {
        Serial.println("downlink command list truncated");
        break;
      }
      const char* action = cmd["action"].as<const char*>();
      if (action == nullptr || action[0] == '\0') {
        continue;
      }
      DownlinkCommand& dst = out.commands[out.commandCount];
      memset(&dst, 0, sizeof(dst));
      strncpy(dst.action, action, sizeof(dst.action) - 1);
      if (cmd["payload"].is<JsonObject>()) {
        OperatingMode mode = OperatingMode::StandardOffice;
        if (operatingModeFromString(cmd["payload"]["mode"].as<const char*>(), mode)) {
          dst.hasMode = true;
          dst.mode = mode;
        }
      }
      out.commandCount++;
    }
  }

  out.ok = true;
  return true;
}

int readHttp(WiFiClient& client, const char* url, const String* body, String& resp, const char* label) {
  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.printf("HTTP %s begin failed\n", label);
    return -1;
  }
  http.setReuse(false);
  http.setConnectTimeout(5000);
  http.setTimeout(8000);
  http.addHeader("x-api-key", API_KEY_EDGE);
  int code;
  if (body != nullptr) {
    http.addHeader("Content-Type", "application/json");
    code = http.POST(*body);
  } else {
    code = http.GET();
  }
  if (code == 200 || code == 201) {
    resp = http.getString();
  }
  http.end();
  if (code != 200 && code != 201) {
    Serial.printf("HTTP %s %d heap=%u max=%u\n", label, code, (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap());
  }
  return code;
}

bool exchange(const char* url, const String* body, Downlink& out, const char* label) {
  if (WiFi.status() != WL_CONNECTED) {
    return false;
  }
  String resp;
  int code = -1;
  if (apiIsHttps()) {
    WiFiClientSecure client;
    client.setInsecure();
    code = readHttp(client, url, body, resp, label);
  } else {
    WiFiClient client;
    code = readHttp(client, url, body, resp, label);
  }
  // Client and HTTPClient are destroyed above, so the TLS block is back in the
  // heap before the response document is parsed.
  if (code != 200 && code != 201) {
    return false;
  }
  if (!parseDownlink(resp, out)) {
    Serial.printf("HTTP %s JSON invalid\n", label);
  }
  return true;
}

void syncRtc() {
  time_t now = time(nullptr);
  if (now < (time_t)kMinValidEpoch) {
    return;
  }
  uint32_t ms = millis();
  if (rtcSynced && (uint32_t)(ms - lastRtcSyncMs) < kRtcResyncMs) {
    return;
  }
  if (!rtcSynced && lastRtcAttemptMs != 0 && (uint32_t)(ms - lastRtcAttemptMs) < kRtcRetryMs) {
    return;
  }
  lastRtcAttemptMs = ms;
  if (!rtcWriteEpoch(now)) {
    Serial.println("RTC write failed");
    return;
  }
  rtcSynced = true;
  lastRtcSyncMs = ms;
  Serial.printf("RTC write %lu\n", (unsigned long)now);
}

}  // namespace

void networkInit() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  lastWifiBeginMs = millis();
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  Serial.println("WiFi begin");
}

void networkUpdate() {
  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiUpLogged) {
      wifiUpLogged = true;
      Serial.printf("WiFi %s\n", WiFi.localIP().toString().c_str());
    }
  } else {
    if (wifiUpLogged) {
      wifiUpLogged = false;
      Serial.println("WiFi down");
    }
    uint32_t now = millis();
    if (lastWifiBeginMs == 0 || (uint32_t)(now - lastWifiBeginMs) >= kWifiRetryMs) {
      lastWifiBeginMs = now;
      Serial.println("WiFi reconnect");
      WiFi.disconnect(false, false);
      WiFi.begin(WIFI_SSID, WIFI_PASS);
    }
  }
  syncRtc();
}

bool networkIsOnline() {
  return WiFi.status() == WL_CONNECTED;
}

bool postTelemetry(const TelemetrySample& sample, const char* triggerStr, uint32_t configVersion, Downlink& outDownlink) {
  outDownlink = Downlink{};
  char url[256];
  if (!makeUrl(url, sizeof(url), "/telemetry")) {
    return false;
  }

  String body;
  body.reserve(384);
  {
    JsonDocument doc;
    doc["stationId"] = STATION_ID;
    char timestamp[24];
    formatTimestamp(sample.epoch, timestamp, sizeof(timestamp));
    doc["timestamp"] = timestamp;
    doc["mode"] = operatingModeToString(sample.mode);
    doc["trigger"] = (triggerStr != nullptr && triggerStr[0] != '\0') ? triggerStr : "periodic";
    doc["configVersion"] = configVersion;
    doc["batteryPct"] = sample.batteryPct;
    writeMeasurements(doc["measurements"].to<JsonObject>(), sample, liveNums);
    if (serializeJson(doc, body) == 0) {
      Serial.println("telemetry JSON empty");
      return false;
    }
  }

  return exchange(url, &body, outDownlink, "telemetry");
}

bool postTelemetryBatch(const TelemetrySample* records, uint8_t count, uint32_t configVersion, Downlink& outDownlink) {
  outDownlink = Downlink{};
  if (records == nullptr || count == 0) {
    return false;
  }
  if (count > kTelemetryBatchLimit) {
    count = kTelemetryBatchLimit;
  }
  char url[256];
  if (!makeUrl(url, sizeof(url), "/telemetry/batch")) {
    return false;
  }

  String body;
  body.reserve(4096);
  {
    JsonDocument doc;
    doc["stationId"] = STATION_ID;
    doc["configVersion"] = configVersion;
    JsonArray list = doc["records"].to<JsonArray>();
    for (uint8_t i = 0; i < count; ++i) {
      const TelemetrySample& sample = records[i];
      JsonObject row = list.add<JsonObject>();
      char timestamp[24];
      formatTimestamp(sample.epoch, timestamp, sizeof(timestamp));
      row["timestamp"] = timestamp;
      row["mode"] = operatingModeToString(sample.mode);
      row["trigger"] = "offline_sync";
      row["batteryPct"] = sample.batteryPct;
      writeMeasurements(row["measurements"].to<JsonObject>(), sample, batchNums[i]);
    }
    if (serializeJson(doc, body) == 0) {
      Serial.println("batch JSON empty");
      return false;
    }
  }

  return exchange(url, &body, outDownlink, "batch");
}

bool pollPending(uint32_t configVersion, Downlink& outDownlink) {
  outDownlink = Downlink{};
  char url[256];
  int wrote = snprintf(url, sizeof(url), "%s/control/pending?stationId=%s&configVersion=%lu", API_BASE_URL, STATION_ID,
                       (unsigned long)configVersion);
  if (wrote <= 0 || (size_t)wrote >= sizeof(url)) {
    return false;
  }
  return exchange(url, nullptr, outDownlink, "pending");
}
