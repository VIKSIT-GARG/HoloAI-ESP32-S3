# HoloAI Hardware Wiring & Connection Guide

This document provides the complete pin-to-pin wiring reference for connecting the **INMP441 Digital Microphone**, **1.8" TFT SPI Display (ST7735S 128×160)**, **RGB LED (with 3× current-limiting resistors)**, and **Buzzer** to the **ESP32-S3 N16R8** development board.

---

## 1. Master Pinout Summary

| Peripheral | Peripheral Pin | ESP32-S3 Pin | Interface / Notes |
| :--- | :--- | :--- | :--- |
| **INMP441 Microphone** | `VDD` | **3.3V** | Power (**3.3V strictly** — do NOT use 5V) |
| | `GND` | **GND** | Common ground |
| | `SCK` | **GPIO 4** | I2S Bit Clock (`BCLK`) |
| | `WS` | **GPIO 5** | I2S Word Select (`LRCLK`) |
| | `SD` | **GPIO 6** | I2S Serial Data (`DOUT`) |
| | `L/R` | **GND** | Left channel selection (`I2S_CHANNEL_FMT_ONLY_LEFT`) |
| **1.8" TFT SPI (ST7735S)** | `VCC` | **3.3V** *(or 5V\*)* | *Use 5V only if module PCB includes a 3.3V LDO regulator; logic pins remain 3.3V |
| | `GND` | **GND** | Common ground |
| | `LED` / `BLK` | **GPIO 7** | Backlight PWM (LEDC ch 7), or wire directly to 3.3V |
| | `RST` / `RESET` | **GPIO 8** | Hardware Reset |
| | `A0` / `DC` / `RS` | **GPIO 9** | Data / Command select |
| | `CS` | **GPIO 10** | SPI Chip Select |
| | `SDA` / `MOSI` | **GPIO 11** | SPI Master Out (`SPI2_HOST`) |
| | `SCK` / `SCL` | **GPIO 12** | SPI Clock (`16 MHz`) |
| **RGB LED** | `R` (Red Anode) | **GPIO 15** | Via **220Ω – 330Ω** resistor (LEDC ch 1) |
| | `G` (Green Anode) | **GPIO 16** | Via **220Ω – 330Ω** resistor (LEDC ch 2) |
| | `B` (Blue Anode) | **GPIO 17** | Via **220Ω – 330Ω** resistor (LEDC ch 3) |
| | Common Leg (Longest) | **GND** | Common Cathode *(tie to 3.3V if Common Anode)* |
| **Buzzer** | `+` (Positive) | **GPIO 18** | PWM Tone output (LEDC ch 0) |
| | `-` (Negative) | **GND** | Common ground |
| **Trigger Button** | Onboard `BOOT` | **GPIO 0** | Built into ESP32-S3 board (active LOW) |

> [!IMPORTANT]
> **Octal PSRAM / Flash Safety Notice (N16R8):**
> On ESP32-S3 **N16R8** modules, **GPIO 33, 34, 35, 36, and 37** are wired internally to the 8 MB Octal PSRAM and Flash bus. **Never attach external wires to GPIO 33–37.** Also avoid strapping pins GPIO 3, 45, and 46.

---

## 2. Step-by-Step Component Wiring

### A. INMP441 Omnidirectional I2S Microphone
1. `VDD` → **3.3V**
2. `GND` → **GND**
3. `L/R` → **GND** *(leaving `L/R` floating causes erratic noise; tying to `GND` locks it to Left channel)*
4. `SCK` → **GPIO 4**
5. `WS` → **GPIO 5**
6. `SD` → **GPIO 6**

*Tip: Keep jumper wires for `SCK`, `WS`, and `SD` short (< 15 cm) and keep the mic physically spaced slightly away from the buzzer so confirmation chimes don't echo back during VAD.*

### B. 1.8-inch TFT SPI Display (128×160 ST7735S)
1. `VCC` → **3.3V** (or **5V** if your PCB has an AMS1117/XC6206 3.3V regulator on the back; when in doubt, start with **3.3V**).
2. `GND` → **GND**
3. `CS` → **GPIO 10**
4. `RESET` → **GPIO 8**
5. `A0` / `DC` → **GPIO 9**
6. `SDA` / `MOSI` → **GPIO 11**
7. `SCK` / `SCL` → **GPIO 12**
8. `LED` / `BLK` → **GPIO 7** (or **3.3V** if you want full always-on backlight and set `#define TFT_BL -1`).

#### Display Variant Calibration (`firmware/include/config.h`)
Different 1.8" ST7735 modules ("Black Tab", "Red Tab", "Green Tab") vary slightly:
- If colors look swapped (Red looks Blue): set `#define TFT_RGB_ORDER true`.
- If colors look inverted (white background instead of dark navy): set `#define TFT_INVERT true`.
- If 1–2 rows/columns of random static pixels appear along two edges: set `#define TFT_OFFSET_X 2` and `#define TFT_OFFSET_Y 1`.

### C. RGB LED + 3 Current-Limiting Resistors
Identify the longest leg of the 4-pin RGB LED (`Common`):
- **Common Cathode** (standard): Longest leg → **GND** (`#define LED_COMMON_ANODE false` in `config.h`).
- **Common Anode**: Longest leg → **3.3V** (`#define LED_COMMON_ANODE true` in `config.h`).

Connect each of the three color legs through its own **220Ω–330Ω resistor**:
- Red leg → `220Ω/330Ω resistor` → **GPIO 15**
- Green leg → `220Ω/330Ω resistor` → **GPIO 16**
- Blue leg → `220Ω/330Ω resistor` → **GPIO 17**

*(Never omit the resistors — driving an LED directly from GPIO pins risks damaging the ESP32-S3 GPIO drivers.)*

### D. Piezo Buzzer
- Use a **3.3V Passive Piezo Buzzer** (supports variable chime pitches 420 Hz – 1800 Hz and dual-tone siren).
- Positive (`+` / longer leg) → **GPIO 18**
- Negative (`-` / shorter leg) → **GND**
- *(An active 3.3V buzzer will also sound on GPIO 18, though at its fixed internal pitch.)*

---

## 3. USB-C Flashing & Power Notes
- Many **ESP32-S3 N16R8** boards have two USB-C ports: **`UART`/`COM`** (via CH343/CP2102) and **`USB`** (native ESP32-S3 USB-OTG).
  - Plugged into **`UART`/`COM`** → flash default env `esp32-s3-devkitc-1`.
  - Plugged into **`USB`** (or single-USB board) → flash env `esp32-s3-n16r8-usb`.
- Use a quality USB-C data cable connected to a port capable of supplying at least **500 mA** (Wi-Fi TX + TFT backlight peaks around 350–450 mA).
- Connect all peripheral `GND` lines to a shared breadboard ground rail tied to the ESP32-S3 `GND` pin.
