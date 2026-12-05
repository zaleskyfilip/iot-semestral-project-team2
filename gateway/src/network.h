#pragma once

#include <stdint.h>

#include "config.h"

constexpr uint8_t kTelemetryBatchLimit = 20;
constexpr uint8_t kMaxDownlinkCommands = 16;

struct DownlinkCommand {
  char action[24];
  bool hasMode;
  OperatingMode mode;
};

struct Downlink {
  bool ok;
  bool configChanged;
  bool hasConfig;
  DeviceConfig config;
  uint32_t serviceModeRemainingSec;
  uint8_t commandCount;
  DownlinkCommand commands[kMaxDownlinkCommands];
};

void networkInit();
void networkUpdate();
bool networkIsOnline();

bool postTelemetry(const TelemetrySample& sample, const char* triggerStr, uint32_t configVersion,
                   Downlink& outDownlink);
bool postTelemetryBatch(const TelemetrySample* records, uint8_t count, uint32_t configVersion,
                        Downlink& outDownlink);
bool pollPending(uint32_t configVersion, Downlink& outDownlink);
