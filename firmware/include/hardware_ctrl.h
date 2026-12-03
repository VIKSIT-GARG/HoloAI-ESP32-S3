#pragma once
#include <Arduino.h>
#include "config.h"

enum LedColor {
    COLOR_OFF,
    COLOR_BLUE,
    COLOR_GREEN,
    COLOR_YELLOW,
    COLOR_CYAN,
    COLOR_RED,
    COLOR_MAGENTA,
    COLOR_WHITE,
    COLOR_ORANGE
};

enum BeepType {
    BEEP_STARTUP,
    BEEP_LISTEN,
    BEEP_CONFIRM,
    BEEP_ALERT,
    BEEP_ERROR,
    BEEP_NONE
};

class HardwareCtrl {
public:
    void init();
    void setLedColor(LedColor color);
    void setLedColorByName(const String& colorName);
    void setLedRaw(uint8_t r, uint8_t g, uint8_t b);

    // Persistent user LED color override (e.g. "turn the light green" persists in Idle)
    void setUserLedOverride(const String& colorName);
    void clearUserLedOverride();
    void applyIdleLed();

    void playBeep(BeepType type);
    void playBeepByName(const String& pattern);
    void tone(uint32_t frequency, uint32_t duration_ms);
    void noTone();

    void updateAlertSiren();
    void setAlertActive(bool active);

private:
    bool alertActive = false;
    unsigned long lastSirenToggle = 0;
    bool sirenHigh = false;

    bool hasUserLedOverride = false;
    LedColor userLedColor = COLOR_BLUE;
    LedColor lastAppliedColor = (LedColor)-1;

    static LedColor parseColorName(const String& colorName);
};

extern HardwareCtrl hw;
