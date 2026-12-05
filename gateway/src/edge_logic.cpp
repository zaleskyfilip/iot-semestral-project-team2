#include "edge_logic.h"

#include <Arduino.h>
#include <Preferences.h>
#include <math.h>
#include <string.h>
#include <time.h>

#include "sensors.h"

namespace {

constexpr char kNvsNamespace[] = "atmodesq";
constexpr char kNvsKey[] = "cfg";
constexpr char kNvsSchemaKey[] = "schema";
constexpr uint16_t kConfigSchema = 1;
constexpr uint32_t kServiceBootMs = 3600000UL;
constexpr uint32_t kServiceIntervalMs = 60000UL;
constexpr uint32_t kDeltaCooldownMs = 45000UL;
constexpr int8_t kNoSlotLatched = -128;

DeviceConfig cfg = makeDefaultDeviceConfig();
OperatingMode currentMode = OperatingMode::StandardOffice;
OperatingMode previousMode = OperatingMode::StandardOffice;
bool inited = false;

bool ventilationEpisode = false;
bool peakPending = false;
float peakCo2 = 0.0f;
bool ventilationJustFinished = false;

int8_t lastScheduleSlot = kNoSlotLatched;
bool captureSlotWithoutApply = false;

uint32_t serviceDeadline = 0;
bool hasSentInitialTelemetry = false;
uint32_t lastUplinkMs = 0;
uint32_t lastDeltaMs = 0;
bool deltaArmed = false;

struct Baseline {
  bool valid;
  OperatingMode mode;
  AlertLevel alert;
  uint8_t validMask;
  float values[kSensorCount];
};

Baseline baseline{};

struct DeltaRule {
  SensorId id;
  float threshold;
};

const DeltaRule kDeltaRules[] = {
    {SensorId::TEMPERATURE, 0.5f},
    {SensorId::HUMIDITY, 3.0f},
    {SensorId::CO2, 150.0f},
    {SensorId::PM25, 10.0f},
    {SensorId::VOC, 25.0f},
    {SensorId::NOX, 15.0f},
    {SensorId::LIGHT, 100.0f},
};

bool modeOk(OperatingMode mode) {
  return (uint8_t)mode <= (uint8_t)OperatingMode::NightMode;
}

bool maskOk(SensorMask mask) {
  return (uint8_t)mask <= (uint8_t)SensorMask::DISABLED;
}

DeviceConfig sanitize(const DeviceConfig& incoming) {
  DeviceConfig next = incoming;
  if (!modeOk(next.operatingMode)) {
    next.operatingMode = cfg.operatingMode;
  }
  if (next.scheduleCount > kScheduleCapacity) {
    next.scheduleCount = kScheduleCapacity;
  }
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    if (!maskOk(next.masks[i])) {
      next.masks[i] = SensorMask::ACTIVE;
    }
  }
  for (uint8_t i = 0; i < next.scheduleCount; ++i) {
    if (next.schedule[i].fromMin > 1439) {
      next.schedule[i].fromMin = 0;
    }
    if (next.schedule[i].toMin > 1439) {
      next.schedule[i].toMin = 0;
    }
    if (!modeOk(next.schedule[i].mode)) {
      next.schedule[i].mode = OperatingMode::StandardOffice;
    }
  }
  for (uint8_t i = next.scheduleCount; i < kScheduleCapacity; ++i) {
    next.schedule[i] = ScheduleSlot{};
    next.schedule[i].mode = OperatingMode::StandardOffice;
  }
  return next;
}

bool configSane(const DeviceConfig& stored) {
  if (!modeOk(stored.operatingMode) || stored.scheduleCount > kScheduleCapacity) {
    return false;
  }
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    if (!maskOk(stored.masks[i])) {
      return false;
    }
  }
  for (uint8_t i = 0; i < stored.scheduleCount; ++i) {
    if (stored.schedule[i].fromMin > 1439 || stored.schedule[i].toMin > 1439) {
      return false;
    }
    if (!modeOk(stored.schedule[i].mode)) {
      return false;
    }
  }
  return true;
}

void loadConfig() {
  cfg = makeDefaultDeviceConfig();
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, true)) {
    Serial.println("NVS open failed, configVersion 0");
    return;
  }
  uint16_t schema = prefs.getUShort(kNvsSchemaKey, 0);
  size_t len = prefs.getBytesLength(kNvsKey);
  DeviceConfig loaded{};
  bool ok = schema == kConfigSchema && len == sizeof(DeviceConfig) &&
            prefs.getBytes(kNvsKey, &loaded, sizeof(loaded)) == sizeof(loaded) && configSane(loaded);
  prefs.end();
  if (ok) {
    cfg = loaded;
  }
}

bool saveConfig() {
  Preferences prefs;
  if (!prefs.begin(kNvsNamespace, false)) {
    Serial.println("NVS write open failed");
    return false;
  }
  size_t wrote = prefs.putBytes(kNvsKey, &cfg, sizeof(cfg));
  prefs.putUShort(kNvsSchemaKey, kConfigSchema);
  prefs.end();
  if (wrote != sizeof(cfg)) {
    Serial.println("NVS config write failed");
    return false;
  }
  return true;
}

void clearEpisode() {
  ventilationEpisode = false;
  peakPending = false;
  peakCo2 = 0.0f;
}

OperatingMode safePrevious() {
  OperatingMode back = previousMode;
  if (!modeOk(back) || back == OperatingMode::VentilationAssist) {
    back = cfg.operatingMode;
  }
  if (!modeOk(back) || back == OperatingMode::VentilationAssist) {
    back = OperatingMode::StandardOffice;
  }
  return back;
}

bool localMinute(uint16_t& minuteOut) {
  time_t now = time(nullptr);
  if (now < (time_t)kMinValidEpoch) {
    return false;
  }
  int64_t local = (int64_t)now + (int64_t)cfg.timezoneOffsetMin * 60LL;
  int64_t secondOfDay = local % 86400LL;
  if (secondOfDay < 0) {
    secondOfDay += 86400LL;
  }
  minuteOut = (uint16_t)(secondOfDay / 60LL);
  if (minuteOut > 1439) {
    minuteOut = 1439;
  }
  return true;
}

bool slotContains(uint16_t nowMin, uint16_t fromMin, uint16_t toMin) {
  if (fromMin <= toMin) {
    return nowMin >= fromMin && nowMin < toMin;
  }
  return nowMin >= fromMin || nowMin < toMin;
}

int8_t findActiveSlot(uint16_t nowMin) {
  uint8_t n = cfg.scheduleCount;
  if (n > kScheduleCapacity) {
    n = kScheduleCapacity;
  }
  for (uint8_t i = 0; i < n; ++i) {
    const ScheduleSlot& slot = cfg.schedule[i];
    if (slot.fromMin > 1439 || slot.toMin > 1439) {
      continue;
    }
    if (slotContains(nowMin, slot.fromMin, slot.toMin)) {
      return (int8_t)i;
    }
  }
  return -1;
}

void latchScheduleToNow() {
  uint16_t minute = 0;
  if (!localMinute(minute)) {
    captureSlotWithoutApply = true;
    return;
  }
  lastScheduleSlot = findActiveSlot(minute);
  captureSlotWithoutApply = false;
}

void applySchedule() {
  uint16_t minute = 0;
  if (!localMinute(minute)) {
    return;
  }
  int8_t active = findActiveSlot(minute);
  if (captureSlotWithoutApply) {
    lastScheduleSlot = active;
    captureSlotWithoutApply = false;
    return;
  }
  if (active == lastScheduleSlot) {
    return;
  }
  lastScheduleSlot = active;
  if (active < 0) {
    return;
  }
  OperatingMode scheduled = cfg.schedule[active].mode;
  if (!modeOk(scheduled) || scheduled == currentMode) {
    return;
  }
  if (currentMode == OperatingMode::VentilationAssist && ventilationEpisode) {
    clearEpisode();
  }
  currentMode = scheduled;
}

bool co2Sample(const TelemetrySample& sample, float& co2Out) {
  uint8_t bit = sensorBit(SensorId::CO2);
  if (cfg.masks[(uint8_t)SensorId::CO2] != SensorMask::ACTIVE) {
    return false;
  }
  if ((sample.validMask & bit) == 0) {
    return false;
  }
  float co2 = sample.values[(uint8_t)SensorId::CO2];
  if (!isfinite(co2)) {
    return false;
  }
  co2Out = co2;
  return true;
}

void finishVentilation() {
  currentMode = safePrevious();
  ventilationJustFinished = true;
  clearEpisode();
}

void updateVentilation(const TelemetrySample& sample) {
  if (currentMode == OperatingMode::VentilationAssist && ventilationEpisode &&
      cfg.masks[(uint8_t)SensorId::CO2] != SensorMask::ACTIVE) {
    finishVentilation();
    return;
  }

  float co2 = 0.0f;
  bool valid = co2Sample(sample, co2);
  if (currentMode == OperatingMode::VentilationAssist && ventilationEpisode) {
    if (!valid) {
      return;
    }
    if (peakPending || co2 > peakCo2) {
      peakCo2 = co2;
    }
    bool firstLook = peakPending;
    peakPending = false;
    if (firstLook) {
      return;
    }
    bool recovered = co2 <= (float)cfg.co2VentOk;
    bool dropped = (peakCo2 - co2) >= 150.0f && co2 < ((float)cfg.co2Crit - 30.0f);
    if (recovered || dropped) {
      finishVentilation();
    }
    return;
  }

  if (currentMode != OperatingMode::VentilationAssist && valid && co2 >= (float)cfg.co2Crit) {
    previousMode = currentMode;
    peakCo2 = co2;
    peakPending = false;
    ventilationEpisode = true;
    currentMode = OperatingMode::VentilationAssist;
  }
}

AlertLevel worse(AlertLevel a, AlertLevel b) {
  return ((uint8_t)a > (uint8_t)b) ? a : b;
}

bool sampleActive(const TelemetrySample& sample, SensorId id) {
  uint8_t index = (uint8_t)id;
  if (cfg.masks[index] != SensorMask::ACTIVE) {
    return false;
  }
  if ((sample.validMask & sensorBit(id)) == 0) {
    return false;
  }
  return isfinite(sample.values[index]);
}

AlertLevel judgeHigher(float value, float warn, float crit) {
  if (value >= crit) {
    return AlertLevel::CRIT;
  }
  if (value >= warn) {
    return AlertLevel::WARN;
  }
  return AlertLevel::OK;
}

AlertLevel judgeLower(float value, float warn, float crit) {
  if (value <= crit) {
    return AlertLevel::CRIT;
  }
  if (value <= warn) {
    return AlertLevel::WARN;
  }
  return AlertLevel::OK;
}

AlertLevel judgeRange(float value, float okLo, float okHi, float warnLo, float warnHi) {
  if (value >= okLo && value <= okHi) {
    return AlertLevel::OK;
  }
  if (value >= warnLo && value <= warnHi) {
    return AlertLevel::WARN;
  }
  return AlertLevel::CRIT;
}

AlertLevel judgeLight(const TelemetrySample& sample) {
  float lux = sample.values[(uint8_t)SensorId::LIGHT];
  if (sample.mode == OperatingMode::NightMode) {
    return judgeHigher(lux, 10.0f, 50.0f);
  }
  float warn = (sample.mode == OperatingMode::DeepFocus) ? (float)cfg.luxMin : fminf((float)cfg.luxMin, 200.0f);
  float crit = fminf(100.0f, floorf(warn / 2.0f));
  return judgeLower(lux, warn, crit);
}

const char* intervalTrigger() {
  return edgeLogicServiceModeActive() ? "service" : "periodic";
}

uint32_t intervalMs() {
  if (edgeLogicServiceModeActive()) {
    return kServiceIntervalMs;
  }
  uint32_t seconds = cfg.sendIntervalSec == 0 ? 300u : (uint32_t)cfg.sendIntervalSec;
  return seconds * 1000UL;
}

bool intervalDue() {
  return (uint32_t)(millis() - lastUplinkMs) >= intervalMs();
}

bool deltaCooldownOk() {
  if (!deltaArmed) {
    return true;
  }
  return (uint32_t)(millis() - lastDeltaMs) >= kDeltaCooldownMs;
}

bool deltaTriggered(const TelemetrySample& sample) {
  if (!baseline.valid) {
    return false;
  }
  for (size_t i = 0; i < sizeof(kDeltaRules) / sizeof(kDeltaRules[0]); ++i) {
    SensorId id = kDeltaRules[i].id;
    uint8_t index = (uint8_t)id;
    uint8_t bit = sensorBit(id);
    if (cfg.masks[index] != SensorMask::ACTIVE) {
      continue;
    }
    if ((sample.validMask & bit) == 0 || (baseline.validMask & bit) == 0) {
      continue;
    }
    float current = sample.values[index];
    float previous = baseline.values[index];
    if (!isfinite(current) || !isfinite(previous)) {
      continue;
    }
    if (fabsf(current - previous) >= kDeltaRules[i].threshold) {
      return true;
    }
  }

  TelemetrySample view = sample;
  view.mode = currentMode;
  if (evaluateLocalAlert(view) != baseline.alert) {
    return true;
  }
  bool nowVent = currentMode == OperatingMode::VentilationAssist;
  bool wasVent = baseline.mode == OperatingMode::VentilationAssist;
  return nowVent != wasVent;
}

}  // namespace

void edgeLogicInit() {
  if (inited) {
    return;
  }
  loadConfig();
  currentMode = cfg.operatingMode;
  previousMode = cfg.operatingMode;
  clearEpisode();
  ventilationJustFinished = false;
  lastScheduleSlot = kNoSlotLatched;
  captureSlotWithoutApply = false;
  serviceDeadline = millis() + kServiceBootMs;
  hasSentInitialTelemetry = false;
  lastUplinkMs = 0;
  lastDeltaMs = 0;
  deltaArmed = false;
  baseline = Baseline{};
  inited = true;
}

const DeviceConfig& edgeLogicConfig() {
  return cfg;
}

OperatingMode edgeLogicCurrentMode() {
  return currentMode;
}

static bool scheduleDiffers(const DeviceConfig& older, const DeviceConfig& newer) {
  if (older.scheduleCount != newer.scheduleCount) {
    return true;
  }
  for (uint8_t i = 0; i < newer.scheduleCount; ++i) {
    const ScheduleSlot& before = older.schedule[i];
    const ScheduleSlot& after = newer.schedule[i];
    if (before.fromMin != after.fromMin || before.toMin != after.toMin || before.mode != after.mode) {
      return true;
    }
  }
  return false;
}

void edgeLogicApplyConfig(const DeviceConfig& newCfg) {
  DeviceConfig incoming = sanitize(newCfg);
  DeviceConfig old = cfg;
  bool adopt = old.configVersion == 0 || incoming.operatingMode != old.operatingMode;
  bool scheduleChanged = scheduleDiffers(old, incoming);
  cfg = incoming;
  if (!saveConfig()) {
    Serial.println("edge config kept in RAM, NVS write failed");
  }
  if (scheduleChanged) {
    lastScheduleSlot = kNoSlotLatched;
    captureSlotWithoutApply = false;
  }
  if (!adopt) {
    return;
  }
  if (currentMode == OperatingMode::VentilationAssist && incoming.operatingMode != OperatingMode::VentilationAssist) {
    clearEpisode();
  }
  if (incoming.operatingMode == OperatingMode::VentilationAssist && currentMode != OperatingMode::VentilationAssist) {
    previousMode = currentMode;
    ventilationEpisode = true;
    peakPending = true;
    peakCo2 = 0.0f;
  }
  currentMode = incoming.operatingMode;
}

void edgeLogicSetManualMode(OperatingMode mode) {
  if (!modeOk(mode)) {
    return;
  }
  if (mode == OperatingMode::VentilationAssist) {
    if (currentMode != OperatingMode::VentilationAssist) {
      previousMode = currentMode;
      ventilationEpisode = true;
      peakPending = true;
      peakCo2 = 0.0f;
    }
  } else if (ventilationEpisode || currentMode == OperatingMode::VentilationAssist) {
    clearEpisode();
  }
  currentMode = mode;
  latchScheduleToNow();
}

void edgeLogicTick(const TelemetrySample& sample) {
  applySchedule();
  updateVentilation(sample);
}

UplinkDecision edgeLogicEvaluateUplink(const TelemetrySample& sample) {
  UplinkDecision decision{false, nullptr};
  if (!sensorsIsWarmupDone() || sample.epoch < kMinValidEpoch) {
    return decision;
  }
  if (!hasSentInitialTelemetry) {
    decision.due = true;
    decision.trigger = intervalTrigger();
    return decision;
  }
  if (intervalDue()) {
    decision.due = true;
    decision.trigger = intervalTrigger();
    return decision;
  }
  if (deltaCooldownOk() && deltaTriggered(sample)) {
    decision.due = true;
    decision.trigger = "delta";
  }
  return decision;
}

void edgeLogicNoteUplinkSent(const TelemetrySample& sample, const char* trigger) {
  bool delta = trigger != nullptr && strcmp(trigger, "delta") == 0;
  hasSentInitialTelemetry = true;
  if (!delta) {
    lastUplinkMs = millis();
  } else {
    lastDeltaMs = millis();
    deltaArmed = true;
  }
  TelemetrySample view = sample;
  view.mode = currentMode;
  baseline.valid = true;
  baseline.mode = currentMode;
  baseline.alert = evaluateLocalAlert(view);
  baseline.validMask = sample.validMask;
  memcpy(baseline.values, sample.values, sizeof(baseline.values));
}

void toggleLocalServiceMode() {
  if (edgeLogicServiceModeActive()) {
    serviceDeadline = millis();
    return;
  }
  serviceDeadline = millis() + kServiceBootMs;
}

void extendServiceModeFromServer(uint32_t remainingSec) {
  if (remainingSec == 0) {
    return;
  }
  if (remainingSec > 86400UL) {
    remainingSec = 86400UL;
  }
  uint32_t proposed = millis() + remainingSec * 1000UL;
  if ((int32_t)(proposed - serviceDeadline) > 0) {
    serviceDeadline = proposed;
  }
}

bool edgeLogicServiceModeActive() {
  return (int32_t)(serviceDeadline - millis()) > 0;
}

uint32_t edgeLogicServiceRemainingSec() {
  if (!edgeLogicServiceModeActive()) {
    return 0;
  }
  return (uint32_t)((int32_t)(serviceDeadline - millis()) / 1000);
}

AlertLevel evaluateLocalAlert(const TelemetrySample& sample) {
  AlertLevel level = AlertLevel::OK;
  if (sampleActive(sample, SensorId::CO2)) {
    level = worse(level, judgeHigher(sample.values[(uint8_t)SensorId::CO2], (float)cfg.co2Warn, (float)cfg.co2Crit));
  }
  if (sampleActive(sample, SensorId::VOC)) {
    level = worse(level, judgeHigher(sample.values[(uint8_t)SensorId::VOC], 150.0f, 250.0f));
  }
  if (sampleActive(sample, SensorId::PM25)) {
    level = worse(level, judgeHigher(sample.values[(uint8_t)SensorId::PM25], 15.0f, 35.0f));
  }
  if (sampleActive(sample, SensorId::NOX)) {
    level = worse(level, judgeHigher(sample.values[(uint8_t)SensorId::NOX], 20.0f, 150.0f));
  }
  if (sampleActive(sample, SensorId::TEMPERATURE)) {
    level = worse(level, judgeRange(sample.values[(uint8_t)SensorId::TEMPERATURE], 20.0f, 24.0f, 18.0f, 26.0f));
  }
  if (sampleActive(sample, SensorId::HUMIDITY)) {
    level = worse(level, judgeRange(sample.values[(uint8_t)SensorId::HUMIDITY], 40.0f, 60.0f, 30.0f, 70.0f));
  }
  if (sampleActive(sample, SensorId::LIGHT)) {
    level = worse(level, judgeLight(sample));
  }
  if (sampleActive(sample, SensorId::PRESSURE)) {
    level = worse(level, judgeRange(sample.values[(uint8_t)SensorId::PRESSURE], 980.0f, 1040.0f, 960.0f, 1060.0f));
  }
  return level;
}

bool isBuzzerMuted() {
  return currentMode == OperatingMode::DeepFocus || currentMode == OperatingMode::NightMode;
}

bool edgeLogicTakeVentilationJustFinished() {
  bool flag = ventilationJustFinished;
  ventilationJustFinished = false;
  return flag;
}
