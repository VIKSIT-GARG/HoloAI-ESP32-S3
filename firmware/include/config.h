#pragma once
#include <Arduino.h>

// ==========================================
// HoloAI - System Configuration
// ==========================================

// Optional local override header (copy secrets.example.h -> secrets.h; gitignored)
#if defined(__has_include)
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#endif

// Wi-Fi Credentials (override via firmware/include/secrets.h)
#ifndef WIFI_SSID
#define WIFI_SSID           "YOUR_WIFI_SSID"
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD       "YOUR_WIFI_PASSWORD"
#endif

// AI Backend Server URL (match host PC IP and backend PORT)
#ifndef BACKEND_BASE_URL
#define BACKEND_BASE_URL    "http://<YOUR_PC_IP>:8765"
#endif
#define BACKEND_AUDIO_URL   BACKEND_BASE_URL "/process_audio"
#define BACKEND_HEALTH_URL  BACKEND_BASE_URL "/health"

// ==========================================
// Pin Assignments (ESP32-S3 N16R8)
// NOTE: GPIO 33-37 are reserved for internal Octal Flash/PSRAM!
// ==========================================

// 1.8-inch TFT SPI Display (ST7735S 128x160)
#define TFT_MOSI            11
#define TFT_SCLK            12
#define TFT_CS              10
#define TFT_DC               9
#define TFT_RST              8
#define TFT_BL               7   // Backlight LED pin (set -1 if wired directly to 3.3V)
#define TFT_WIDTH          128
#define TFT_HEIGHT         160
#define TFT_SPI_FREQ       16000000 // 16 MHz (reliable over breadboard jumper wires)
#define TFT_OFFSET_X         0   // Set to 2 if green-tab display has shifted pixels
#define TFT_OFFSET_Y         0   // Set to 1 if green-tab display has shifted pixels
#define TFT_INVERT          false // Set true if colors look inverted
#define TFT_RGB_ORDER       false // Set true if Red and Blue appear swapped

// INMP441 Digital I2S Microphone
#define I2S_SCK_PIN          4   // Serial Clock (BCLK)
#define I2S_WS_PIN           5   // Word Select / L-R Clock (LRCLK)
#define I2S_SD_PIN           6   // Serial Data Out (DOUT)
#define I2S_PORT             I2S_NUM_0

// RGB LED (through 3x 220-330 ohm current-limiting resistors)
#define PIN_LED_RED         15
#define PIN_LED_GREEN       16
#define PIN_LED_BLUE        17
#define LED_LEDC_CH_R        1
#define LED_LEDC_CH_G        2
#define LED_LEDC_CH_B        3
#define LED_COMMON_ANODE    false // Set true if Common Anode, false if Common Cathode

// Piezo Buzzer (GPIO 18)
#define PIN_BUZZER          18
#define BUZZER_LEDC_CH       4

// Trigger / Button
#define PIN_BUTTON           0   // Built-in BOOT button (Active LOW, internal pull-up)

// ==========================================
// Audio & Voice Trigger Parameters
// ==========================================
#define AUDIO_SAMPLE_RATE      16000
#define AUDIO_BITS_PER_SAMPLE  16
#define RECORD_MAX_SECONDS     5
#define AUDIO_PREROLL_MS       400  // Captures 400ms before VAD trigger so first syllable is preserved
#define AUDIO_BUFFER_SIZE      (AUDIO_SAMPLE_RATE * (AUDIO_BITS_PER_SAMPLE / 8) * RECORD_MAX_SECONDS)

// Hands-free Voice Activity Detection (VAD)
#define ENABLE_VOICE_VAD       true
#define VAD_ENERGY_THRESHOLD   1400  // AC RMS threshold (increase if noisy room, decrease if quiet)
#define VAD_SILENCE_TIMEOUT_MS 1000  // Stop recording after 1s of trailing silence
#define VAD_COOLDOWN_MS        800   // Ignore mic right after state transition / buzzer beep

// UI Settings
#define RESPONSE_PAGE_MS       4000  // Duration per page for multi-page answers
#define RESPONSE_HOLD_MS       6000  // Minimum hold duration for single-page responses
#define ALERT_HOLD_MS          10000 // Max duration for emergency alert mode
