#include <Arduino.h>
#include "config.h"
#include "hardware_ctrl.h"
#include "display_ui.h"

#ifdef HOLO_OFFLINE_SR
#include "offline_sr.h"
#else
#include "audio_recorder.h"
#include "network_client.h"
#endif

enum AppState {
    APP_IDLE,
    APP_LISTENING,
    APP_PROCESSING,
    APP_RESPONSE_DISPLAY,
    APP_ALERT
};

static AppState appState = APP_IDLE;
static unsigned long stateTimer = 0;

static bool currentButtonState = HIGH;
static bool lastRawButton = HIGH;
static unsigned long lastDebounceTime = 0;

#ifdef HOLO_OFFLINE_SR
static unsigned long responseHoldMs = RESPONSE_HOLD_MS;

static void returnToIdleOffline() {
    hw.setAlertActive(false);
    hw.applyIdleLed();
    offlineSr.enterWakeWordMode();
    display.setState(UI_STATE_IDLE);
    appState = APP_IDLE;
}

static void triggerOfflineListening(bool fromWakeWord) {
    if (appState == APP_LISTENING) return;

    Serial.printf("[App] Switching to LISTENING (trigger=%s)\n",
                  fromWakeWord ? "WAKEWORD" : "BUTTON");
    hw.setAlertActive(false);
    hw.setLedColor(COLOR_GREEN);
    display.setState(UI_STATE_LISTENING);
    display.setAudioLevel(0.0f);

    hw.playBeep(BEEP_LISTEN);
    delay(95); // Let buzzer chirp fade before MultiNet listens

    OfflineSrEvent stale;
    while (offlineSr.pollEvent(stale)) {}
    offlineSr.enterCommandMode();
    appState = APP_LISTENING;
}
#else
static unsigned long lastWifiSyncMs = 0;
static bool processingStarted = false;

void triggerListening(bool fromVad) {
    if (appState == APP_LISTENING || appState == APP_PROCESSING) return;

    Serial.printf("[App] Switching to LISTENING state (trigger=%s)\n", fromVad ? "VAD" : "BUTTON");
    hw.setAlertActive(false);
    hw.setLedColor(COLOR_GREEN);
    display.setState(UI_STATE_LISTENING);

    if (!fromVad) {
        hw.playBeep(BEEP_LISTEN);
        delay(85); // Allow short chirp to settle before mic capture
    }

    recorder.startRecording(fromVad);
    appState = APP_LISTENING;
}
#endif

String buildLiveSystemStatusText() {
    char buf[160];
    unsigned long upSec = millis() / 1000;
#ifdef HOLO_OFFLINE_SR
    snprintf(
        buf,
        sizeof(buf),
        "Mode:OFFLINE ESP-SR(wn9+mn7) PSRAM:%uKB Heap:%uKB Up:%lus",
        (unsigned)(ESP.getFreePsram() / 1024),
        (unsigned)(ESP.getFreeHeap() / 1024),
        upSec
    );
#else
    snprintf(
        buf,
        sizeof(buf),
        "WiFi:%s IP:%s RSSI:%ddBm PSRAM:%uKB Heap:%uKB Up:%lus",
        net.isConnected() ? "OK" : "OFF",
        net.getLocalIP().c_str(),
        net.getRSSI(),
        (unsigned)(ESP.getFreePsram() / 1024),
        (unsigned)(ESP.getFreeHeap() / 1024),
        upSec
    );
#endif
    return String(buf);
}

#ifdef HOLO_OFFLINE_SR
static void executeOfflineCommand(int commandId) {
    OfflineResponse res = offlineSr.buildResponse(commandId);
    Serial.printf("[App] Offline Cmd #%d -> action=%s color=%s title=%s\n",
                  commandId, res.action.c_str(), res.color.c_str(), res.title.c_str());

    if (res.action == "alert_mode") {
        display.triggerAlert(res.title, res.text);
        hw.playBeepByName(res.beepPattern);
        appState = APP_ALERT;
        stateTimer = millis();
        return;
    }

    if (res.action == "clear_screen") {
        hw.clearUserLedOverride();
        hw.playBeep(BEEP_CONFIRM);
        returnToIdleOffline();
        return;
    }

    if (res.action == "set_led") {
        hw.setUserLedOverride(res.color);
    } else if (res.action == "system_status") {
        hw.setLedColor(COLOR_CYAN);
        res.text = buildLiveSystemStatusText();
    } else {
        hw.setLedColor(COLOR_CYAN);
    }

    if (res.beep) {
        hw.playBeepByName(res.beepPattern);
    }

    display.showResponse(res.title, res.text);
    responseHoldMs = display.getResponseHoldDurationMs();
    appState = APP_RESPONSE_DISPLAY;
    stateTimer = millis();
}
#endif

static void pollBootButton() {
    int rawBtn = digitalRead(PIN_BUTTON);
    if (rawBtn != lastRawButton) {
        lastDebounceTime = millis();
        lastRawButton = rawBtn;
    }
    if ((millis() - lastDebounceTime) <= 50 || rawBtn == currentButtonState) {
        return;
    }
    currentButtonState = rawBtn;
    if (currentButtonState != LOW) {
        return;
    }
#ifdef HOLO_OFFLINE_SR
    if (appState == APP_LISTENING) {
        Serial.println("[Button] BOOT pressed while listening -> returning to IDLE.");
        returnToIdleOffline();
    } else {
        Serial.println("[Button] BOOT pressed -> starting voice command capture.");
        triggerOfflineListening(false);
    }
#else
    if (appState == APP_LISTENING) {
        Serial.println("[Button] BOOT pressed while listening -> finalizing capture early.");
        recorder.stopRecording();
    } else if (appState != APP_PROCESSING) {
        Serial.println("[Button] BOOT pressed -> starting voice capture.");
        triggerListening(false);
    }
#endif
}

void setup() {
    Serial.begin(115200);
    delay(400);
    Serial.println("\n==========================================");
    Serial.println("   HoloAI - ESP32-S3 N16R8 Assistant");
    Serial.println("==========================================");

    pinMode(PIN_BUTTON, INPUT_PULLUP);

    hw.init();
    hw.setLedColor(COLOR_BLUE);

    display.init();

#ifdef HOLO_OFFLINE_SR
    display.showBootProgress("Loading ESP-SR AI...", 35);

    if (!offlineSr.init()) {
        display.setWifiStatus(false, "ERR");
        display.showBootProgress("ESP-SR Init Failed!", 40);
        hw.playBeep(BEEP_ERROR);
        delay(1500);
    } else {
        display.setWifiStatus(true, "ESP-SR");
        display.showBootProgress("WakeNet + MultiNet OK", 85);
        delay(300);
    }

    display.showBootProgress("Offline AI Ready!", 100);
    delay(350);

    hw.playBeep(BEEP_STARTUP);
    hw.applyIdleLed();
    currentButtonState = digitalRead(PIN_BUTTON);
    lastRawButton = currentButtonState;
    lastDebounceTime = millis();
    display.setState(UI_STATE_IDLE);
    appState = APP_IDLE;
    Serial.printf("[App] Offline Ready! Say 'Hi ESP' or press BOOT. Free PSRAM: %u bytes | Free Heap: %u bytes\n",
                  ESP.getFreePsram(), ESP.getFreeHeap());
#else
    display.showBootProgress("Initializing Audio...", 30);

    if (!recorder.init()) {
        display.showBootProgress("Audio Init Failed!", 40);
        hw.playBeep(BEEP_ERROR);
        delay(1200);
    }

    display.showBootProgress("Connecting Wi-Fi...", 60);
    net.init();
    bool wifiOk = net.connectWiFi();
    display.setWifiStatus(wifiOk, net.getLocalIP());

    if (wifiOk) {
        display.showBootProgress("Checking Backend...", 85);
        bool backendOk = net.checkHealth();
        display.showBootProgress(backendOk ? "Backend Online!" : "Backend Offline", 95);
        delay(450);
    } else {
        display.showBootProgress("Wi-Fi Offline Mode", 90);
        delay(800);
    }

    display.showBootProgress("Ready!", 100);
    delay(350);

    hw.playBeep(BEEP_STARTUP);
    hw.applyIdleLed();
    recorder.resetPreRoll();
    currentButtonState = digitalRead(PIN_BUTTON);
    lastRawButton = currentButtonState;
    lastDebounceTime = millis();
    display.setState(UI_STATE_IDLE);
    appState = APP_IDLE;
    Serial.printf("[App] Ready! Free PSRAM: %u bytes | Free Heap: %u bytes\n",
                  ESP.getFreePsram(), ESP.getFreeHeap());
#endif
}

void loop() {
    // 1. Keep 30 FPS sprite animations and alert siren running non-blocking
    display.update();
    hw.updateAlertSiren();

#ifdef HOLO_OFFLINE_SR
    // 2. Debounced BOOT Button (GPIO 0) handling
    pollBootButton();

    // 3. Finite State Machine
    OfflineSrEvent srEv;
    bool hasSrEv = offlineSr.pollEvent(srEv);

    switch (appState) {
        case APP_IDLE: {
            hw.applyIdleLed();
            if (hasSrEv && srEv.type == OFFLINE_EV_WAKEWORD) {
                triggerOfflineListening(true);
            }
            break;
        }

        case APP_LISTENING: {
            display.setAudioLevel(offlineSr.getNormalizedLevel());
            if (hasSrEv) {
                if (srEv.type == OFFLINE_EV_COMMAND) {
                    executeOfflineCommand(srEv.commandId);
                } else if (srEv.type == OFFLINE_EV_TIMEOUT) {
                    Serial.println("[SR] Command listen timeout.");
                    hw.setLedColor(COLOR_RED);
                    hw.playBeep(BEEP_ERROR);
                    display.showResponse("NOT HEARD", "No command matched. Say Hi ESP or press BOOT.");
                    responseHoldMs = 2500;
                    appState = APP_RESPONSE_DISPLAY;
                    stateTimer = millis();
                }
            }
            break;
        }

        case APP_PROCESSING:
            break;

        case APP_RESPONSE_DISPLAY: {
            if (millis() - stateTimer >= responseHoldMs) {
                Serial.println("[App] Response hold timeout. Returning to IDLE.");
                returnToIdleOffline();
            }
            break;
        }

        case APP_ALERT: {
            if (millis() - stateTimer >= ALERT_HOLD_MS) {
                Serial.println("[App] Alert timeout. Returning to IDLE.");
                returnToIdleOffline();
            }
            break;
        }
    }
#else
    // 2. Periodically refresh Wi-Fi indicator dot
    if (millis() - lastWifiSyncMs >= 1000) {
        lastWifiSyncMs = millis();
        display.setWifiStatus(net.isConnected(), net.getLocalIP());
    }

    // 3. Debounced BOOT Button (GPIO 0) handling
    pollBootButton();

    // 4. Finite State Machine
    switch (appState) {
        case APP_IDLE: {
            net.maintainConnection();
            hw.applyIdleLed();

            if (ENABLE_VOICE_VAD && recorder.checkVoiceTrigger()) {
                Serial.println("[VAD] Speech energy threshold crossed! Auto-triggering listen.");
                triggerListening(true);
            }
            break;
        }

        case APP_LISTENING: {
            recorder.recordChunk();
            display.setAudioLevel(recorder.getNormalizedLevel());

            if (!recorder.isRecording()) {
                Serial.println("[App] Recording complete. Transitioning to PROCESSING.");
                hw.setLedColor(COLOR_YELLOW);
                display.setState(UI_STATE_PROCESSING);
                processingStarted = false;
                appState = APP_PROCESSING;
            }
            break;
        }

        case APP_PROCESSING: {
            if (!processingStarted) {
                processingStarted = true;
                net.startSendAudio(recorder.getWavData(), recorder.getWavSize());
            }

            ServerCommand cmd;
            if (net.takeResult(cmd)) {
                if (cmd.success) {
                    Serial.printf("[App] Action: %s | Color: %s | Title: %s\n",
                                  cmd.action.c_str(), cmd.color.c_str(), cmd.displayTitle.c_str());

                    if (cmd.action == "alert_mode") {
                        display.triggerAlert(cmd.displayTitle, cmd.displayText);
                        hw.playBeepByName(cmd.beepPattern);
                        appState = APP_ALERT;
                        stateTimer = millis();
                        break;
                    }

                    if (cmd.action == "clear_screen") {
                        hw.setAlertActive(false);
                        hw.clearUserLedOverride();
                        hw.playBeep(BEEP_CONFIRM);
                        recorder.resetPreRoll();
                        display.setState(UI_STATE_IDLE);
                        appState = APP_IDLE;
                        break;
                    }

                    if (cmd.action == "set_led") {
                        hw.setUserLedOverride(cmd.color);
                    } else if (cmd.action == "system_status") {
                        hw.setLedColor(COLOR_CYAN);
                        cmd.displayText = buildLiveSystemStatusText();
                    } else {
                        hw.setLedColor(COLOR_CYAN);
                    }

                    if (cmd.beep) {
                        hw.playBeepByName(cmd.beepPattern);
                    }

                    display.showResponse(cmd.displayTitle, cmd.displayText);
                    appState = APP_RESPONSE_DISPLAY;
                    stateTimer = millis();
                } else {
                    Serial.println("[App] Error receiving response from backend.");
                    hw.setLedColor(COLOR_RED);
                    hw.playBeep(BEEP_ERROR);
                    display.showResponse(cmd.displayTitle, cmd.displayText);
                    appState = APP_RESPONSE_DISPLAY;
                    stateTimer = millis();
                }
            }
            break;
        }

        case APP_RESPONSE_DISPLAY: {
            if (millis() - stateTimer >= display.getResponseHoldDurationMs()) {
                Serial.println("[App] Response hold timeout. Returning to IDLE.");
                hw.applyIdleLed();
                recorder.resetPreRoll();
                display.setState(UI_STATE_IDLE);
                appState = APP_IDLE;
            }
            break;
        }

        case APP_ALERT: {
            if (millis() - stateTimer >= ALERT_HOLD_MS) {
                Serial.println("[App] Alert timeout. Returning to IDLE.");
                hw.setAlertActive(false);
                hw.applyIdleLed();
                recorder.resetPreRoll();
                display.setState(UI_STATE_IDLE);
                appState = APP_IDLE;
            }
            break;
        }
    }
#endif
}
