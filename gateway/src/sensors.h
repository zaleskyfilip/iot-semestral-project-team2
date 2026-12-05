#pragma once

#include <stdint.h>
#include <time.h>

// Arduino.h may be included before this header and will redefine the gpio
// macro cleared in config.h. Clear it again for the rest of the .cpp.
#ifdef DISABLED
#undef DISABLED
#endif

#include "config.h"

constexpr uint32_t kSensorWarmupMs = 60000UL;

// BM8563 on Wire (0x51), registers 0x02..0x08. Direct BCD, not M5.Rtc.
// Returns 0 when the voltage-low bit is set or the UTC epoch is below kMinValidEpoch.
time_t rtcReadEpoch();
bool rtcWriteEpoch(time_t utcEpoch);
bool rtcSyncSystemClock();

// Wire (11, 12) and Wire1 (13, 15) must already be running at I2C_FREQ_HZ.
void sensorsInit();
void sensorsUpdate(const DeviceConfig& cfg);
bool sensorsIsWarmupDone();
void sensorsBuildSample(OperatingMode mode, TelemetrySample& out);
