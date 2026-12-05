#include "display_ui.h"

#include <Arduino.h>
#include <FastLED.h>
#include <M5Unified.h>
#include <math.h>
#include <stdio.h>

#include "edge_logic.h"
#include "sensors.h"

namespace {

constexpr uint8_t kLedCount = 1;
constexpr uint32_t kRedrawPeriodMs = 30000UL;
constexpr uint32_t kVentBlinkMs = 900UL;
constexpr uint16_t kTestToneHz = 2093;
constexpr uint16_t kTestTone2Hz = 2637;

M5Canvas canvas(&M5.Display);
CRGB leds[kLedCount];

bool spriteReady = false;
bool ledRailOn = false;
bool redrawRequested = false;
bool haveSnapshot = false;
bool blinkActive = false;
bool wasMuted = false;
bool beepPrimed = false;
bool wasVent = false;
bool wasCrit = false;

OperatingMode lastMode = OperatingMode::StandardOffice;
AlertLevel lastAlert = AlertLevel::OK;
uint16_t lastBuffered = 0;
bool lastWifi = false;
bool lastService = false;
uint32_t lastDrawMs = 0;
uint32_t drawIndex = 0;
uint32_t blinkStartMs = 0;

const char* modeShort(OperatingMode mode) {
  switch (mode) {
    case OperatingMode::DeepFocus:
      return "FOCUS";
    case OperatingMode::StandardOffice:
      return "OFFICE";
    case OperatingMode::VentilationAssist:
      return "VENT";
    case OperatingMode::NightMode:
      return "NIGHT";
  }
  return "----";
}

bool valueShown(const TelemetrySample& sample, SensorId id) {
  uint8_t index = static_cast<uint8_t>(id);
  if (edgeLogicConfig().masks[index] == SensorMask::DISABLED) {
    return false;
  }
  if ((sample.validMask & sensorBit(id)) == 0) {
    return false;
  }
  return isfinite(sample.values[index]);
}

void formatValue(char* out, size_t n, const TelemetrySample& sample, SensorId id, uint8_t decimals) {
  if (!valueShown(sample, id)) {
    snprintf(out, n, "--");
    return;
  }
  snprintf(out, n, "%.*f", decimals, sample.values[static_cast<uint8_t>(id)]);
}

const char* co2StateText(const TelemetrySample& sample) {
  if (!valueShown(sample, SensorId::CO2)) {
    return "--";
  }
  float co2 = sample.values[static_cast<uint8_t>(SensorId::CO2)];
  const DeviceConfig& cfg = edgeLogicConfig();
  if (co2 >= static_cast<float>(cfg.co2Crit)) {
    return "CRIT";
  }
  if (co2 >= static_cast<float>(cfg.co2Warn)) {
    return "WARN";
  }
  return "OK";
}

void ledPowerDown() {
  leds[0] = CRGB::Black;
  if (!ledRailOn) {
    return;
  }
  // Data pin must go dark while the rail is still up. Cutting GPIO38 first
  // back-feeds the LED through GPIO21.
  FastLED.show();
  digitalWrite(LED_PWR, LOW);
  ledRailOn = false;
}

void ledShow(const CRGB& color) {
  if (!ledRailOn) {
    digitalWrite(LED_PWR, HIGH);
    delay(5);
    ledRailOn = true;
  }
  leds[0] = color;
  FastLED.show();
}

void updateLed(const TelemetrySample& sample, AlertLevel alert) {
  if (edgeLogicTakeVentilationJustFinished()) {
    blinkActive = true;
    blinkStartMs = millis();
  }
  if (blinkActive) {
    uint32_t phase = (uint32_t)(millis() - blinkStartMs);
    if (phase < kVentBlinkMs) {
      ledShow(((phase / 150U) % 2U) == 0U ? CRGB(0, 90, 0) : CRGB::Black);
      return;
    }
    blinkActive = false;
  }

  OperatingMode mode = edgeLogicCurrentMode();
  if (mode == OperatingMode::VentilationAssist) {
    uint32_t tri = millis() % 1600U;
    uint8_t level = (tri < 800U) ? (uint8_t)(tri * 50U / 800U) : (uint8_t)((1600U - tri) * 50U / 800U);
    ledShow(CRGB(0, 0, level));
    return;
  }

  if (mode == OperatingMode::NightMode) {
    float lux = sample.values[static_cast<uint8_t>(SensorId::LIGHT)];
    bool lightOk = valueShown(sample, SensorId::LIGHT);
    if (lightOk && lux >= 10.0f) {
      ledShow(CRGB(32, 14, 0));
    } else {
      ledPowerDown();
    }
    return;
  }

  if (alert == AlertLevel::CRIT) {
    ledShow(CRGB(70, 0, 0));
  } else if (alert == AlertLevel::WARN) {
    ledShow(CRGB(50, 20, 0));
  } else {
    ledShow(CRGB(0, 36, 0));
  }
}

void buzzerBeep(uint16_t freq, uint32_t durationMs) {
  if (isBuzzerMuted()) {
    Serial.println("[BUZZER] Muted in DeepFocus/NightMode");
    return;
  }
  tone(BUZZER, freq, durationMs);
}

void updateBuzzer(AlertLevel alert) {
  bool muted = isBuzzerMuted();
  if (muted && !wasMuted) {
    noTone(BUZZER);
  }
  wasMuted = muted;

  bool vent = edgeLogicCurrentMode() == OperatingMode::VentilationAssist;
  bool crit = alert == AlertLevel::CRIT;
  if (!beepPrimed) {
    beepPrimed = true;
    wasVent = vent;
    wasCrit = crit;
    return;
  }
  if (sensorsIsWarmupDone() && ((vent && !wasVent) || (crit && !wasCrit))) {
    buzzerBeep(vent ? 1760 : 2349, 160);
  }
  wasVent = vent;
  wasCrit = crit;
}

void paintUi(const TelemetrySample& sample, AlertLevel alert, bool wifiOnline, uint16_t buffered, bool service) {
  OperatingMode mode = edgeLogicCurrentMode();
  canvas.fillSprite(TFT_WHITE);
  canvas.setTextWrap(false);
  canvas.setTextSize(1);
  canvas.setFont(&fonts::Font2);
  canvas.setTextColor(TFT_BLACK, TFT_WHITE);

  canvas.setTextDatum(top_left);
  canvas.drawString(modeShort(mode), 2, 0);

  char link[16];
  snprintf(link, sizeof(link), "%s %u%%", wifiOnline ? "W" : "!", sample.batteryPct);
  canvas.setTextDatum(top_right);
  canvas.drawString(link, 198, 0);

  canvas.setTextDatum(top_left);
  if (service) {
    int demoW = canvas.textWidth("DEMO");
    canvas.fillRect(2, 16, demoW + 8, 16, TFT_BLACK);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.drawString("DEMO", 6, 16);
    canvas.setTextColor(TFT_BLACK, TFT_WHITE);
  }
  if (buffered > 0) {
    char buf[16];
    snprintf(buf, sizeof(buf), "B:%u", buffered);
    canvas.setTextDatum(top_right);
    canvas.drawString(buf, 198, 16);
  }

  canvas.drawFastHLine(0, 33, 200, TFT_BLACK);

  char co2[16];
  formatValue(co2, sizeof(co2), sample, SensorId::CO2, 0);
  canvas.setTextDatum(top_center);
  canvas.setTextSize(2);
  canvas.drawString(co2, 100, 38);
  canvas.setTextSize(1);

  char ppm[24];
  snprintf(ppm, sizeof(ppm), "ppm  %s", co2StateText(sample));
  canvas.drawString(ppm, 100, 72);

  canvas.setTextDatum(top_left);
  char line[40];
  char primary[16];
  char secondary[16];

  formatValue(primary, sizeof(primary), sample, SensorId::TEMPERATURE, 1);
  snprintf(line, sizeof(line), "T %s C", primary);
  canvas.drawString(line, 6, 92);

  formatValue(primary, sizeof(primary), sample, SensorId::HUMIDITY, 0);
  snprintf(line, sizeof(line), "RH %s %%", primary);
  canvas.drawString(line, 6, 108);

  formatValue(primary, sizeof(primary), sample, SensorId::PM25, 1);
  snprintf(line, sizeof(line), "PM2.5 %s", primary);
  canvas.drawString(line, 6, 124);

  formatValue(primary, sizeof(primary), sample, SensorId::VOC, 0);
  formatValue(secondary, sizeof(secondary), sample, SensorId::NOX, 0);
  snprintf(line, sizeof(line), "VOC %s  NOx %s", primary, secondary);
  canvas.drawString(line, 6, 140);

  formatValue(primary, sizeof(primary), sample, SensorId::LIGHT, 0);
  snprintf(line, sizeof(line), "Light %s lx", primary);
  canvas.drawString(line, 6, 156);

  if (mode == OperatingMode::VentilationAssist || alert == AlertLevel::CRIT) {
    canvas.fillRect(0, 176, 200, 24, TFT_BLACK);
    canvas.setTextColor(TFT_WHITE, TFT_BLACK);
    canvas.setTextDatum(middle_center);
    canvas.drawString(mode == OperatingMode::VentilationAssist ? "VENTILATE!" : "ALERT!", 100, 188);
  }
}

bool needsRedraw(OperatingMode mode, AlertLevel alert, bool wifiOnline, uint16_t buffered, bool service) {
  if (!haveSnapshot || redrawRequested) {
    return true;
  }
  if (mode != lastMode || alert != lastAlert || buffered != lastBuffered) {
    return true;
  }
  if (wifiOnline != lastWifi || service != lastService) {
    return true;
  }
  return (uint32_t)(millis() - lastDrawMs) >= kRedrawPeriodMs;
}

void rememberFrame(OperatingMode mode, AlertLevel alert, bool wifiOnline, uint16_t buffered, bool service) {
  haveSnapshot = true;
  redrawRequested = false;
  lastMode = mode;
  lastAlert = alert;
  lastWifi = wifiOnline;
  lastBuffered = buffered;
  lastService = service;
  lastDrawMs = millis();
}

}  // namespace

void displayUiInit() {
  pinMode(LED_PWR, OUTPUT);
  digitalWrite(LED_PWR, LOW);
  pinMode(LED_DATA, OUTPUT);
  digitalWrite(LED_DATA, LOW);
  pinMode(BUZZER, OUTPUT);
  digitalWrite(BUZZER, LOW);
  ledRailOn = false;

  FastLED.addLeds<WS2812, LED_DATA, GRB>(leds, kLedCount);
  FastLED.setBrightness(255);
  leds[0] = CRGB::Black;

  canvas.setPsram(false);
  canvas.setColorDepth(1);
  spriteReady = canvas.createSprite(200, 200);
  if (!spriteReady) {
    Serial.println("EPD sprite alloc failed");
  }
}

void displayUiRequestRedraw() {
  redrawRequested = true;
}

void displayUiUpdate(const TelemetrySample& sample, AlertLevel alert, bool wifiOnline, uint16_t buffered) {
  updateLed(sample, alert);
  updateBuzzer(alert);
  if (!spriteReady) {
    return;
  }

  OperatingMode mode = edgeLogicCurrentMode();
  bool service = edgeLogicServiceModeActive();
  if (!needsRedraw(mode, alert, wifiOnline, buffered, service)) {
    return;
  }

  paintUi(sample, alert, wifiOnline, buffered, service);
  bool fullClear = (drawIndex % 10U) == 0U;
  epd_mode_t partial = (mode == OperatingMode::VentilationAssist || alert == AlertLevel::CRIT) ? epd_mode_t::epd_fast
                                                                                                : epd_mode_t::epd_text;
  M5.Display.setEpdMode(fullClear ? epd_mode_t::epd_quality : partial);
  canvas.pushSprite(0, 0);
  drawIndex++;
  rememberFrame(mode, alert, wifiOnline, buffered, service);
}

void runLedTest() {
  ledShow(CRGB(120, 0, 0));
  delay(300);
  ledShow(CRGB(0, 120, 0));
  delay(300);
  ledShow(CRGB(0, 0, 120));
  delay(300);
}

void runBuzzerTest() {
  if (isBuzzerMuted()) {
    Serial.println("[BUZZER] Muted in DeepFocus/NightMode");
    return;
  }
  tone(BUZZER, kTestToneHz, 140);
  delay(180);
  tone(BUZZER, kTestTone2Hz, 180);
}
