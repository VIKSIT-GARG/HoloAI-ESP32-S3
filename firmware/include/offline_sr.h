#pragma once
#include <Arduino.h>
#include "config.h"

#ifdef HOLO_OFFLINE_SR

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

enum OfflineCmdId {
    CMD_HELLO = 0,
    CMD_LED_RED,
    CMD_LED_GREEN,
    CMD_LED_BLUE,
    CMD_LED_YELLOW,
    CMD_LED_CYAN,
    CMD_LED_MAGENTA,
    CMD_LED_WHITE,
    CMD_LED_ORANGE,
    CMD_LED_OFF,
    CMD_ALERT,
    CMD_STATUS,
    CMD_CLEAR,
    CMD_QA_AI,
    CMD_QA_ML,
    CMD_QA_IOT,
    CMD_QA_DL,
    CMD_QA_NN,
    CMD_QA_SR,
    CMD_QA_HOLO,
    CMD_QA_ESP32,
    CMD_QA_JOKE
};

enum OfflineEventType {
    OFFLINE_EV_NONE = 0,
    OFFLINE_EV_WAKEWORD,
    OFFLINE_EV_COMMAND,
    OFFLINE_EV_TIMEOUT
};

struct OfflineSrEvent {
    OfflineEventType type = OFFLINE_EV_NONE;
    int commandId = -1;
    int phraseId = -1;
};

struct OfflineResponse {
    String action = "none"; // "set_led", "alert_mode", "system_status", "clear_screen", "none"
    String color = "cyan";
    String title = "HOLO / AI";
    String text = "";
    bool beep = true;
    String beepPattern = "confirm";
};

class OfflineSRManager {
public:
    bool init();
    void enterCommandMode();
    void enterWakeWordMode();
    bool pollEvent(OfflineSrEvent& outEv);
    float getNormalizedLevel() const { return normalizedLevel; }
    void updateAudioLevel(int32_t rms);
    OfflineResponse buildResponse(int commandId);

    // Public callback bridge for ESP-SR C hooks
    esp_err_t readAudioFrame(void* out, size_t len, size_t* bytesRead, uint32_t timeoutMs);
    void handleSrCallback(int eventType, int commandId, int phraseId);

private:
    QueueHandle_t eventQueue = nullptr;
    volatile float normalizedLevel = 0.0f;
    int32_t* rawScratch = nullptr;
    size_t rawScratchSamples = 0;
};

extern OfflineSRManager offlineSr;

#endif // HOLO_OFFLINE_SR
