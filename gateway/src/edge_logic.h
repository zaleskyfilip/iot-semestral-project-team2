#pragma once

#include <stdint.h>

#include "config.h"

// Trigger strings match the /api/v1 uplink contract.
struct UplinkDecision {
  bool due;
  const char* trigger;
};

// Call once from setup(), after NVS is available.
// Fresh NVS keeps configVersion == 0 and arms the 60 min boot Service window.
void edgeLogicInit();

const DeviceConfig& edgeLogicConfig();
OperatingMode edgeLogicCurrentMode();

void edgeLogicApplyConfig(const DeviceConfig& newCfg);
void edgeLogicSetManualMode(OperatingMode mode);

// Schedule (slot changes only) and automatic VentilationAssist.
void edgeLogicTick(const TelemetrySample& sample);

// Warmup + valid UTC gate, then service/periodic interval or a delta push.
// Call after edgeLogicTick(). sample.mode should be edgeLogicCurrentMode().
UplinkDecision edgeLogicEvaluateUplink(const TelemetrySample& sample);
void edgeLogicNoteUplinkSent(const TelemetrySample& sample, const char* trigger);

void toggleLocalServiceMode();
void extendServiceModeFromServer(uint32_t remainingSec);
bool edgeLogicServiceModeActive();
uint32_t edgeLogicServiceRemainingSec();

AlertLevel evaluateLocalAlert(const TelemetrySample& sample);
bool isBuzzerMuted();

// One-shot set when an automatic ventilation episode ends.
bool edgeLogicTakeVentilationJustFinished();
