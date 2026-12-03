#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include "config.h"

struct ServerCommand {
    bool success = false;
    String transcription = "";
    String type = "ai_response";
    String action = "none";
    String color = "";
    String displayTitle = "HOLO / AI";
    String displayText = "";
    bool beep = true;
    String beepPattern = "confirm";
    String errorMessage = "";
};

class HoloNetworkClient {
public:
    void init();
    bool connectWiFi();
    void maintainConnection();
    bool checkHealth();
    bool isConnected();
    String getLocalIP();
    int getRSSI();

    // Synchronous WAV upload
    ServerCommand sendAudio(const uint8_t* wavData, size_t wavSize);

    // Non-blocking async WAV upload on Core 0 so Core 1 keeps UI animations at 30 FPS
    bool startSendAudio(const uint8_t* wavData, size_t wavSize);
    bool isRequestInFlight() const { return requestInFlight; }
    bool takeResult(ServerCommand& outCmd);

private:
    unsigned long lastReconnectAttempt = 0;
    volatile bool requestInFlight = false;
    SemaphoreHandle_t doneSem = nullptr;
    ServerCommand asyncResult;

    const uint8_t* pendingWavData = nullptr;
    size_t pendingWavSize = 0;

    static void asyncUploadTask(void* param);
};

extern HoloNetworkClient net;
