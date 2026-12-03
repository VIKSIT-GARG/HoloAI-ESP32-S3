#pragma once
#include <Arduino.h>
#include <vector>
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "config.h"

enum UIState {
    UI_STATE_BOOT,
    UI_STATE_IDLE,
    UI_STATE_LISTENING,
    UI_STATE_PROCESSING,
    UI_STATE_RESPONSE,
    UI_STATE_ALERT
};

class HoloDisplay {
public:
    void init();
    void setState(UIState state);
    UIState getState() const { return currentState; }

    void update(); // Called frequently in loop() for ~30 FPS animations
    void setAudioLevel(float level); // 0.0 to 1.0 for audio visualizer
    void showResponse(const String& title, const String& text);
    void showBootProgress(const String& status, int percent);
    void triggerAlert(const String& title, const String& text);
    void setWifiStatus(bool connected, const String& ip = "");
    unsigned long getResponseHoldDurationMs() const;

private:
    UIState currentState = UI_STATE_BOOT;

    // Animation state variables
    unsigned long lastAnimUpdate = 0;
    int animFrame = 0;
    float currentAudioLevel = 0.0f;
    float smoothedAudioLevel = 0.0f;

    // Response text & pagination storage
    String responseTitle = "HOLO / AI";
    String responseText = "Ready for instructions.";
    std::vector<std::vector<String>> responsePages;
    size_t currentPage = 0;
    unsigned long pageSwitchTimer = 0;

    // Alert storage
    String alertMessage = "ALERT TRIGGERED";

    // Wi-Fi info
    bool wifiConnected = false;
    String wifiIp = "Disconnected";

    // Sub-renderers (rendered onto sprite then pushed to screen)
    void renderIdleScreen();
    void renderListeningScreen();
    void renderProcessingScreen();
    void renderResponseScreen();
    void renderAlertScreen();

    // Helper drawing routines
    void drawHeader(const char* title, uint16_t headerColor);
    void drawFooter(const char* leftText, const char* rightText, uint16_t color, bool showDot = true);
    void drawCyberEyes(int centerX, int centerY, bool blinking, float lookAngle);
    void buildResponsePages(const String& text);
};

extern HoloDisplay display;
