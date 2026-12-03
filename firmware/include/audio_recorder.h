#pragma once
#include <Arduino.h>
#include <driver/i2s.h>
#include "config.h"

class AudioRecorder {
public:
    bool init();
    bool startRecording(bool includePreRoll = false);
    void recordChunk();
    bool isRecording() const { return recording; }
    void stopRecording();

    uint8_t* getWavData() { return wavBuffer; }
    size_t getWavSize() const { return currentWavSize; }

    // Audio energy / VAD helpers
    int32_t getInstantEnergy() const { return instantEnergy; }
    float getNormalizedLevel() const { return normalizedLevel; }
    bool checkVoiceTrigger();
    void resetPreRoll();

private:
    uint8_t* wavBuffer = nullptr;
    size_t bufferCapacity = 0;
    size_t currentPcmBytes = 0;
    size_t currentWavSize = 0;

    // Circular pre-roll buffer so VAD never clips the first syllable
    int16_t* preRollBuffer = nullptr;
    size_t preRollCapacitySamples = 0;
    size_t preRollWriteIdx = 0;
    size_t preRollCount = 0;

    bool recording = false;
    unsigned long recordStartTime = 0;
    unsigned long lastVoiceTime = 0;
    unsigned long vadCooldownUntil = 0;

    int32_t instantEnergy = 0;
    float normalizedLevel = 0.0f;

    void writeWavHeader(uint8_t* dest, uint32_t pcmDataBytes);
    void pushPreRollSample(int16_t sample);
    static int16_t clampSample(int32_t val);
};

extern AudioRecorder recorder;
