#include "hardware_ctrl.h"

HardwareCtrl hw;

void HardwareCtrl::init() {
    // Configure 8-bit PWM on dedicated LEDC channels 1, 2, 3 (leaving ch 0 free for TFT backlight, ch 4 for buzzer)
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    ledcAttachChannel(PIN_LED_RED, 5000, 8, LED_LEDC_CH_R);
    ledcAttachChannel(PIN_LED_GREEN, 5000, 8, LED_LEDC_CH_G);
    ledcAttachChannel(PIN_LED_BLUE, 5000, 8, LED_LEDC_CH_B);
#else
    ledcSetup(LED_LEDC_CH_R, 5000, 8);
    ledcSetup(LED_LEDC_CH_G, 5000, 8);
    ledcSetup(LED_LEDC_CH_B, 5000, 8);
    ledcAttachPin(PIN_LED_RED, LED_LEDC_CH_R);
    ledcAttachPin(PIN_LED_GREEN, LED_LEDC_CH_G);
    ledcAttachPin(PIN_LED_BLUE, LED_LEDC_CH_B);
#endif

    // Reserve dedicated LEDC channel for Arduino ::tone()
    setToneChannel(BUZZER_LEDC_CH);
    pinMode(PIN_BUZZER, OUTPUT);
    digitalWrite(PIN_BUZZER, LOW);

    setLedColor(COLOR_OFF);
}

void HardwareCtrl::setLedRaw(uint8_t r, uint8_t g, uint8_t b) {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    if (LED_COMMON_ANODE) {
        ledcWrite(PIN_LED_RED, 255 - r);
        ledcWrite(PIN_LED_GREEN, 255 - g);
        ledcWrite(PIN_LED_BLUE, 255 - b);
    } else {
        ledcWrite(PIN_LED_RED, r);
        ledcWrite(PIN_LED_GREEN, g);
        ledcWrite(PIN_LED_BLUE, b);
    }
#else
    if (LED_COMMON_ANODE) {
        ledcWrite(LED_LEDC_CH_R, 255 - r);
        ledcWrite(LED_LEDC_CH_G, 255 - g);
        ledcWrite(LED_LEDC_CH_B, 255 - b);
    } else {
        ledcWrite(LED_LEDC_CH_R, r);
        ledcWrite(LED_LEDC_CH_G, g);
        ledcWrite(LED_LEDC_CH_B, b);
    }
#endif
}

LedColor HardwareCtrl::parseColorName(const String& name) {
    String c = name;
    c.toLowerCase();
    c.trim();

    if (c == "red") return COLOR_RED;
    if (c == "green") return COLOR_GREEN;
    if (c == "blue") return COLOR_BLUE;
    if (c == "yellow") return COLOR_YELLOW;
    if (c == "cyan" || c == "aqua" || c == "teal") return COLOR_CYAN;
    if (c == "magenta" || c == "purple" || c == "pink") return COLOR_MAGENTA;
    if (c == "white") return COLOR_WHITE;
    if (c == "orange" || c == "amber") return COLOR_ORANGE;
    if (c == "off") return COLOR_OFF;
    return COLOR_CYAN;
}

void HardwareCtrl::setLedColor(LedColor color) {
    if (color == lastAppliedColor) return;
    lastAppliedColor = color;

    switch (color) {
        case COLOR_OFF:     setLedRaw(0, 0, 0); break;
        case COLOR_RED:     setLedRaw(255, 0, 0); break;
        case COLOR_GREEN:   setLedRaw(0, 255, 0); break;
        case COLOR_BLUE:    setLedRaw(0, 0, 255); break;
        case COLOR_YELLOW:  setLedRaw(255, 190, 0); break;
        case COLOR_CYAN:    setLedRaw(0, 220, 255); break;
        case COLOR_MAGENTA: setLedRaw(220, 0, 255); break;
        case COLOR_WHITE:   setLedRaw(255, 255, 255); break;
        case COLOR_ORANGE:  setLedRaw(255, 55, 0); break;
    }
}

void HardwareCtrl::setLedColorByName(const String& colorName) {
    setLedColor(parseColorName(colorName));
}

void HardwareCtrl::setUserLedOverride(const String& colorName) {
    userLedColor = parseColorName(colorName);
    hasUserLedOverride = true;
    setLedColor(userLedColor);
}

void HardwareCtrl::clearUserLedOverride() {
    hasUserLedOverride = false;
    userLedColor = COLOR_BLUE;
    setLedColor(COLOR_BLUE);
}

void HardwareCtrl::applyIdleLed() {
    setLedColor(hasUserLedOverride ? userLedColor : COLOR_BLUE);
}

void HardwareCtrl::tone(uint32_t frequency, uint32_t duration_ms) {
    if (frequency == 0 || duration_ms == 0) return;
    ::tone(PIN_BUZZER, frequency, duration_ms);
}

void HardwareCtrl::noTone() {
    ::noTone(PIN_BUZZER);
    digitalWrite(PIN_BUZZER, LOW);
}

void HardwareCtrl::playBeep(BeepType type) {
    switch (type) {
        case BEEP_STARTUP:
            tone(1000, 90);
            delay(130);
            tone(1500, 130);
            delay(140);
            break;

        case BEEP_LISTEN:
            tone(1200, 75);
            break;

        case BEEP_CONFIRM:
            tone(1800, 110);
            break;

        case BEEP_ERROR:
            for (int i = 0; i < 3; i++) {
                tone(420, 80);
                delay(130);
            }
            break;

        case BEEP_ALERT:
            setAlertActive(true);
            break;

        case BEEP_NONE:
        default:
            break;
    }
}

void HardwareCtrl::playBeepByName(const String& pattern) {
    String p = pattern;
    p.toLowerCase();
    p.trim();

    if (p == "startup") playBeep(BEEP_STARTUP);
    else if (p == "listen" || p == "listening") playBeep(BEEP_LISTEN);
    else if (p == "confirm") playBeep(BEEP_CONFIRM);
    else if (p == "error") playBeep(BEEP_ERROR);
    else if (p == "alert") playBeep(BEEP_ALERT);
    else if (p == "none") playBeep(BEEP_NONE);
    else playBeep(BEEP_CONFIRM);
}

void HardwareCtrl::setAlertActive(bool active) {
    alertActive = active;
    if (!active) {
        noTone();
        lastAppliedColor = (LedColor)-1;
    }
}

void HardwareCtrl::updateAlertSiren() {
    if (!alertActive) return;

    unsigned long now = millis();
    if (now - lastSirenToggle >= 250) {
        lastSirenToggle = now;
        sirenHigh = !sirenHigh;
        lastAppliedColor = (LedColor)-1;
        if (sirenHigh) {
            ::tone(PIN_BUZZER, 1400, 240);
            setLedRaw(255, 0, 0);
        } else {
            ::tone(PIN_BUZZER, 800, 240);
            setLedRaw(0, 0, 255);
        }
    }
}
