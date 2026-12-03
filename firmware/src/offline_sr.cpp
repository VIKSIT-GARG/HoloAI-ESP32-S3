#ifdef HOLO_OFFLINE_SR

#include "offline_sr.h"
#include "ESP_I2S.h"
#include "esp32-hal-sr.h"
#include <math.h>

OfflineSRManager offlineSr;
static I2SClass srI2s;

// Clean English phrases tuned for MultiNet 7 + flite_g2p (avoid acronyms/digits)
static const sr_cmd_t kOfflineCommands[] = {
    {CMD_HELLO,       "hello holo"},
    {CMD_HELLO,       "hi holo"},
    {CMD_HELLO,       "good morning"},

    {CMD_LED_RED,     "turn the light red"},
    {CMD_LED_RED,     "turn red"},
    {CMD_LED_RED,     "red light"},

    {CMD_LED_GREEN,   "turn the light green"},
    {CMD_LED_GREEN,   "turn green"},
    {CMD_LED_GREEN,   "green light"},

    {CMD_LED_BLUE,    "turn the light blue"},
    {CMD_LED_BLUE,    "turn blue"},
    {CMD_LED_BLUE,    "blue light"},

    {CMD_LED_YELLOW,  "turn the light yellow"},
    {CMD_LED_YELLOW,  "turn yellow"},
    {CMD_LED_YELLOW,  "yellow light"},

    {CMD_LED_CYAN,    "turn the light cyan"},
    {CMD_LED_CYAN,    "turn cyan"},

    {CMD_LED_MAGENTA, "turn the light purple"},
    {CMD_LED_MAGENTA, "turn purple"},
    {CMD_LED_MAGENTA, "turn magenta"},

    {CMD_LED_WHITE,   "turn the light white"},
    {CMD_LED_WHITE,   "turn white"},

    {CMD_LED_ORANGE,  "turn the light orange"},
    {CMD_LED_ORANGE,  "turn orange"},

    {CMD_LED_OFF,     "turn off the light"},
    {CMD_LED_OFF,     "switch off the light"},
    {CMD_LED_OFF,     "light off"},

    {CMD_ALERT,       "activate alert mode"},
    {CMD_ALERT,       "emergency mode"},
    {CMD_ALERT,       "trigger alert"},

    {CMD_STATUS,      "check system status"},
    {CMD_STATUS,      "show system status"},
    {CMD_STATUS,      "system info"},

    {CMD_CLEAR,       "clear the screen"},
    {CMD_CLEAR,       "return to idle"},
    {CMD_CLEAR,       "stop alert"},

    {CMD_QA_AI,       "what is artificial intelligence"},
    {CMD_QA_AI,       "explain artificial intelligence"},

    {CMD_QA_ML,       "what is machine learning"},
    {CMD_QA_ML,       "explain machine learning"},

    {CMD_QA_IOT,      "what is internet of things"},
    {CMD_QA_IOT,      "explain internet of things"},

    {CMD_QA_DL,       "what is deep learning"},
    {CMD_QA_NN,       "what is neural network"},
    {CMD_QA_SR,       "what is speech recognition"},

    {CMD_QA_HOLO,     "who are you"},
    {CMD_QA_HOLO,     "what can you do"},

    {CMD_QA_ESP32,    "tell me about your hardware"},
    {CMD_QA_JOKE,     "tell me a joke"}
};

static esp_err_t cFillAudio(void* arg, void* out, size_t len, size_t* bytesRead, uint32_t timeoutMs) {
    return static_cast<OfflineSRManager*>(arg)->readAudioFrame(out, len, bytesRead, timeoutMs);
}

static void cSrEvent(void* arg, sr_event_t event, int commandId, int phraseId) {
    static_cast<OfflineSRManager*>(arg)->handleSrCallback(static_cast<int>(event), commandId, phraseId);
}

static int16_t clamp16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return static_cast<int16_t>(v);
}

bool OfflineSRManager::init() {
    if (!eventQueue) {
        eventQueue = xQueueCreate(8, sizeof(OfflineSrEvent));
    }
    if (!eventQueue) {
        Serial.println("[SR] ERROR: Failed to create event queue.");
        return false;
    }

    srI2s.setTimeout(1000);
    srI2s.setPins(I2S_SCK_PIN, I2S_WS_PIN, -1, I2S_SD_PIN);
    if (!srI2s.begin(
            I2S_MODE_STD,
            AUDIO_SAMPLE_RATE,
            I2S_DATA_BIT_WIDTH_32BIT,
            I2S_SLOT_MODE_MONO,
            I2S_STD_SLOT_LEFT)) {
        Serial.println("[SR] ERROR: Failed to initialize I2S for INMP441!");
        return false;
    }

    rawScratchSamples = 1024;
    rawScratch = static_cast<int32_t*>(heap_caps_malloc(rawScratchSamples * sizeof(int32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!rawScratch) {
        Serial.println("[SR] ERROR: Failed to allocate scratch DMA buffer!");
        return false;
    }

    Serial.println("[SR] Loading WakeNet + MultiNet models from flash partition...");
    esp_err_t err = sr_start(
        cFillAudio,
        this,
        SR_CHANNELS_MONO,
        SR_MODE_WAKEWORD,
        "M",
        kOfflineCommands,
        sizeof(kOfflineCommands) / sizeof(sr_cmd_t),
        cSrEvent,
        this
    );

    if (err != ESP_OK) {
        Serial.printf("[SR] ERROR: sr_start failed (%d). Verify srmodels.bin is flashed at 0xC10000.\n", err);
        return false;
    }

    Serial.println("[SR] Offline AI ready! Wake word: 'Hi ESP' (or press BOOT).");
    return true;
}

esp_err_t OfflineSRManager::readAudioFrame(void* out, size_t len, size_t* bytesRead, uint32_t timeoutMs) {
    if (!bytesRead) return ESP_ERR_INVALID_ARG;
    *bytesRead = 0;

    i2s_chan_handle_t rx = srI2s.rxChan();
    if (!rx || !out || len == 0) {
        return ESP_FAIL;
    }

    size_t requestedSamples = len / sizeof(int16_t);
    if (requestedSamples > rawScratchSamples) {
        int32_t* grown = static_cast<int32_t*>(
            heap_caps_realloc(rawScratch, requestedSamples * sizeof(int32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
        );
        if (!grown) return ESP_ERR_NO_MEM;
        rawScratch = grown;
        rawScratchSamples = requestedSamples;
    }

    size_t rawReadBytes = 0;
    esp_err_t err = i2s_channel_read(rx, rawScratch, requestedSamples * sizeof(int32_t), &rawReadBytes, timeoutMs);
    if (err != ESP_OK || rawReadBytes == 0) {
        return err;
    }

    size_t count = rawReadBytes / sizeof(int32_t);
    if (count == 0) return ESP_OK;

    // Remove INMP441 hardware DC bias in 32-bit space and boost 24-bit MSB (>> 14)
    int64_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += (rawScratch[i] >> 14);
    }
    int32_t dcOffset = static_cast<int32_t>(sum / static_cast<int64_t>(count));

    int64_t energySum = 0;
    int16_t* dst = static_cast<int16_t*>(out);
    for (size_t i = 0; i < count; i++) {
        int16_t s = clamp16((rawScratch[i] >> 14) - dcOffset);
        dst[i] = s;
        energySum += static_cast<int64_t>(s) * s;
    }

    *bytesRead = count * sizeof(int16_t);
    int32_t rms = static_cast<int32_t>(sqrt(static_cast<double>(energySum) / static_cast<double>(count)));
    updateAudioLevel(rms);
    return ESP_OK;
}

void OfflineSRManager::updateAudioLevel(int32_t rms) {
    float level = static_cast<float>(rms) / 3500.0f;
    if (level > 1.0f) level = 1.0f;
    normalizedLevel = level;
}

void OfflineSRManager::handleSrCallback(int eventType, int commandId, int phraseId) {
    sr_event_t ev = static_cast<sr_event_t>(eventType);
    OfflineSrEvent msg;

    switch (ev) {
        case SR_EVENT_WAKEWORD:
        case SR_EVENT_WAKEWORD_CHANNEL:
            msg.type = OFFLINE_EV_WAKEWORD;
            msg.commandId = commandId;
            // Pause WakeNet while main loop plays chime, then main loop enters SR_MODE_COMMAND
            sr_set_mode(SR_MODE_OFF);
            break;

        case SR_EVENT_COMMAND:
            msg.type = OFFLINE_EV_COMMAND;
            msg.commandId = commandId;
            msg.phraseId = phraseId;
            sr_set_mode(SR_MODE_OFF);
            break;

        case SR_EVENT_TIMEOUT:
            msg.type = OFFLINE_EV_TIMEOUT;
            sr_set_mode(SR_MODE_WAKEWORD);
            break;

        default:
            return;
    }

    if (eventQueue) {
        xQueueSend(eventQueue, &msg, 0);
    }
}

void OfflineSRManager::enterCommandMode() {
    sr_set_mode(SR_MODE_COMMAND);
}

void OfflineSRManager::enterWakeWordMode() {
    sr_set_mode(SR_MODE_WAKEWORD);
}

bool OfflineSRManager::pollEvent(OfflineSrEvent& outEv) {
    if (!eventQueue) return false;
    return (xQueueReceive(eventQueue, &outEv, 0) == pdTRUE);
}

OfflineResponse OfflineSRManager::buildResponse(int commandId) {
    OfflineResponse r;
    switch (commandId) {
        case CMD_HELLO:
            r.action = "none";
            r.color = "blue";
            r.title = "HELLO HOLO";
            r.text = "Hello! I am HoloAI running 100% offline on ESP32-S3 with on-chip neural speech AI.";
            break;

        case CMD_LED_RED:
            r.action = "set_led"; r.color = "red"; r.title = "LED CONTROL";
            r.text = "Light activated: RED.";
            break;
        case CMD_LED_GREEN:
            r.action = "set_led"; r.color = "green"; r.title = "LED CONTROL";
            r.text = "Light activated: GREEN.";
            break;
        case CMD_LED_BLUE:
            r.action = "set_led"; r.color = "blue"; r.title = "LED CONTROL";
            r.text = "Light activated: BLUE.";
            break;
        case CMD_LED_YELLOW:
            r.action = "set_led"; r.color = "yellow"; r.title = "LED CONTROL";
            r.text = "Light activated: YELLOW.";
            break;
        case CMD_LED_CYAN:
            r.action = "set_led"; r.color = "cyan"; r.title = "LED CONTROL";
            r.text = "Light activated: CYAN.";
            break;
        case CMD_LED_MAGENTA:
            r.action = "set_led"; r.color = "magenta"; r.title = "LED CONTROL";
            r.text = "Light activated: PURPLE.";
            break;
        case CMD_LED_WHITE:
            r.action = "set_led"; r.color = "white"; r.title = "LED CONTROL";
            r.text = "Light activated: WHITE.";
            break;
        case CMD_LED_ORANGE:
            r.action = "set_led"; r.color = "orange"; r.title = "LED CONTROL";
            r.text = "Light activated: ORANGE.";
            break;
        case CMD_LED_OFF:
            r.action = "set_led"; r.color = "off"; r.title = "LED CONTROL";
            r.text = "RGB light turned OFF.";
            break;

        case CMD_ALERT:
            r.action = "alert_mode"; r.color = "red"; r.title = "SECURITY ALERT";
            r.text = "Emergency alert active!";
            r.beepPattern = "alert";
            break;

        case CMD_STATUS:
            r.action = "system_status"; r.color = "cyan"; r.title = "SYSTEM STATUS";
            r.text = ""; // Populated with live PSRAM/Heap/Uptime in main.cpp
            break;

        case CMD_CLEAR:
            r.action = "clear_screen"; r.color = "blue"; r.title = "HOLO / OS";
            r.text = "Returned to idle screen.";
            break;

        case CMD_QA_AI:
            r.title = "ARTIFICIAL INT";
            r.text = "Artificial Intelligence enables machines to learn patterns, understand speech, and make smart decisions like humans.";
            break;

        case CMD_QA_ML:
            r.title = "MACHINE LEARN";
            r.text = "Machine Learning trains algorithms on data so computers improve predictions automatically without hard-coded rules.";
            break;

        case CMD_QA_IOT:
            r.title = "INTERNET THING";
            r.text = "IoT connects embedded sensors and smart controllers so physical devices can sense, actuate, and exchange live data.";
            break;

        case CMD_QA_DL:
            r.title = "DEEP LEARNING";
            r.text = "Deep Learning uses multi-layer neural networks to process audio, vision, and complex patterns directly from raw signals.";
            break;

        case CMD_QA_NN:
            r.title = "NEURAL NETWORK";
            r.text = "A neural network is a stack of connected nodes inspired by neurons that weights signals to classify inputs or speech.";
            break;

        case CMD_QA_SR:
            r.title = "SPEECH RECOG";
            r.text = "On-chip speech AI converts microphone audio into spectrograms and matches spoken commands using WakeNet and MultiNet.";
            break;

        case CMD_QA_HOLO:
            r.title = "ABOUT HOLOAI";
            r.text = "I am HoloAI! I run WakeNet and MultiNet offline on ESP32-S3 to control hardware and explain tech concepts.";
            break;

        case CMD_QA_ESP32:
            r.title = "HARDWARE SPEC";
            r.text = "Powered by ESP32-S3 N16R8 at 240MHz with 16MB Flash, 8MB Octal PSRAM, INMP441 I2S mic, and 1.8in ST7735 TFT.";
            break;

        case CMD_QA_JOKE:
            r.title = "TECH HUMOR";
            r.text = "Why do embedded engineers hate Wi-Fi routers? Because everything works great until you need a live demo!";
            break;

        default:
            r.title = "HOLO / AI";
            r.text = "Command recognized.";
            break;
    }
    return r;
}

#endif // HOLO_OFFLINE_SR
