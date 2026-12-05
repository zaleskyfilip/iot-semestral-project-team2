#pragma once

#include <stdint.h>
#include <string.h>

// M5Stack AirQ v1.1 (ESP32-S3FN8). Buses are started in setup(); this header
// only names the pins and the /api/v1 contract.

constexpr uint8_t POWER_HOLD = 46;
constexpr uint8_t PWRSEN = 10;
constexpr uint8_t I2C_INT_SDA = 11;
constexpr uint8_t I2C_INT_SCL = 12;
constexpr uint8_t I2C_EXT_SDA = 13;
constexpr uint8_t I2C_EXT_SCL = 15;
constexpr uint32_t I2C_FREQ_HZ = 50000;
constexpr uint8_t BTN_B = 8;
constexpr uint8_t BUZZER = 9;
constexpr uint8_t LED_PWR = 38;
constexpr uint8_t LED_DATA = 21;
constexpr uint8_t VBAT_ADC = 14;

constexpr uint8_t BM8563 = 0x51;
constexpr uint8_t SCD40 = 0x62;
constexpr uint8_t SEN55 = 0x69;
constexpr uint8_t DLIGHT = 0x23;
constexpr uint8_t SHT30 = 0x44;
constexpr uint8_t QMP6988 = 0x70;

constexpr uint8_t kSensorCount = 8;
constexpr uint8_t kScheduleCapacity = 10;
constexpr uint32_t kMinValidEpoch = 1700000000UL;

enum class OperatingMode : uint8_t {
  DeepFocus = 0,
  StandardOffice = 1,
  VentilationAssist = 2,
  NightMode = 3,
};

// esp32-hal-gpio.h defines DISABLED as 0x00. Drop that macro so the enumerator
// below stays intact when this header is parsed after Arduino.h.
#ifdef DISABLED
#undef DISABLED
#endif

enum class SensorMask : uint8_t {
  ACTIVE = 0,
  MONITOR_ONLY = 1,
  DISABLED = 2,
};

enum class SensorId : uint8_t {
  CO2 = 0,
  VOC = 1,
  NOX = 2,
  PM25 = 3,
  TEMPERATURE = 4,
  HUMIDITY = 5,
  LIGHT = 6,
  PRESSURE = 7,
};

enum class AlertLevel : uint8_t {
  OK = 0,
  WARN = 1,
  CRIT = 2,
};

struct ScheduleSlot {
  uint16_t fromMin;
  uint16_t toMin;
  OperatingMode mode;
};

// configVersion 0 is the fresh-NVS sentinel: the first uplink must download
// the server configuration.
struct DeviceConfig {
  uint32_t configVersion;
  OperatingMode operatingMode;
  uint16_t sendIntervalSec;
  int16_t timezoneOffsetMin;
  SensorMask masks[kSensorCount];
  uint16_t co2Warn;
  uint16_t co2Crit;
  uint16_t co2VentOk;
  uint16_t luxMin;
  uint8_t scheduleCount;
  ScheduleSlot schedule[kScheduleCapacity];
};

struct TelemetrySample {
  uint32_t epoch;
  OperatingMode mode;
  uint8_t batteryPct;
  uint8_t validMask;
  float values[kSensorCount];
};

static_assert(sizeof(OperatingMode) == 1, "OperatingMode must pack as uint8_t");
static_assert(sizeof(SensorMask) == 1, "SensorMask must pack as uint8_t");
static_assert(sizeof(SensorId) == 1, "SensorId must pack as uint8_t");
static_assert(sizeof(AlertLevel) == 1, "AlertLevel must pack as uint8_t");
static_assert(static_cast<uint8_t>(SensorId::CO2) == 0, "CO2 bit 0");
static_assert(static_cast<uint8_t>(SensorId::PRESSURE) == 7, "pressure bit 7");

inline uint8_t sensorBit(SensorId id) {
  return (uint8_t)(1u << (static_cast<uint8_t>(id) & 7u));
}

inline DeviceConfig makeDefaultDeviceConfig() {
  DeviceConfig cfg{};
  cfg.configVersion = 0;
  cfg.operatingMode = OperatingMode::StandardOffice;
  cfg.sendIntervalSec = 300;
  cfg.timezoneOffsetMin = 60;
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    cfg.masks[i] = SensorMask::ACTIVE;
  }
  cfg.masks[static_cast<uint8_t>(SensorId::PRESSURE)] = SensorMask::MONITOR_ONLY;
  cfg.co2Warn = 900;
  cfg.co2Crit = 1300;
  cfg.co2VentOk = 600;
  cfg.luxMin = 300;
  cfg.scheduleCount = 0;
  return cfg;
}

inline const char* operatingModeToString(OperatingMode mode) {
  switch (mode) {
    case OperatingMode::DeepFocus:
      return "DeepFocus";
    case OperatingMode::StandardOffice:
      return "StandardOffice";
    case OperatingMode::VentilationAssist:
      return "VentilationAssist";
    case OperatingMode::NightMode:
      return "NightMode";
  }
  return "";
}

inline bool operatingModeFromString(const char* text, OperatingMode& out) {
  if (text == nullptr) {
    return false;
  }
  static const struct {
    const char* name;
    OperatingMode mode;
  } table[] = {
      {"DeepFocus", OperatingMode::DeepFocus},
      {"StandardOffice", OperatingMode::StandardOffice},
      {"VentilationAssist", OperatingMode::VentilationAssist},
      {"NightMode", OperatingMode::NightMode},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
    if (strcmp(text, table[i].name) == 0) {
      out = table[i].mode;
      return true;
    }
  }
  return false;
}

inline const char* sensorMaskToString(SensorMask mask) {
  switch (mask) {
    case SensorMask::ACTIVE:
      return "ACTIVE";
    case SensorMask::MONITOR_ONLY:
      return "MONITOR_ONLY";
    case SensorMask::DISABLED:
      return "DISABLED";
  }
  return "";
}

inline bool sensorMaskFromString(const char* text, SensorMask& out) {
  if (text == nullptr) {
    return false;
  }
  static const struct {
    const char* name;
    SensorMask mask;
  } table[] = {
      {"ACTIVE", SensorMask::ACTIVE},
      {"MONITOR_ONLY", SensorMask::MONITOR_ONLY},
      {"DISABLED", SensorMask::DISABLED},
  };
  for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); ++i) {
    if (strcmp(text, table[i].name) == 0) {
      out = table[i].mask;
      return true;
    }
  }
  return false;
}

inline const char* sensorIdToJsonKey(SensorId id) {
  static const char* keys[kSensorCount] = {
      "co2", "voc", "nox", "pm25", "temperature", "humidity", "light", "pressure",
  };
  uint8_t index = static_cast<uint8_t>(id);
  if (index >= kSensorCount) {
    return "";
  }
  return keys[index];
}

inline bool sensorIdFromJsonKey(const char* key, SensorId& out) {
  if (key == nullptr) {
    return false;
  }
  for (uint8_t i = 0; i < kSensorCount; ++i) {
    if (strcmp(key, sensorIdToJsonKey(static_cast<SensorId>(i))) == 0) {
      out = static_cast<SensorId>(i);
      return true;
    }
  }
  return false;
}

inline const char* alertLevelToString(AlertLevel level) {
  switch (level) {
    case AlertLevel::OK:
      return "OK";
    case AlertLevel::WARN:
      return "WARN";
    case AlertLevel::CRIT:
      return "CRIT";
  }
  return "";
}

inline bool alertLevelFromString(const char* text, AlertLevel& out) {
  if (text == nullptr) {
    return false;
  }
  if (strcmp(text, "OK") == 0) {
    out = AlertLevel::OK;
    return true;
  }
  if (strcmp(text, "WARN") == 0) {
    out = AlertLevel::WARN;
    return true;
  }
  if (strcmp(text, "CRIT") == 0) {
    out = AlertLevel::CRIT;
    return true;
  }
  return false;
}
