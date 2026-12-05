#pragma once

#include <stdint.h>

#include "config.h"

void displayUiInit();
void displayUiRequestRedraw();
void displayUiUpdate(const TelemetrySample& sample, AlertLevel alert, bool wifiOnline, uint16_t buffered);

void runLedTest();
void runBuzzerTest();
