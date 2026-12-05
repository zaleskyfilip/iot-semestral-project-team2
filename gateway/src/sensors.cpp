#include <Arduino.h>
#include <Wire.h>
#include <math.h>
#include <sys/time.h>

#include <BH1750.h>
#include <M5UnitUnified.h>
#include <M5UnitUnifiedENV.h>
#include <SensirionI2CSen5x.h>
#include <SensirionI2cScd4x.h>

#include "sensors.h"

namespace {

constexpr uint32_t kLightPeriodMs = 10000UL;
constexpr uint32_t kEnvPeriodMs = 30000UL;
constexpr uint32_t kGasPeriodMs = 30000UL;
constexpr uint32_t kFastRetryMs = 1000UL;
constexpr uint32_t kFastWindowMs = 180000UL;
constexpr uint8_t kAvgCap = 4;
constexpr uint8_t kBm8563Sec = 0x02;
constexpr uint8_t kBm8563Len = 7;

SensirionI2cScd4x scd4x;
SensirionI2CSen5x sen5x;
BH1750 lightMeter(DLIGHT);
m5::unit::UnitUnified envUnits;
m5::unit::UnitENV3 env3;

bool sensorsReady = false;
bool scdReady = false;
bool senReady = false;
bool lightReady = false;
bool shtReady = false;
bool qmpReady = false;

struct Channel {
  float window[kAvgCap];
  uint8_t count;
  uint8_t pos;
  float value;
  bool valid;
  bool ever;
};

Channel channels[kSensorCount];
SensorMask masks[kSensorCount];

struct Poll {
  uint32_t lastMs;
  bool armed;
};

Poll lightPoll{};
Poll envPoll{};
Poll scdPoll{};
Poll senPoll{};
bool warmupLatched = false;
uint32_t lightReadyAt = 0;

enum class ReadKind { Ok, Ignore, Error };

void clearChannel(Channel& channel) {
  channel.count = 0;
  channel.pos = 0;
  channel.value = NAN;
  channel.valid = false;
  channel.ever = false;
}

void loadDefaultMasks() {
  DeviceConfig defaults = makeDefaultDeviceConfig();
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    masks[i] = defaults.masks[i];
  }
}

bool i2cRead(uint8_t addr, uint8_t reg, uint8_t* buf, uint8_t len) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    return false;
  }
  uint8_t got = Wire.requestFrom(addr, len);
  if (got != len) {
    return false;
  }
  for (uint8_t i = 0; i < len; ++i) {
    buf[i] = (uint8_t)Wire.read();
  }
  return true;
}

bool i2cWrite(uint8_t addr, uint8_t reg, const uint8_t* buf, uint8_t len) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  for (uint8_t i = 0; i < len; ++i) {
    Wire.write(buf[i]);
  }
  return Wire.endTransmission() == 0;
}

bool bcdOk(uint8_t value) {
  return ((value >> 4) <= 9) && ((value & 0x0F) <= 9);
}

uint8_t bcdToBin(uint8_t value) {
  return (uint8_t)(((value >> 4) * 10) + (value & 0x0F));
}

uint8_t binToBcd(uint8_t value) {
  return (uint8_t)(((value / 10) << 4) | (value % 10));
}

bool isLeap(int year) {
  return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

bool validCivil(int year, int month, int day, int hour, int minute, int sec) {
  if (year < 1970 || year > 2099 || month < 1 || month > 12) {
    return false;
  }
  if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || sec < 0 || sec > 59) {
    return false;
  }
  static const uint8_t dim[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int maxDay = dim[month];
  if (month == 2 && isLeap(year)) {
    maxDay = 29;
  }
  return day >= 1 && day <= maxDay;
}

int64_t civilToEpoch(int year, int month, int day, int hour, int minute, int sec) {
  int64_t days = 0;
  for (int y = 1970; y < year; ++y) {
    days += isLeap(y) ? 366 : 365;
  }
  static const int mdays[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  for (int m = 1; m < month; ++m) {
    days += mdays[m];
    if (m == 2 && isLeap(year)) {
      days += 1;
    }
  }
  days += (int64_t)day - 1;
  return days * 86400LL + (int64_t)hour * 3600LL + (int64_t)minute * 60LL + sec;
}

bool epochToCivil(time_t epoch, int& year, int& month, int& day, int& hour, int& minute, int& sec, int& wday) {
  if (epoch < 0) {
    return false;
  }
  int64_t remaining = (int64_t)epoch;
  sec = (int)(remaining % 60);
  remaining /= 60;
  minute = (int)(remaining % 60);
  remaining /= 60;
  hour = (int)(remaining % 24);
  remaining /= 24;
  wday = (int)((remaining + 4) % 7);
  year = 1970;
  while (true) {
    int yearDays = isLeap(year) ? 366 : 365;
    if (remaining < yearDays) {
      break;
    }
    remaining -= yearDays;
    year += 1;
    if (year > 2099) {
      return false;
    }
  }
  static const int mdays[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  month = 1;
  for (; month <= 12; ++month) {
    int dim = mdays[month];
    if (month == 2 && isLeap(year)) {
      dim = 29;
    }
    if (remaining < dim) {
      break;
    }
    remaining -= dim;
  }
  day = (int)remaining + 1;
  return validCivil(year, month, day, hour, minute, sec);
}

void scanBus(TwoWire& bus, const char* name) {
  Serial.printf("[I2C] %s:", name);
  uint8_t found = 0;
  for (uint8_t addr = 1; addr < 127; ++addr) {
    bus.beginTransmission(addr);
    if (bus.endTransmission() == 0) {
      Serial.printf(" 0x%02X", addr);
      found += 1;
    }
  }
  if (found == 0) {
    Serial.print(" none");
  }
  Serial.println();
}

void limitBusClock(m5::unit::Component& component) {
  auto cfg = component.component_config();
  cfg.clock = I2C_FREQ_HZ;
  component.component_config(cfg);
}

bool pollDue(const Poll& poll, uint32_t normalMs, bool everValid) {
  if (!poll.armed) {
    return true;
  }
  uint32_t period = normalMs;
  if (!everValid && millis() < kFastWindowMs) {
    period = kFastRetryMs;
  }
  return (uint32_t)(millis() - poll.lastMs) >= period;
}

void stampPoll(Poll& poll) {
  poll.lastMs = millis();
  poll.armed = true;
}

void accept(SensorId id, float value) {
  Channel& channel = channels[static_cast<uint8_t>(id)];
  if (!isfinite(value)) {
    channel.valid = false;
    channel.value = NAN;
    return;
  }
  channel.window[channel.pos] = value;
  channel.pos = (uint8_t)((channel.pos + 1) % kAvgCap);
  if (channel.count < kAvgCap) {
    channel.count += 1;
  }
  float sum = 0.0f;
  for (uint8_t i = 0; i < channel.count; ++i) {
    sum += channel.window[i];
  }
  channel.value = sum / (float)channel.count;
  channel.valid = isfinite(channel.value);
  if (channel.valid) {
    channel.ever = true;
  }
}

void invalidate(SensorId id) {
  Channel& channel = channels[static_cast<uint8_t>(id)];
  channel.valid = false;
  channel.value = NAN;
}

uint8_t readBatteryPct() {
  uint32_t millivolts = analogReadMilliVolts(VBAT_ADC) * 2u;
  long pct = map((long)millivolts, 3300L, 4200L, 0L, 100L);
  if (pct < 0) {
    pct = 0;
  } else if (pct > 100) {
    pct = 100;
  }
  return (uint8_t)pct;
}

ReadKind readScd40(float& co2) {
  if (!scdReady) {
    return ReadKind::Error;
  }
  bool ready = false;
  int16_t err = scd4x.getDataReadyStatus(ready);
  if (err != 0) {
    return ReadKind::Error;
  }
  if (!ready) {
    return ReadKind::Ignore;
  }
  uint16_t rawCo2 = 0;
  float temperature = 0.0f;
  float humidity = 0.0f;
  err = scd4x.readMeasurement(rawCo2, temperature, humidity);
  (void)temperature;
  (void)humidity;
  if (err != 0) {
    return ReadKind::Error;
  }
  if (rawCo2 == 0) {
    return ReadKind::Ignore;
  }
  co2 = (float)rawCo2;
  return ReadKind::Ok;
}

void updateScd40() {
  if (!pollDue(scdPoll, kGasPeriodMs, channels[(uint8_t)SensorId::CO2].ever)) {
    return;
  }
  float co2 = NAN;
  ReadKind kind = readScd40(co2);
  if (kind == ReadKind::Ok) {
    accept(SensorId::CO2, co2);
  } else if (kind == ReadKind::Error) {
    invalidate(SensorId::CO2);
  }
  stampPoll(scdPoll);
}

void updateSen55(bool force) {
  bool warm = sensorsIsWarmupDone();
  bool everPm = channels[(uint8_t)SensorId::PM25].ever;
  bool everVoc = channels[(uint8_t)SensorId::VOC].ever;
  bool everNox = channels[(uint8_t)SensorId::NOX].ever;
  bool chasing = (!everPm || (warm && (!everVoc || !everNox))) && millis() < kFastWindowMs;
  if (!force && !pollDue(senPoll, chasing ? kFastRetryMs : kGasPeriodMs, true)) {
    return;
  }
  if (!senReady) {
    invalidate(SensorId::PM25);
    if (warm) {
      invalidate(SensorId::VOC);
      invalidate(SensorId::NOX);
    }
    stampPoll(senPoll);
    return;
  }

  float pm1 = NAN;
  float pm25 = NAN;
  float pm4 = NAN;
  float pm10 = NAN;
  float humidity = NAN;
  float temperature = NAN;
  float voc = NAN;
  float nox = NAN;
  uint16_t err = sen5x.readMeasuredValues(pm1, pm25, pm4, pm10, humidity, temperature, voc, nox);
  (void)pm1;
  (void)pm4;
  (void)pm10;
  (void)humidity;
  (void)temperature;
  if (err != 0) {
    invalidate(SensorId::PM25);
    if (warm) {
      invalidate(SensorId::VOC);
      invalidate(SensorId::NOX);
    }
    stampPoll(senPoll);
    return;
  }

  if (isfinite(pm25)) {
    accept(SensorId::PM25, pm25);
  } else if (everPm) {
    invalidate(SensorId::PM25);
  }
  if (warm) {
    if (isfinite(voc)) {
      accept(SensorId::VOC, voc);
    } else if (everVoc) {
      invalidate(SensorId::VOC);
    }
    if (isfinite(nox)) {
      accept(SensorId::NOX, nox);
    } else if (everNox) {
      invalidate(SensorId::NOX);
    }
  }
  stampPoll(senPoll);
}

void updateLight() {
  if (lightReady && (int32_t)(millis() - lightReadyAt) < 0) {
    return;
  }
  bool ever = channels[(uint8_t)SensorId::LIGHT].ever;
  if (!pollDue(lightPoll, kLightPeriodMs, ever)) {
    return;
  }
  if (!lightReady) {
    invalidate(SensorId::LIGHT);
    stampPoll(lightPoll);
    return;
  }
  float lux = lightMeter.readLightLevel();
  if (lux < 0.0f || !isfinite(lux)) {
    if (ever) {
      invalidate(SensorId::LIGHT);
    }
  } else {
    accept(SensorId::LIGHT, lux);
  }
  stampPoll(lightPoll);
}

void updateEnv() {
  bool everTemp = channels[(uint8_t)SensorId::TEMPERATURE].ever;
  bool everHum = channels[(uint8_t)SensorId::HUMIDITY].ever;
  bool everPressure = channels[(uint8_t)SensorId::PRESSURE].ever;
  bool ever = everTemp && everHum && everPressure;
  if (!pollDue(envPoll, kEnvPeriodMs, ever)) {
    return;
  }

  if (shtReady) {
    env3.sht30.update(true);
    if (env3.sht30.updated()) {
      float temperature = env3.sht30.temperature();
      float humidity = env3.sht30.humidity();
      if (isfinite(temperature)) {
        accept(SensorId::TEMPERATURE, temperature);
      } else if (everTemp) {
        invalidate(SensorId::TEMPERATURE);
      }
      if (isfinite(humidity)) {
        accept(SensorId::HUMIDITY, humidity);
      } else if (everHum) {
        invalidate(SensorId::HUMIDITY);
      }
    } else if (everTemp || everHum) {
      invalidate(SensorId::TEMPERATURE);
      invalidate(SensorId::HUMIDITY);
    }
  } else {
    invalidate(SensorId::TEMPERATURE);
    invalidate(SensorId::HUMIDITY);
  }

  if (qmpReady) {
    env3.qmp6988.update(true);
    if (env3.qmp6988.updated()) {
      float hpa = env3.qmp6988.pressure() / 100.0f;
      if (isfinite(hpa)) {
        accept(SensorId::PRESSURE, hpa);
      } else if (everPressure) {
        invalidate(SensorId::PRESSURE);
      }
    } else if (everPressure) {
      invalidate(SensorId::PRESSURE);
    }
  } else {
    invalidate(SensorId::PRESSURE);
  }
  stampPoll(envPoll);
}

}  // namespace

time_t rtcReadEpoch() {
  uint8_t raw[kBm8563Len] = {0};
  if (!i2cRead(BM8563, kBm8563Sec, raw, kBm8563Len)) {
    return 0;
  }
  if ((raw[0] & 0x80) != 0) {
    return 0;
  }
  uint8_t secReg = (uint8_t)(raw[0] & 0x7F);
  uint8_t minReg = (uint8_t)(raw[1] & 0x7F);
  uint8_t hourReg = (uint8_t)(raw[2] & 0x3F);
  uint8_t dayReg = (uint8_t)(raw[3] & 0x3F);
  uint8_t monthReg = (uint8_t)(raw[5] & 0x1F);
  uint8_t yearReg = raw[6];
  if (!bcdOk(secReg) || !bcdOk(minReg) || !bcdOk(hourReg) || !bcdOk(dayReg) || !bcdOk(monthReg) || !bcdOk(yearReg)) {
    return 0;
  }
  int year = ((raw[5] & 0x80) != 0) ? (1900 + bcdToBin(yearReg)) : (2000 + bcdToBin(yearReg));
  int month = bcdToBin(monthReg);
  int day = bcdToBin(dayReg);
  int hour = bcdToBin(hourReg);
  int minute = bcdToBin(minReg);
  int sec = bcdToBin(secReg);
  if (!validCivil(year, month, day, hour, minute, sec)) {
    return 0;
  }
  int64_t epoch = civilToEpoch(year, month, day, hour, minute, sec);
  if (epoch < (int64_t)kMinValidEpoch || epoch > 2147483647LL) {
    return 0;
  }
  return (time_t)epoch;
}

bool rtcWriteEpoch(time_t utcEpoch) {
  if (utcEpoch < (time_t)kMinValidEpoch) {
    return false;
  }
  int year = 0;
  int month = 0;
  int day = 0;
  int hour = 0;
  int minute = 0;
  int sec = 0;
  int wday = 0;
  if (!epochToCivil(utcEpoch, year, month, day, hour, minute, sec, wday)) {
    return false;
  }
  if (year < 2000 || year > 2099) {
    return false;
  }
  uint8_t payload[kBm8563Len];
  payload[0] = binToBcd((uint8_t)sec);
  payload[1] = binToBcd((uint8_t)minute);
  payload[2] = binToBcd((uint8_t)hour);
  payload[3] = binToBcd((uint8_t)day);
  payload[4] = (uint8_t)(wday & 0x07);
  payload[5] = binToBcd((uint8_t)month);
  payload[6] = binToBcd((uint8_t)(year - 2000));
  return i2cWrite(BM8563, kBm8563Sec, payload, kBm8563Len);
}

bool rtcSyncSystemClock() {
  time_t epoch = rtcReadEpoch();
  if (epoch < (time_t)kMinValidEpoch) {
    return false;
  }
  timeval tv{};
  tv.tv_sec = epoch;
  tv.tv_usec = 0;
  return settimeofday(&tv, nullptr) == 0;
}

bool sensorsIsWarmupDone() {
  return millis() >= kSensorWarmupMs;
}

void sensorsInit() {
  if (sensorsReady) {
    return;
  }
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    clearChannel(channels[i]);
  }
  loadDefaultMasks();

  scanBus(Wire, "Wire");
  scanBus(Wire1, "Wire1");

  scd4x.begin(Wire, SCD40);
  int16_t scdErr = scd4x.stopPeriodicMeasurement();
  if (scdErr != 0) {
    Serial.printf("SCD40 stopPeriodicMeasurement: %d\n", (int)scdErr);
  }
  delay(500);
  scdErr = scd4x.startPeriodicMeasurement();
  scdReady = (scdErr == 0);
  if (!scdReady) {
    Serial.printf("SCD40 startPeriodicMeasurement: %d\n", (int)scdErr);
  }

  sen5x.begin(Wire);
  uint16_t senErr = sen5x.deviceReset();
  if (senErr != 0) {
    Serial.printf("SEN55 deviceReset: %u\n", (unsigned)senErr);
  }
  senErr = sen5x.startMeasurement();
  senReady = (senErr == 0);
  if (!senReady) {
    Serial.printf("SEN55 startMeasurement: %u\n", (unsigned)senErr);
  }

  lightReady = lightMeter.begin(BH1750::CONTINUOUS_HIGH_RES_MODE, DLIGHT, &Wire1);
  if (lightReady) {
    lightReadyAt = millis() + 180;
  } else {
    Serial.println("BH1750 begin failed");
  }

  limitBusClock(env3);
  limitBusClock(env3.sht30);
  limitBusClock(env3.qmp6988);
  shtReady = false;
  qmpReady = false;
  if (!envUnits.add(env3, Wire1)) {
    Serial.println("ENV III add(Wire1) failed");
  } else {
    shtReady = env3.sht30.begin();
    qmpReady = env3.qmp6988.begin();
  }
  Wire1.setClock(I2C_FREQ_HZ);
  if (!shtReady) {
    Serial.println("ENV III SHT30 begin failed");
  }
  if (!qmpReady) {
    Serial.println("ENV III QMP6988 begin failed");
  }

  analogSetPinAttenuation(VBAT_ADC, ADC_11db);
  Wire.setClock(I2C_FREQ_HZ);
  Wire1.setClock(I2C_FREQ_HZ);
  sensorsReady = true;
}

void sensorsUpdate(const DeviceConfig& cfg) {
  if (!sensorsReady) {
    return;
  }
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    SensorMask mask = cfg.masks[i];
    if ((uint8_t)mask > (uint8_t)SensorMask::DISABLED) {
      mask = SensorMask::ACTIVE;
    }
    masks[i] = mask;
  }

  bool warm = sensorsIsWarmupDone();
  bool warmEdge = warm && !warmupLatched;
  warmupLatched = warm;

  updateLight();
  updateEnv();
  updateScd40();
  updateSen55(warmEdge);
}

void sensorsBuildSample(OperatingMode mode, TelemetrySample& out) {
  out = TelemetrySample{};
  time_t now = time(nullptr);
  out.epoch = (now > 0) ? (uint32_t)now : 0;
  out.mode = mode;
  out.batteryPct = readBatteryPct();
  out.validMask = 0;
  bool warm = sensorsIsWarmupDone();
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    bool blocked = !warm && (i == (uint8_t)SensorId::VOC || i == (uint8_t)SensorId::NOX);
    bool disabled = masks[i] == SensorMask::DISABLED;
    bool ok = channels[i].valid && isfinite(channels[i].value) && !blocked && !disabled;
    if (ok) {
      out.values[i] = channels[i].value;
      out.validMask = (uint8_t)(out.validMask | (uint8_t)(1u << i));
    } else {
      out.values[i] = NAN;
    }
  }
}
