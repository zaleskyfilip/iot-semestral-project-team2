#include <M5Unified.h>
#include <Wire.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "config.h"
#include "display_ui.h"
#include "edge_logic.h"
#include "network.h"
#include "offline_buffer.h"
#include "sensors.h"

namespace {

constexpr uint32_t kButtonDebounceMs = 50UL;
constexpr uint32_t kServicePollMs = 15000UL;
constexpr uint32_t kConfirmDelayMs = 2000UL;
constexpr uint32_t kConfirmRetryMs = 5000UL;
constexpr uint32_t kBatchGapMs = 2000UL;
constexpr uint32_t kBatchBackoffMs = 20000UL;
constexpr uint32_t kHealthPeriodMs = 60000UL;
constexpr uint32_t kNoConfirmVersion = 0xFFFFFFFFu;

uint32_t lastConfirmAttemptVersion = kNoConfirmVersion;
bool confirmArmed = false;
uint32_t confirmConfigAtMs = 0;
uint32_t nextBatchSyncMs = 0;
uint32_t lastSentEpoch = 0;
uint32_t lastHealthMs = 0;

bool buttonStableDown = false;
bool buttonLastRead = false;
uint32_t buttonChangedAt = 0;

void handleDownlink(const Downlink& dl) {
  if (!dl.ok) {
    return;
  }
  if (dl.configChanged && dl.hasConfig) {
    edgeLogicApplyConfig(dl.config);
    const DeviceConfig& cfg = edgeLogicConfig();
    Serial.printf("config v%lu mode=%s\n", (unsigned long)cfg.configVersion, operatingModeToString(cfg.operatingMode));
    if (lastConfirmAttemptVersion != cfg.configVersion) {
      confirmArmed = true;
      confirmConfigAtMs = millis() + kConfirmDelayMs;
    }
  }
  extendServiceModeFromServer(dl.serviceModeRemainingSec);

  for (uint8_t i = 0; i < dl.commandCount; ++i) {
    const DownlinkCommand& cmd = dl.commands[i];
    Serial.printf("cmd %s\n", cmd.action);
    if (strcmp(cmd.action, "SET_MODE") == 0) {
      if (cmd.hasMode) {
        edgeLogicSetManualMode(cmd.mode);
      }
    } else if (strcmp(cmd.action, "TEST_LED") == 0) {
      runLedTest();
    } else if (strcmp(cmd.action, "TEST_BUZZER") == 0) {
      runBuzzerTest();
    } else if (strcmp(cmd.action, "ENABLE_SERVICE_MODE") == 0) {
      extendServiceModeFromServer(3600);
    }
  }
  displayUiRequestRedraw();
}

void pollServiceButton() {
  bool down = digitalRead(BTN_B) == LOW;
  uint32_t now = millis();
  if (down != buttonLastRead) {
    buttonLastRead = down;
    buttonChangedAt = now;
  }
  if ((uint32_t)(now - buttonChangedAt) < kButtonDebounceMs || down == buttonStableDown) {
    return;
  }
  buttonStableDown = down;
  if (!buttonStableDown) {
    return;
  }
  toggleLocalServiceMode();
  displayUiRequestRedraw();
  Serial.printf("service %s\n", edgeLogicServiceModeActive() ? "on" : "off");
}

void confirmConfigIfDue(bool& didPoll) {
  if (!confirmArmed || (int32_t)(millis() - confirmConfigAtMs) < 0) {
    return;
  }
  if (!networkIsOnline()) {
    confirmConfigAtMs = millis() + kConfirmDelayMs;
    return;
  }
  uint32_t version = edgeLogicConfig().configVersion;
  Downlink dl;
  didPoll = true;
  if (!pollPending(version, dl)) {
    confirmConfigAtMs = millis() + kConfirmRetryMs;
    return;
  }
  lastConfirmAttemptVersion = version;
  confirmArmed = false;
  handleDownlink(dl);
}

void pollServiceIfDue(bool& didPoll) {
  static uint32_t lastServicePollMs = 0;
  static bool servicePollSeen = false;
  static bool wasService = false;

  bool service = edgeLogicServiceModeActive();
  if (service && !wasService) {
    servicePollSeen = false;
  }
  wasService = service;
  if (!service || !networkIsOnline()) {
    return;
  }
  // A confirm poll already hit /control/pending in this lap.
  if (didPoll) {
    servicePollSeen = true;
    lastServicePollMs = millis();
    return;
  }
  uint32_t now = millis();
  if (servicePollSeen && (uint32_t)(now - lastServicePollMs) < kServicePollMs) {
    return;
  }
  servicePollSeen = true;
  lastServicePollMs = now;
  didPoll = true;
  Downlink dl;
  if (pollPending(edgeLogicConfig().configVersion, dl)) {
    handleDownlink(dl);
  }
}

void uplinkIfDue(TelemetrySample& sample) {
  sample.mode = edgeLogicCurrentMode();
  if (!sensorsIsWarmupDone() || sample.epoch < kMinValidEpoch) {
    return;
  }
  if (lastSentEpoch != 0 && sample.epoch + 5U < lastSentEpoch) {
    lastSentEpoch = 0;
  }
  if (sample.epoch <= lastSentEpoch) {
    return;
  }
  UplinkDecision decision = edgeLogicEvaluateUplink(sample);
  if (!decision.due || decision.trigger == nullptr) {
    return;
  }

  bool sent = false;
  if (networkIsOnline()) {
    Downlink dl;
    sent = postTelemetry(sample, decision.trigger, edgeLogicConfig().configVersion, dl);
    if (sent) {
      handleDownlink(dl);
    }
  }
  if (!sent && !offlineBuffer.push(sample)) {
    Serial.println("offline buffer push failed");
  }
  edgeLogicNoteUplinkSent(sample, decision.trigger);
  lastSentEpoch = sample.epoch;
  Serial.printf("uplink %s %s\n", decision.trigger, sent ? "ok" : "buffered");
}

void batchIfDue() {
  if (!networkIsOnline() || offlineBuffer.count() == 0) {
    return;
  }
  if ((int32_t)(millis() - nextBatchSyncMs) < 0) {
    return;
  }
  static TelemetrySample records[kTelemetryBatchLimit];
  uint8_t count = offlineBuffer.peekBatch(records, kTelemetryBatchLimit);
  if (count == 0) {
    nextBatchSyncMs = millis() + kBatchBackoffMs;
    return;
  }
  Downlink dl;
  bool ok = postTelemetryBatch(records, count, edgeLogicConfig().configVersion, dl);
  if (!ok) {
    nextBatchSyncMs = millis() + kBatchBackoffMs;
    Serial.printf("batch %u retry\n", count);
    return;
  }
  offlineBuffer.popCount(count);
  handleDownlink(dl);
  nextBatchSyncMs = millis() + kBatchGapMs;
  Serial.printf("batch %u ok\n", count);
}

void logHealth() {
  if ((uint32_t)(millis() - lastHealthMs) < kHealthPeriodMs) {
    return;
  }
  lastHealthMs = millis();
  Serial.printf("heap free=%u max=%u mode=%s wifi=%s buf=%u\n", (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap(), operatingModeToString(edgeLogicCurrentMode()),
                networkIsOnline() ? "up" : "down", (unsigned)offlineBuffer.count());
}

}  // namespace

void setup() {
  pinMode(POWER_HOLD, OUTPUT);
  digitalWrite(POWER_HOLD, HIGH);

  pinMode(PWRSEN, OUTPUT);
  digitalWrite(PWRSEN, LOW);

  delay(100);

  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);

  setenv("TZ", "UTC0", 1);
  tzset();

  auto m5cfg = M5.config();
  m5cfg.internal_rtc = false;
  m5cfg.internal_spk = false;
  M5.begin(m5cfg);

  Serial.printf("M5.getBoard()=%d board_M5AirQ=%d\n", (int)M5.getBoard(), (int)m5::board_t::board_M5AirQ);

  M5.In_I2C.release();

  Wire.begin(I2C_INT_SDA, I2C_INT_SCL, I2C_FREQ_HZ);
  Wire1.begin(I2C_EXT_SDA, I2C_EXT_SCL, I2C_FREQ_HZ);

  sensorsInit();
  rtcSyncSystemClock();
  offlineBuffer.init();
  edgeLogicInit();
  displayUiInit();
  networkInit();
  pinMode(BTN_B, INPUT_PULLUP);

  TelemetrySample sample;
  sensorsBuildSample(edgeLogicCurrentMode(), sample);
  displayUiUpdate(sample, evaluateLocalAlert(sample), networkIsOnline(), offlineBuffer.count());

  lastHealthMs = millis();
  Serial.printf("heap free=%u maxAlloc=%u\n", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());
  Serial.flush();
}

void loop() {
  M5.update();
  pollServiceButton();

  sensorsUpdate(edgeLogicConfig());
  TelemetrySample sample;
  sensorsBuildSample(edgeLogicCurrentMode(), sample);
  edgeLogicTick(sample);
  sensorsBuildSample(edgeLogicCurrentMode(), sample);

  AlertLevel alert = evaluateLocalAlert(sample);
  displayUiUpdate(sample, alert, networkIsOnline(), offlineBuffer.count());

  networkUpdate();
  bool didPoll = false;
  confirmConfigIfDue(didPoll);
  pollServiceIfDue(didPoll);
  uplinkIfDue(sample);
  batchIfDue();

  sample.mode = edgeLogicCurrentMode();
  alert = evaluateLocalAlert(sample);
  displayUiUpdate(sample, alert, networkIsOnline(), offlineBuffer.count());
  logHealth();
}
