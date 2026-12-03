#ifndef HOLO_OFFLINE_SR
#include "network_client.h"

HoloNetworkClient net;

void HoloNetworkClient::init() {
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false); // Keep Wi-Fi radio active for reliable local TCP
    WiFi.setTxPower(WIFI_POWER_17dBm); // Reduce TX peak current spikes on USB power
    WiFi.setAutoReconnect(true);
    if (!doneSem) {
        doneSem = xSemaphoreCreateBinary();
    }
}

bool HoloNetworkClient::connectWiFi() {
    if (WiFi.status() == WL_CONNECTED) {
        return true;
    }

    Serial.printf("[WiFi] Connecting to %s...\n", WIFI_SSID);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 10000) {
        delay(250);
        Serial.print(".");
    }
    Serial.println();

    if (WiFi.status() == WL_CONNECTED) {
        WiFi.setSleep(false);
        delay(300); // Allow AP link & ARP to settle after association
        Serial.printf("[WiFi] Connected! IP: %s (RSSI: %d dBm)\n",
                      WiFi.localIP().toString().c_str(), WiFi.RSSI());
        return true;
    }

    Serial.println("[WiFi] Connection failed!");
    return false;
}

void HoloNetworkClient::maintainConnection() {
    if (WiFi.status() == WL_CONNECTED) return;
    unsigned long now = millis();
    if (now - lastReconnectAttempt >= 10000) {
        lastReconnectAttempt = now;
        Serial.println("[WiFi] Reconnecting in background...");
        WiFi.disconnect(false);
        WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
    }
}

bool HoloNetworkClient::checkHealth() {
    if (!isConnected()) return false;
    for (int attempt = 0; attempt < 2; attempt++) {
        HTTPClient http;
        http.setReuse(false);
        http.setConnectTimeout(4000);
        http.setTimeout(5000);
        if (!http.begin(BACKEND_HEALTH_URL)) {
            return false;
        }
        int code = http.GET();
        http.end();
        Serial.printf("[HTTP] Health check %s (attempt %d) -> %d\n", BACKEND_HEALTH_URL, attempt + 1, code);
        if (code == HTTP_CODE_OK || code == 200) {
            return true;
        }
        delay(250);
    }
    return false;
}

bool HoloNetworkClient::isConnected() {
    return (WiFi.status() == WL_CONNECTED);
}

String HoloNetworkClient::getLocalIP() {
    if (isConnected()) {
        return WiFi.localIP().toString();
    }
    return "Disconnected";
}

int HoloNetworkClient::getRSSI() {
    if (isConnected()) {
        return WiFi.RSSI();
    }
    return 0;
}

ServerCommand HoloNetworkClient::sendAudio(const uint8_t* wavData, size_t wavSize) {
    ServerCommand cmd;

    if (!isConnected()) {
        cmd.success = false;
        cmd.errorMessage = "Wi-Fi not connected";
        cmd.displayTitle = "WIFI ERROR";
        cmd.displayText = "Cannot reach AI backend. Wi-Fi disconnected.";
        cmd.beepPattern = "error";
        return cmd;
    }

    if (!wavData || wavSize < 100) {
        cmd.success = false;
        cmd.errorMessage = "Invalid audio buffer";
        cmd.displayTitle = "AUDIO ERROR";
        cmd.displayText = "Audio buffer empty or corrupted.";
        cmd.beepPattern = "error";
        return cmd;
    }

    int httpCode = -1;
    String payload;
    Serial.printf("[HTTP] POSTing %u bytes of audio to %s...\n", wavSize, BACKEND_AUDIO_URL);

    for (int attempt = 0; attempt < 2; attempt++) {
        HTTPClient http;
        http.setReuse(false);
        http.setConnectTimeout(6000);
        http.setTimeout(25000);

        if (!http.begin(BACKEND_AUDIO_URL)) {
            cmd.success = false;
            cmd.errorMessage = "Failed to begin HTTP connection";
            cmd.displayTitle = "SERVER ERROR";
            cmd.displayText = "Could not connect to AI backend URL.";
            cmd.beepPattern = "error";
            return cmd;
        }

        http.addHeader("Content-Type", "audio/wav");
        httpCode = http.POST(const_cast<uint8_t*>(wavData), wavSize);
        if (httpCode == HTTP_CODE_OK || httpCode == 200) {
            payload = http.getString();
            http.end();
            break;
        }
        Serial.printf("[HTTP] POST attempt %d failed, error: %s (code: %d)\n",
                      attempt + 1, http.errorToString(httpCode).c_str(), httpCode);
        http.end();
        if (httpCode >= 400 || attempt == 1) {
            break;
        }
        delay(250);
    }

    if (httpCode == HTTP_CODE_OK || httpCode == 200) {
        Serial.println("[HTTP] Server Response JSON:");
        Serial.println(payload);

        JsonDocument doc;
        DeserializationError error = deserializeJson(doc, payload);

        if (!error) {
            cmd.success = true;
            cmd.transcription = doc["transcription"] | "";
            cmd.type = doc["type"] | "ai_response";
            cmd.action = doc["action"] | "none";
            cmd.color = doc["color"] | "cyan";
            cmd.displayTitle = doc["display_title"] | "HOLO / AI";
            cmd.displayText = doc["display_text"] | "";
            cmd.beep = doc["beep"] | true;
            cmd.beepPattern = doc["beep_pattern"] | "confirm";
        } else {
            Serial.printf("[JSON] Deserialization failed: %s\n", error.c_str());
            cmd.success = false;
            cmd.errorMessage = "Malformed JSON from server";
            cmd.displayTitle = "PARSING ERROR";
            cmd.displayText = "Server returned invalid JSON format.";
            cmd.beepPattern = "error";
        }
    } else {
        cmd.success = false;
        cmd.errorMessage = HTTPClient::errorToString(httpCode);
        cmd.displayTitle = "NETWORK ERROR";
        cmd.displayText = "Backend unreachable (HTTP " + String(httpCode) + "). Check server IP.";
        cmd.beepPattern = "error";
    }

    return cmd;
}

void HoloNetworkClient::asyncUploadTask(void* param) {
    HoloNetworkClient* self = static_cast<HoloNetworkClient*>(param);
    self->asyncResult = self->sendAudio(self->pendingWavData, self->pendingWavSize);
    self->requestInFlight = false;
    xSemaphoreGive(self->doneSem);
    vTaskDelete(NULL);
}

bool HoloNetworkClient::startSendAudio(const uint8_t* wavData, size_t wavSize) {
    if (requestInFlight || !doneSem) return false;
    // Drain any stale completion token
    xSemaphoreTake(doneSem, 0);

    pendingWavData = wavData;
    pendingWavSize = wavSize;
    requestInFlight = true;

    BaseType_t ok = xTaskCreatePinnedToCore(
        asyncUploadTask,
        "holo_http",
        8192,
        this,
        1,
        nullptr,
        0
    );
    if (ok != pdPASS) {
        requestInFlight = false;
        asyncResult = sendAudio(wavData, wavSize);
        xSemaphoreGive(doneSem);
    }
    return true;
}

bool HoloNetworkClient::takeResult(ServerCommand& outCmd) {
    if (!doneSem) return false;
    if (xSemaphoreTake(doneSem, 0) == pdTRUE) {
        outCmd = asyncResult;
        return true;
    }
    return false;
}
#endif // !HOLO_OFFLINE_SR
