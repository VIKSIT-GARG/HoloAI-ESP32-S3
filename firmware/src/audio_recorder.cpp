#ifndef HOLO_OFFLINE_SR
#include "audio_recorder.h"
#include <math.h>

AudioRecorder recorder;

#define WAV_HEADER_SIZE 44

int16_t AudioRecorder::clampSample(int32_t val) {
    if (val > 32767) return 32767;
    if (val < -32768) return -32768;
    return (int16_t)val;
}

void AudioRecorder::pushPreRollSample(int16_t sample) {
    if (!preRollBuffer || preRollCapacitySamples == 0) return;
    preRollBuffer[preRollWriteIdx] = sample;
    preRollWriteIdx = (preRollWriteIdx + 1) % preRollCapacitySamples;
    if (preRollCount < preRollCapacitySamples) {
        preRollCount++;
    }
}

void AudioRecorder::resetPreRoll() {
    preRollWriteIdx = 0;
    preRollCount = 0;
    vadCooldownUntil = millis() + VAD_COOLDOWN_MS;
    if (wavBuffer) {
        i2s_zero_dma_buffer(I2S_PORT);
    }
}

bool AudioRecorder::init() {
    // 1. Allocate WAV buffer in 8MB Octal PSRAM (fallback to internal RAM)
    bufferCapacity = WAV_HEADER_SIZE + AUDIO_BUFFER_SIZE;
    preRollCapacitySamples = (AUDIO_SAMPLE_RATE * AUDIO_PREROLL_MS) / 1000;

    if (psramFound()) {
        wavBuffer = (uint8_t*)ps_malloc(bufferCapacity);
        preRollBuffer = (int16_t*)ps_malloc(preRollCapacitySamples * sizeof(int16_t));
        if (wavBuffer) {
            Serial.printf("[Audio] Allocated %u WAV bytes + %u pre-roll samples in PSRAM (Free PSRAM: %u bytes)\n",
                          bufferCapacity, preRollCapacitySamples, ESP.getFreePsram());
        }
    }

    if (!wavBuffer) {
        wavBuffer = (uint8_t*)malloc(bufferCapacity);
        if (wavBuffer) {
            Serial.printf("[Audio] Allocated %u bytes in Internal RAM\n", bufferCapacity);
        } else {
            Serial.println("[Audio] ERROR: Failed to allocate audio buffer!");
            return false;
        }
    }
    if (!preRollBuffer) {
        preRollBuffer = (int16_t*)malloc(preRollCapacitySamples * sizeof(int16_t));
    }

    // 2. Configure I2S for INMP441 (24-bit data MSB-aligned in 32-bit frame)
    i2s_config_t i2s_config = {
        .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
        .sample_rate = AUDIO_SAMPLE_RATE,
        .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
        .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
        .communication_format = I2S_COMM_FORMAT_STAND_I2S,
        .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
        .dma_buf_count = 6,
        .dma_buf_len = 512,
        .use_apll = false,
        .tx_desc_auto_clear = false,
        .fixed_mclk = 0
    };

    i2s_pin_config_t pin_config = {
        .bck_io_num = I2S_SCK_PIN,
        .ws_io_num = I2S_WS_PIN,
        .data_out_num = -1,
        .data_in_num = I2S_SD_PIN
    };

    esp_err_t err = i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL);
    if (err != ESP_OK) {
        Serial.printf("[Audio] Failed to install I2S driver: %d\n", err);
        return false;
    }

    err = i2s_set_pin(I2S_PORT, &pin_config);
    if (err != ESP_OK) {
        Serial.printf("[Audio] Failed to set I2S pins: %d\n", err);
        return false;
    }

    i2s_zero_dma_buffer(I2S_PORT);
    vadCooldownUntil = millis() + 500;
    Serial.println("[Audio] INMP441 I2S initialized successfully.");
    return true;
}

void AudioRecorder::writeWavHeader(uint8_t* dest, uint32_t pcmDataBytes) {
    uint32_t sampleRate = AUDIO_SAMPLE_RATE;
    uint16_t numChannels = 1;
    uint16_t bitsPerSample = AUDIO_BITS_PER_SAMPLE;
    uint32_t byteRate = sampleRate * numChannels * (bitsPerSample / 8);
    uint16_t blockAlign = numChannels * (bitsPerSample / 8);
    uint32_t totalFileSize = pcmDataBytes + 36;

    // RIFF chunk descriptor
    dest[0] = 'R'; dest[1] = 'I'; dest[2] = 'F'; dest[3] = 'F';
    dest[4] = (uint8_t)(totalFileSize & 0xFF);
    dest[5] = (uint8_t)((totalFileSize >> 8) & 0xFF);
    dest[6] = (uint8_t)((totalFileSize >> 16) & 0xFF);
    dest[7] = (uint8_t)((totalFileSize >> 24) & 0xFF);
    dest[8] = 'W'; dest[9] = 'A'; dest[10] = 'V'; dest[11] = 'E';

    // "fmt " sub-chunk
    dest[12] = 'f'; dest[13] = 'm'; dest[14] = 't'; dest[15] = ' ';
    dest[16] = 16; dest[17] = 0; dest[18] = 0; dest[19] = 0;
    dest[20] = 1;  dest[21] = 0;
    dest[22] = (uint8_t)(numChannels & 0xFF);
    dest[23] = (uint8_t)((numChannels >> 8) & 0xFF);
    dest[24] = (uint8_t)(sampleRate & 0xFF);
    dest[25] = (uint8_t)((sampleRate >> 8) & 0xFF);
    dest[26] = (uint8_t)((sampleRate >> 16) & 0xFF);
    dest[27] = (uint8_t)((sampleRate >> 24) & 0xFF);
    dest[28] = (uint8_t)(byteRate & 0xFF);
    dest[29] = (uint8_t)((byteRate >> 8) & 0xFF);
    dest[30] = (uint8_t)((byteRate >> 16) & 0xFF);
    dest[31] = (uint8_t)((byteRate >> 24) & 0xFF);
    dest[32] = (uint8_t)(blockAlign & 0xFF);
    dest[33] = (uint8_t)((blockAlign >> 8) & 0xFF);
    dest[34] = (uint8_t)(bitsPerSample & 0xFF);
    dest[35] = (uint8_t)((bitsPerSample >> 8) & 0xFF);

    // "data" sub-chunk
    dest[36] = 'd'; dest[37] = 'a'; dest[38] = 't'; dest[39] = 'a';
    dest[40] = (uint8_t)(pcmDataBytes & 0xFF);
    dest[41] = (uint8_t)((pcmDataBytes >> 8) & 0xFF);
    dest[42] = (uint8_t)((pcmDataBytes >> 16) & 0xFF);
    dest[43] = (uint8_t)((pcmDataBytes >> 24) & 0xFF);
}

bool AudioRecorder::startRecording(bool includePreRoll) {
    if (!wavBuffer) return false;
    currentPcmBytes = 0;
    currentWavSize = 0;
    recording = true;
    recordStartTime = millis();
    lastVoiceTime = millis();

    if (includePreRoll && preRollBuffer && preRollCount > 0) {
        size_t startIdx = (preRollCount == preRollCapacitySamples) ? preRollWriteIdx : 0;
        int16_t* dest16 = (int16_t*)(wavBuffer + WAV_HEADER_SIZE);
        for (size_t i = 0; i < preRollCount; i++) {
            size_t idx = (startIdx + i) % preRollCapacitySamples;
            dest16[i] = preRollBuffer[idx];
        }
        currentPcmBytes = preRollCount * sizeof(int16_t);
        Serial.printf("[Audio] Prepended %u pre-roll samples (%u ms)\n",
                      preRollCount, (preRollCount * 1000) / AUDIO_SAMPLE_RATE);
    } else {
        i2s_zero_dma_buffer(I2S_PORT);
    }

    preRollCount = 0;
    preRollWriteIdx = 0;
    Serial.println("[Audio] Started voice recording...");
    return true;
}

void AudioRecorder::recordChunk() {
    if (!recording) return;

    if (millis() - recordStartTime >= (RECORD_MAX_SECONDS * 1000UL)) {
        stopRecording();
        return;
    }

    int32_t raw_samples[256];
    size_t bytes_read = 0;
    esp_err_t res = i2s_read(I2S_PORT, raw_samples, sizeof(raw_samples), &bytes_read, pdMS_TO_TICKS(20));

    if (res == ESP_OK && bytes_read > 0) {
        size_t samples_read = bytes_read / sizeof(int32_t);
        uint8_t* pcm_dest = wavBuffer + WAV_HEADER_SIZE + currentPcmBytes;
        size_t max_bytes_to_copy = AUDIO_BUFFER_SIZE - currentPcmBytes;
        size_t samples_to_copy = min(samples_read, max_bytes_to_copy / sizeof(int16_t));

        if (samples_to_copy > 0) {
            // Compute block mean in 32-bit space to avoid int16 wraparound before clamping
            int64_t sum = 0;
            for (size_t i = 0; i < samples_to_copy; i++) {
                sum += (raw_samples[i] >> 14);
            }
            int32_t dcOffset = (int32_t)(sum / (int64_t)samples_to_copy);

            int64_t energySum = 0;
            int16_t* dest16 = (int16_t*)pcm_dest;
            for (size_t i = 0; i < samples_to_copy; i++) {
                int32_t centered = (raw_samples[i] >> 14) - dcOffset;
                int16_t sample16 = clampSample(centered);
                dest16[i] = sample16;
                energySum += ((int64_t)sample16 * sample16);
            }

            currentPcmBytes += samples_to_copy * sizeof(int16_t);

            instantEnergy = (int32_t)sqrt((double)energySum / (double)samples_to_copy);
            normalizedLevel = (float)instantEnergy / 4000.0f;
            if (normalizedLevel > 1.0f) normalizedLevel = 1.0f;

            if (instantEnergy > VAD_ENERGY_THRESHOLD) {
                lastVoiceTime = millis();
            }
        }

        // Auto-stop after trailing silence (once at least 0.8s of audio has been captured)
        if (currentPcmBytes > (AUDIO_SAMPLE_RATE * sizeof(int16_t) * 4 / 5) &&
            (millis() - lastVoiceTime >= VAD_SILENCE_TIMEOUT_MS)) {
            Serial.println("[Audio] Trailing silence detected. Finalizing recording.");
            stopRecording();
            return;
        }

        if (currentPcmBytes >= AUDIO_BUFFER_SIZE) {
            stopRecording();
        }
    }
}

void AudioRecorder::stopRecording() {
    if (!recording) return;
    recording = false;

    writeWavHeader(wavBuffer, currentPcmBytes);
    currentWavSize = WAV_HEADER_SIZE + currentPcmBytes;
    vadCooldownUntil = millis() + VAD_COOLDOWN_MS;

    Serial.printf("[Audio] Finished recording: %u PCM bytes (%u total WAV bytes)\n",
                  currentPcmBytes, currentWavSize);
}

bool AudioRecorder::checkVoiceTrigger() {
    if (!wavBuffer) return false;

    int32_t raw_samples[128];
    size_t bytes_read = 0;
    esp_err_t res = i2s_read(I2S_PORT, raw_samples, sizeof(raw_samples), &bytes_read, pdMS_TO_TICKS(10));

    if (res == ESP_OK && bytes_read > 0) {
        size_t samples_read = bytes_read / sizeof(int32_t);
        if (samples_read == 0) return false;

        int64_t sum = 0;
        for (size_t i = 0; i < samples_read; i++) {
            sum += (raw_samples[i] >> 14);
        }
        int32_t dcOffset = (int32_t)(sum / (int64_t)samples_read);

        int64_t energySum = 0;
        for (size_t i = 0; i < samples_read; i++) {
            int16_t sample16 = clampSample((raw_samples[i] >> 14) - dcOffset);
            pushPreRollSample(sample16);
            energySum += ((int64_t)sample16 * sample16);
        }

        instantEnergy = (int32_t)sqrt((double)energySum / (double)samples_read);
        normalizedLevel = (float)instantEnergy / 4000.0f;
        if (normalizedLevel > 1.0f) normalizedLevel = 1.0f;

        if (millis() < vadCooldownUntil) {
            return false;
        }

        if (instantEnergy > (VAD_ENERGY_THRESHOLD + 250)) {
            return true;
        }
    }
    return false;
}
#endif // !HOLO_OFFLINE_SR
