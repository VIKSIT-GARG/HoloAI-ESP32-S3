# HoloAI System Architecture & Communication Flow

This document details the end-to-end architecture, audio DSP pipeline, and state transitions of **HoloAI**.

```mermaid
flowchart TD
    User([User Voice Command]) -->|Spoken Speech| Mic[INMP441 I2S Microphone]
    Mic -->|24-bit I2S / 16kHz| ESP[ESP32-S3 N16R8 Firmware]

    subgraph ESP32 ["ESP32-S3 N16R8 (Dual-Core)"]
        VAD{400ms Pre-Roll VAD / BOOT?} -->|Triggered| AudioBuf[160 KB PSRAM WAV Buffer]
        AudioBuf -->|Core 0 Async HTTP| HTTPClient[HTTPClient Worker Task]
        HTTPClient -->|Semaphore Result| Dispatcher[Core 1 FSM Dispatcher]
        Dispatcher -->|30 FPS Sprite| TFT[1.8'' ST7735S TFT]
        Dispatcher -->|LEDC Ch 1-3 PWM| RGB[RGB LED]
        Dispatcher -->|LEDC Ch 0 Tone| BUZZ[Piezo Buzzer]
    end

    ESP -->|Wi-Fi HTTP POST audio/wav| Backend[FastAPI AI Backend :8765]

    subgraph BackendFlow ["Python FastAPI Backend"]
        AudioIn[WAV Validator & RMS Gate] --> STT[faster-whisper / gemini-3.5-transcribe]
        STT -->|Transcribed Text| FastPath{Allowlisted Command?}
        FastPath -->|Exact Hardware Match| JSONOut[Structured JSON Generator]
        FastPath -->|Natural Language / QA| Gemini[Google GenAI Interactions API]
        Gemini -->|gemini-3.5-flash-lite / 3.8-flash| JSONOut
        Gemini -->|503 / Offline Fallback| Fallback[Ollama / Rule Engine]
        Fallback --> JSONOut
    end

    JSONOut -->|HTTP 200 JSON| HTTPClient
```

---

## 1. End-to-End Request Pipeline

```mermaid
sequenceDiagram
    autonumber
    actor User
    participant ESP as ESP32-S3 Core 1 (UI/Audio)
    participant Net as ESP32-S3 Core 0 (HTTP Task)
    participant API as FastAPI Backend (:8765)
    participant STT as faster-whisper / Gemini Transcribe
    participant LLM as Gemini Interactions API

    User->>ESP: Speaks command or presses BOOT
    ESP->>ESP: Green LED + 7-bar spectrum + 16kHz PCM into PSRAM
    ESP->>Net: Start async POST /process_audio (WAV)
    loop 30 FPS while awaiting response
        ESP->>ESP: Animate yellow rotating cyber radar
    end
    Net->>API: POST /process_audio (audio/wav)
    API->>API: Validate WAV & AC RMS gate + normalize quiet audio
    API->>STT: Transcribe speech
    STT-->>API: Transcribed text
    alt Allowlisted hardware command
        API-->>Net: Fast deterministic DeviceResponse (<2ms)
    else Natural language / Q&A
        API->>LLM: client.interactions.create(response_format=JSON)
        LLM-->>API: Structured DeviceResponse JSON
        API-->>Net: Sanitized HTTP 200 JSON
    end
    Net-->>ESP: Signal completion semaphore
    ESP->>ESP: Update RGB LED, play buzzer pattern, paginate TFT card
```

---

## 2. Firmware State Machine (`firmware/src/main.cpp`)

| State | TFT Display | RGB LED | Buzzer | Trigger / Exit |
| :--- | :--- | :--- | :--- | :--- |
| **`BOOT`** | Splash card & progress bar | Blue | Silent | Initializes PSRAM I2S, Wi-Fi, and probes `/health`. |
| **`IDLE`** | Blinking cyber eyes | Blue *(or active LED override)* | Boot chime on entry | Polls 400 ms pre-roll VAD & `BOOT` button (`GPIO 0`). |
| **`LISTENING`** | 7-bar live audio spectrum | Green | 1200 Hz chirp (button only) | Stops after 1s trailing silence, `BOOT` press, or 5s max. |
| **`PROCESSING`** | Spinning yellow cyber radar | Yellow | Silent | Core 0 uploads WAV; Core 1 keeps UI at 30 FPS. |
| **`RESPONSE`** | Word-wrapped card (`PAGE 1/N`) | Cyan *(or command color)* | Confirmation / error beep | Auto-cycles pages (`4s/page`, min `6s` total). |
| **`ALERT`** | Flashing hazard triangle | Red / Blue strobe | Dual-tone siren | Persists for 10s or until `BOOT` button press. |

---

## 3. JSON Data Exchange Schema

```json
{
  "status": "success",
  "transcription": "what is iot",
  "type": "ai_response",
  "action": "none",
  "color": "cyan",
  "display_title": "IOT EXPLAINED",
  "display_text": "IoT connects physical sensors and devices over the internet to collect data and automate actions.",
  "beep": true,
  "beep_pattern": "confirm"
}
```

### Allowlisted Hardware Actions
- **`set_led`**: Sets persistent RGB LED color (`red`, `green`, `blue`, `yellow`, `cyan`, `magenta`, `white`, `orange`, `off`).
- **`alert_mode`**: Triggers flashing red/blue alert UI and alternating siren.
- **`system_status`**: Firmware appends live Wi-Fi IP, RSSI dBm, free PSRAM KB, free heap KB, and uptime.
- **`clear_screen`**: Cancels alerts/LED overrides and resets immediately to Blue idle state.
- **`none`**: General AI Q&A response (`type: "ai_response"`).
