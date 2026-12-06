# HoloAI — ESP32-S3 Voice-Controlled AI Assistant

An intelligent embedded system integrating voice recognition, AI reasoning, real-time graphical feedback, and hardware automation on the **ESP32-S3 N16R8** microcontroller.

---

## 1. Project Overview

**HoloAI** captures spoken audio commands using an **INMP441 digital I2S microphone**, buffers 16 kHz 16-bit PCM audio in **8 MB Octal PSRAM**, sends it over Wi-Fi to a **FastAPI AI backend** (`faster-whisper` + **Local Ollama LLM** or optional **Google Gemini**), and responds through a **1.8-inch TFT SPI display (ST7735S 128×160)**, a PWM **RGB LED**, and a **buzzer**.

### Key Features
- **I2S Digital Audio + Pre-Roll VAD:** 16 kHz 16-bit mono PCM capture with a 400 ms PSRAM pre-roll ring buffer (so hands-free Voice Activity Detection never clips the first syllable) plus instant Push-to-Talk via the onboard **BOOT** button (`GPIO 0`).
- **Local-First AI Backend (No API Key Required):** Local `faster-whisper` (`base.en` or multilingual `base`/`small` for Hindi/Hinglish) paired with **Local Ollama** (`LLM_BACKEND=ollama`, automatic model selection, structured JSON output, and startup VRAM warmup), fast-path allowlisted hardware command matching, optional Google Gemini support, and a deterministic offline rule engine.
- **Non-Blocking Dual-Core Firmware:** HTTP uploads run on Core 0 while Core 1 drives 30 FPS double-buffered **LovyanGFX** animations (blinking cyber eyes, 7-bar audio spectrum visualizer, rotating radar spinner, word-wrapped multi-page response cards, and flashing security alert screen).
- **True PWM RGB LED & Audio Feedback:** LEDC PWM channels drive full RGB colors (including orange, yellow, cyan, magenta) with persistent user LED color overrides and distinct buzzer confirmation/error/siren patterns.

---

## 2. Hardware Bill of Materials (Exact Components)

| Component | Quantity | Purpose |
| :--- | :---: | :--- |
| **ESP32-S3 N16R8** | 1 | Main controller (Dual-Core 240 MHz, 16 MB QIO Flash, 8 MB Octal PSRAM, Wi-Fi/BLE) |
| **INMP441 Microphone** | 1 | Digital I2S omnidirectional microphone |
| **1.8-inch TFT SPI Display (128×160)** | 1 | ST7735S color display for avatar, animations, and paginated answers |
| **Buzzer** | 1 | Audible notifications, chimes, and alert siren (Passive 3.3V piezo recommended) |
| **RGB LED** (Common Cathode) | 1 | Visual status and voice-controlled color lighting |
| **Resistors (220Ω – 330Ω)** | 3 | Current limiting for Red, Green, and Blue LED legs |

---

## 3. Hardware Wiring & Pin Mapping

> [!IMPORTANT]
> **ESP32-S3 N16R8 Octal Bus Warning:**
> Internal 16 MB Flash + 8 MB Octal PSRAM use **GPIO 33, 34, 35, 36, and 37** (and strapping pins GPIO 3, 45, 46 should be avoided). Never wire peripherals to GPIO 33–37. All HoloAI peripherals sit safely on **GPIO 0 and GPIO 4–18**.

| Peripheral | Peripheral Pin | ESP32-S3 Pin | Notes |
| :--- | :--- | :--- | :--- |
| **INMP441 Mic** | VDD | **3.3V** | 3.3V only (do NOT connect to 5V) |
| | GND | **GND** | Common ground |
| | SCK | **GPIO 4** | I2S Bit Clock (BCLK) |
| | WS | **GPIO 5** | I2S Word Select (LRCLK) |
| | SD | **GPIO 6** | I2S Serial Data Out (DOUT) |
| | L/R | **GND** | Selects Left channel |
| **1.8" ST7735 TFT** | VCC | **3.3V** (or **5V***) | *Use 5V only if module PCB has an onboard 3.3V LDO regulator |
| | GND | **GND** | Common ground |
| | LED / BLK | **GPIO 7** | PWM Backlight (or tie to 3.3V) |
| | RESET / RST | **GPIO 8** | Hardware Reset |
| | A0 / DC | **GPIO 9** | Data / Command |
| | CS | **GPIO 10** | SPI Chip Select |
| | SDA / MOSI | **GPIO 11** | SPI MOSI |
| | SCK / SCL | **GPIO 12** | SPI Clock |
| **RGB LED** | RED | **GPIO 15** | Via **220Ω–330Ω** resistor (LEDC ch 1) |
| | GREEN | **GPIO 16** | Via **220Ω–330Ω** resistor (LEDC ch 2) |
| | BLUE | **GPIO 17** | Via **220Ω–330Ω** resistor (LEDC ch 3) |
| | CATHODE (-) | **GND** | Longest leg to GND *(or 3.3V if Common Anode)* |
| **Buzzer** | POSITIVE (+) | **GPIO 18** | Tone PWM output (LEDC ch 0) |
| | NEGATIVE (-) | **GND** | Common ground |
| **Push-to-Talk** | Onboard BOOT | **GPIO 0** | Built-in dev-board button |

See [docs/WIRING.md](docs/WIRING.md) for breadboard layout tips, ST7735 tab calibration (`TFT_OFFSET_X/Y`), and Common Anode setup.

---

## 4. ESP32-S3 N16R8 Firmware & Board Configuration

In `firmware/platformio.ini`, the **N16R8** ("N16" = 16 MB QIO Flash, "R8" = 8 MB Octal OPI PSRAM) is configured with:
- `board = esp32-s3-devkitc-1`
- `board_upload.flash_size = 16MB` & `board_upload.maximum_size = 16777216`
- `board_build.flash_mode = qio` & `board_build.partitions = default_16MB.csv`
- `board_build.arduino.memory_type = qio_opi` + `-DBOARD_HAS_PSRAM`

Two PlatformIO environments are provided:
- **`esp32-s3-devkitc-1`** (default): For dual-USB boards plugged into the **UART/COM** port (`ARDUINO_USB_CDC_ON_BOOT=0`).
- **`esp32-s3-n16r8-usb`**: For single-USB boards or dual-USB boards plugged into the native **USB** port (`ARDUINO_USB_CDC_ON_BOOT=1`).

---

## 5. Quickstart Guide

### Step 1: Set Up and Run the Local AI Backend

```bash
cd /home/viksit/Projects/iiotproject/backend
uv venv .venv && source .venv/bin/activate
uv pip install -r requirements.txt
cp .env.example .env
# Install Ollama (https://ollama.com) and pull a fast local chat model (no API key needed):
#   ollama pull qwen2.5-coder:7b   # (or qwen2.5:3b / llama3.2)
# Or leave OLLAMA_MODEL blank in .env to auto-detect an installed Ollama model.
python main.py
```

The backend listens on `0.0.0.0:8765` (matching `BACKEND_BASE_URL` in `firmware/include/config.h`).

Run automated backend verification:
```bash
.venv/bin/python test_backend.py
```

### Step 2: Configure, Build, and Flash the Firmware

1. If using the optional Wi-Fi mode, copy `firmware/include/secrets.example.h` to `firmware/include/secrets.h` (gitignored) and fill in your `WIFI_SSID`, `WIFI_PASSWORD`, and PC IP in `BACKEND_BASE_URL` (`http://<YOUR_PC_IP>:8765`). *(Default `esp32-s3-offline` build needs no Wi-Fi credentials.)*
2. Connect the ESP32-S3 N16R8 via USB-C and flash:
   ```bash
   cd /home/viksit/Projects/iiotproject/firmware
   pio run -t upload && pio device monitor
   ```
   *(If using the native USB port instead of UART/COM, run `pio run -e esp32-s3-n16r8-usb -t upload`.)*

---

## 6. UI States & Voice Commands

| State | TFT Display | RGB LED | Buzzer |
| :--- | :--- | :--- | :--- |
| **Idle** | Blinking cyber eyes (`SYSTEM READY`) | Blue *(or active LED override)* | Ascending 2-tone boot chime |
| **Listening** | 7-bar real-time audio spectrum | Green | 1200 Hz chirp (on button trigger) |
| **Processing** | Spinning yellow cyber radar (30 FPS) | Yellow | Silent |
| **Response** | Word-wrapped card (`PAGE 1/N`) | Cyan *(or requested color)* | 1800 Hz confirmation beep |
| **Alert** | Flashing red hazard triangle | Red / Blue strobe | Dual-tone siren (1400 Hz / 800 Hz) |
| **Error** | Error card | Red | Three 420 Hz error beeps |

### Supported Demonstration Commands
- *"Hello Holo"* → Animated greeting response
- *"Turn the light red"* / *"Turn the light green"* / *"Turn off the light"* → Persistent RGB LED color control
- *"What is IoT?"* / *"Explain artificial intelligence"* → Concise Gemini answer auto-paginated across the 128×160 screen
- *"Check system status"* → Live Wi-Fi IP, RSSI dBm, free PSRAM, free heap, and uptime
- *"Activate alert mode"* → Flashing alert screen + siren
- *"Clear the screen"* / *"Return to idle"* → Cancels alerts/LED overrides and resets to Blue idle
