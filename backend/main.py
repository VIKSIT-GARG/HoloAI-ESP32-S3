"""
HoloAI - AI Backend Service
FastAPI application integrating faster-whisper STT and Google Gemini Interactions API for ESP32-S3.
"""

import base64
import io
import json
import logging
import os
import re
import urllib.request
import wave
from typing import Literal, Optional

import numpy as np
from dotenv import load_dotenv
from fastapi import FastAPI, HTTPException, Request
from fastapi.middleware.cors import CORSMiddleware
from pydantic import BaseModel, Field

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(name)s: %(message)s",
)
logger = logging.getLogger("holoai-backend")

load_dotenv()

# Environment configurations
GEMINI_API_KEY = os.getenv("GEMINI_API_KEY", "").strip()
MODEL_NAME = os.getenv("MODEL_NAME", "gemini-3.5-flash-lite").strip() or "gemini-3.5-flash-lite"
FALLBACK_MODELS = [
    m.strip()
    for m in os.getenv("FALLBACK_MODELS", "gemini-3.5-flash-lite,gemini-3.8-flash").split(",")
    if m.strip()
]
STT_BACKEND = os.getenv("STT_BACKEND", "faster-whisper").strip().lower()
WHISPER_MODEL_SIZE = os.getenv("WHISPER_MODEL_SIZE", "base.en").strip()
WHISPER_DEVICE = os.getenv("WHISPER_DEVICE", "cpu").strip()
WHISPER_COMPUTE_TYPE = os.getenv("WHISPER_COMPUTE_TYPE", "int8").strip()
WHISPER_LANGUAGE = os.getenv("WHISPER_LANGUAGE", "en").strip()  # "" or "auto" for multilingual/Hindi
OLLAMA_URL = os.getenv("OLLAMA_URL", "http://127.0.0.1:11434").strip()
OLLAMA_MODEL = os.getenv("OLLAMA_MODEL", "").strip()
MIN_AUDIO_RMS = float(os.getenv("MIN_AUDIO_RMS", "120.0"))

ALLOWED_COLORS = {
    "red",
    "green",
    "blue",
    "yellow",
    "cyan",
    "magenta",
    "white",
    "orange",
    "off",
}
COLOR_ALIASES = {
    "purple": "magenta",
    "violet": "magenta",
    "pink": "magenta",
    "amber": "orange",
    "aqua": "cyan",
    "teal": "cyan",
}
ALLOWED_ACTIONS = {"set_led", "alert_mode", "system_status", "clear_screen", "none"}
ALLOWED_BEEP_PATTERNS = {"confirm", "alert", "error", "startup", "none"}

# Initialize Whisper model
whisper_model = None
if STT_BACKEND == "faster-whisper":
    try:
        from faster_whisper import WhisperModel

        logger.info(
            "Loading faster-whisper model '%s' on %s (%s)...",
            WHISPER_MODEL_SIZE,
            WHISPER_DEVICE,
            WHISPER_COMPUTE_TYPE,
        )
        whisper_model = WhisperModel(
            WHISPER_MODEL_SIZE,
            device=WHISPER_DEVICE,
            compute_type=WHISPER_COMPUTE_TYPE,
        )
        logger.info("faster-whisper model loaded successfully.")
    except Exception as e:
        logger.warning("Could not load faster-whisper (%s). Will fall back to Gemini STT.", e)

# Initialize Google GenAI Clients (v1/default for LLM Interactions, v1beta for gemini-3.5-transcribe)
gemini_client = None
gemini_transcribe_client = None
if GEMINI_API_KEY and GEMINI_API_KEY != "your_gemini_api_key_here":
    try:
        from google import genai
        from google.genai import types

        fast_http = types.HttpOptions(
            timeout=11000,
            retry_options=types.HttpRetryOptions(attempts=1),
        )
        transcribe_http = types.HttpOptions(
            api_version="v1beta",
            timeout=11000,
            retry_options=types.HttpRetryOptions(attempts=1),
        )
        gemini_client = genai.Client(api_key=GEMINI_API_KEY, http_options=fast_http)
        gemini_transcribe_client = genai.Client(api_key=GEMINI_API_KEY, http_options=transcribe_http)
        logger.info("Google GenAI Interactions clients initialized successfully.")
    except Exception as e:
        logger.warning("Failed to initialize Google GenAI client: %s", e)
else:
    logger.warning("GEMINI_API_KEY not configured. Running with deterministic + local fallback.")

app = FastAPI(
    title="HoloAI Assistant Backend",
    version="1.1.0",
    description="Speech recognition, intent analysis, and hardware command server for ESP32-S3 HoloAI",
)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)


class DeviceResponse(BaseModel):
    status: Literal["success", "error"] = "success"
    transcription: str
    type: Literal["device_command", "ai_response"]
    action: Literal["set_led", "alert_mode", "system_status", "clear_screen", "none"] = "none"
    color: Optional[str] = None
    display_title: str
    display_text: str
    beep: bool = True
    beep_pattern: Literal["confirm", "alert", "error", "startup", "none"] = "confirm"


class GeminiIntentPayload(BaseModel):
    type: Literal["device_command", "ai_response"] = Field(
        description="Use device_command for LED/alert/status/clear actions; ai_response for questions and greetings."
    )
    action: Literal["set_led", "alert_mode", "system_status", "clear_screen", "none"] = Field(
        description="Allowlisted device action."
    )
    color: Optional[
        Literal["red", "green", "blue", "yellow", "cyan", "magenta", "white", "orange", "off"]
    ] = Field(default="cyan", description="RGB LED color to show.")
    display_title: str = Field(description="Short uppercase header, max 14 chars.")
    display_text: str = Field(
        description="Concise response for a 128x160 TFT display, max 200 characters."
    )
    beep: bool = Field(default=True, description="Whether to play confirmation beep.")
    beep_pattern: Literal["confirm", "alert", "error", "none"] = Field(
        default="confirm", description="Buzzer pattern."
    )


class TextRequest(BaseModel):
    text: str


def smart_truncate(text: str, max_len: int = 220) -> str:
    """Truncates text cleanly on sentence or word boundaries for the 128x160 TFT."""
    cleaned = " ".join((text or "").split())
    if len(cleaned) <= max_len:
        return cleaned
    window = cleaned[: max_len - 3]
    for sep in (". ", "! ", "? "):
        idx = window.rfind(sep)
        if idx >= max_len // 2:
            return window[: idx + 1]
    space_idx = window.rfind(" ")
    if space_idx > 0:
        return window[:space_idx] + "..."
    return window + "..."


def normalize_color(color: Optional[str], default: str = "cyan") -> str:
    if not color:
        return default
    c = color.strip().lower()
    c = COLOR_ALIASES.get(c, c)
    return c if c in ALLOWED_COLORS else default


def match_allowlisted_command(text: str) -> Optional[DeviceResponse]:
    """
    Fast, deterministic allowlisted parser for explicit hardware commands.
    Guarantees <2ms latency and 100% reliability for exhibition demos.
    """
    norm = re.sub(r"[^\w\s]", " ", text.lower())
    norm = " ".join(norm.split())
    if not norm:
        return None

    # Never intercept informational questions as hardware commands
    question_prefixes = ("what ", "why ", "how ", "who ", "when ", "where ", "explain ", "define ", "describe ", "tell me ")
    if norm.startswith(question_prefixes):
        return None

    # 1. Explicit turn off LED
    if re.search(r"\b(turn\s+off|switch\s+off|disable|shut\s+off)\b.*\b(light|led|lamp)\b", norm) or re.search(
        r"\b(light|led)\s+off\b", norm
    ):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="set_led",
            color="off",
            display_title="LED CONTROL",
            display_text="RGB light turned OFF.",
            beep=True,
            beep_pattern="confirm",
        )

    # 2. Explicit LED color commands
    all_color_names = sorted(list(ALLOWED_COLORS | set(COLOR_ALIASES.keys())), key=len, reverse=True)
    color_alt = "|".join(all_color_names)
    color_match = re.search(
        rf"\b(?:turn|set|make|switch|change|light|led|color)\b.*\b({color_alt})\b",
        norm,
    )
    if color_match and any(k in norm for k in ("light", "led", "color", "glow", "lamp")):
        chosen = normalize_color(color_match.group(1))
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="set_led",
            color=chosen,
            display_title="LED CONTROL",
            display_text=f"Light activated: {chosen.upper()}.",
            beep=True,
            beep_pattern="confirm",
        )

    # 3. Alert / security demo mode
    if any(k in norm for k in ("alert mode", "activate alert", "emergency mode", "security mode", "trigger alert")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="alert_mode",
            color="red",
            display_title="SECURITY ALERT",
            display_text="Emergency alert active!",
            beep=True,
            beep_pattern="alert",
        )

    # 4. System status check
    if any(k in norm for k in ("system status", "device status", "wifi status", "check status", "show status")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="system_status",
            color="cyan",
            display_title="SYSTEM STATUS",
            display_text="ESP32-S3 N16R8 Online. Backend Active.",
            beep=True,
            beep_pattern="confirm",
        )

    # 5. Clear screen / return to idle
    if any(k in norm for k in ("clear screen", "clear the screen", "return to idle", "go home", "reset screen", "stop alert", "cancel alert")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="clear_screen",
            color="blue",
            display_title="HOLO/OS",
            display_text="Returned to idle screen.",
            beep=True,
            beep_pattern="confirm",
        )

    return None


def rule_based_fallback(text: str) -> DeviceResponse:
    """Offline rule-based fallback when both cloud Gemini and optional local LLM are unavailable."""
    cmd = match_allowlisted_command(text)
    if cmd:
        return cmd

    norm = text.lower().strip()
    if any(k in norm for k in ("alert", "emergency", "danger", "intruder", "warning")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="alert_mode",
            color="red",
            display_title="SECURITY ALERT",
            display_text="Emergency alert active!",
            beep=True,
            beep_pattern="alert",
        )
    if any(k in norm for k in ("status", "wifi", "network")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="system_status",
            color="cyan",
            display_title="SYSTEM STATUS",
            display_text="ESP32-S3 N16R8 Online. Backend Active.",
            beep=True,
            beep_pattern="confirm",
        )
    if any(k in norm for k in ("clear", "reset", "idle", "home")):
        return DeviceResponse(
            transcription=text,
            type="device_command",
            action="clear_screen",
            color="blue",
            display_title="HOLO/OS",
            display_text="Returned to idle screen.",
            beep=True,
            beep_pattern="confirm",
        )
    if any(k in norm for k in ("hello holo", "hi holo", "hey holo", "hello", "good morning", "good evening")):
        return DeviceResponse(
            transcription=text,
            type="ai_response",
            action="none",
            color="blue",
            display_title="HELLO HOLO",
            display_text="Hello! I am HoloAI on ESP32-S3. Ask me a question or give a command.",
            beep=True,
            beep_pattern="confirm",
        )

    return DeviceResponse(
        transcription=text,
        type="ai_response",
        action="none",
        color="cyan",
        display_title="HOLO RESPONSE",
        display_text=smart_truncate(
            f"Heard: '{text}'. Cloud AI unavailable right now; offline command mode active."
        ),
        beep=True,
        beep_pattern="confirm",
    )


def sanitize_llm_payload(text: str, data: dict) -> DeviceResponse:
    """Validates and normalizes LLM output against strict device allowlists."""
    action = str(data.get("action", "none")).strip().lower()
    if action not in ALLOWED_ACTIONS:
        action = "none"

    resp_type = str(data.get("type", "ai_response")).strip().lower()
    if resp_type not in ("device_command", "ai_response"):
        resp_type = "device_command" if action != "none" else "ai_response"

    default_color = "red" if action == "alert_mode" else ("blue" if action == "clear_screen" else "cyan")
    color = normalize_color(data.get("color"), default=default_color)

    beep_pattern = str(data.get("beep_pattern", "confirm")).strip().lower()
    if beep_pattern not in ALLOWED_BEEP_PATTERNS:
        beep_pattern = "alert" if action == "alert_mode" else "confirm"
    if action != "alert_mode" and beep_pattern == "none":
        beep_pattern = "confirm"

    title = str(data.get("display_title") or "HOLO/AI").strip().upper()[:14] or "HOLO/AI"
    display_text = smart_truncate(str(data.get("display_text") or ""), max_len=220)
    if not display_text:
        display_text = "Command processed."

    return DeviceResponse(
        status="success",
        transcription=text,
        type=resp_type,  # type: ignore[arg-type]
        action=action,  # type: ignore[arg-type]
        color=color,
        display_title=title,
        display_text=display_text,
        beep=bool(data.get("beep", True)),
        beep_pattern=beep_pattern,  # type: ignore[arg-type]
    )


def process_with_ollama(text: str, system_prompt: str) -> Optional[DeviceResponse]:
    """Optional local Ollama fallback when configured via OLLAMA_MODEL."""
    if not OLLAMA_MODEL:
        return None
    try:
        payload = json.dumps(
            {
                "model": OLLAMA_MODEL,
                "messages": [
                    {"role": "system", "content": system_prompt},
                    {"role": "user", "content": f"User command: {text}"},
                ],
                "format": "json",
                "stream": False,
            }
        ).encode("utf-8")
        req = urllib.request.Request(
            f"{OLLAMA_URL}/api/chat",
            data=payload,
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        with urllib.request.urlopen(req, timeout=12.0) as resp:
            body = json.loads(resp.read().decode("utf-8"))
        raw = body.get("message", {}).get("content", "")
        if raw:
            logger.info("Local Ollama (%s) succeeded.", OLLAMA_MODEL)
            return sanitize_llm_payload(text, json.loads(raw))
    except Exception as e:
        logger.warning("Local Ollama fallback failed (%s).", e)
    return None


def process_command_text(text: str) -> DeviceResponse:
    """Routes explicit hardware commands fast-path, then Gemini Interactions API with structured output."""
    direct_cmd = match_allowlisted_command(text)
    if direct_cmd:
        logger.info("Matched deterministic command: action=%s color=%s", direct_cmd.action, direct_cmd.color)
        return direct_cmd

    system_prompt = (
        "You are HoloAI, an intelligent voice assistant running on an ESP32-S3 with a 128x160 TFT display, "
        "RGB LED, and buzzer. Classify the user's utterance into an allowlisted hardware command or a concise "
        "knowledge response. Rules:\n"
        "1. Allowed actions: set_led, alert_mode, system_status, clear_screen, none.\n"
        "2. Allowed colors: red, green, blue, yellow, cyan, magenta, white, orange, off.\n"
        "3. For greetings ('Hello Holo') or general questions ('What is AI?'), set type='ai_response', "
        "action='none', color='cyan' (or 'blue' for greeting), beep=true, beep_pattern='confirm'.\n"
        "4. Keep display_title <= 14 uppercase characters and display_text clear, accurate, and <= 180 characters."
    )

    if gemini_client:
        from google.genai import types

        candidate_models = []
        for m in [MODEL_NAME, *FALLBACK_MODELS]:
            if m and m not in candidate_models:
                candidate_models.append(m)

        schema = GeminiIntentPayload.model_json_schema()
        gen_config = types.GenerateContentConfig(
            system_instruction=system_prompt,
            response_mime_type="application/json",
            response_schema=GeminiIntentPayload,
        )
        for model_id in candidate_models:
            # 1. Try generate_content (fast unary endpoint, >=10s deadline)
            try:
                response = gemini_client.models.generate_content(
                    model=model_id,
                    contents=f"User command: {text}",
                    config=gen_config,
                )
                raw_output = (response.text or "").strip()
                if not raw_output:
                    raise ValueError("Empty model response")
                if raw_output.startswith("```"):
                    raw_output = re.sub(r"^```[a-zA-Z]*\n", "", raw_output)
                    raw_output = re.sub(r"\n```$", "", raw_output)
                parsed = json.loads(raw_output)
                logger.info("Gemini generate_content (%s) succeeded.", model_id)
                return sanitize_llm_payload(text, parsed)
            except Exception as e:
                logger.warning("generate_content '%s' failed (%s). Trying interactions...", model_id, e)

            # 2. Try Interactions API as secondary path for the same model
            try:
                interaction = gemini_client.interactions.create(
                    model=model_id,
                    system_instruction=system_prompt,
                    input=f"User command: {text}",
                    response_format={
                        "type": "text",
                        "mime_type": "application/json",
                        "schema": schema,
                    },
                    store=False,
                )
                raw_output = (interaction.output_text or "").strip()
                if not raw_output:
                    raise ValueError("Empty model response")
                if raw_output.startswith("```"):
                    raw_output = re.sub(r"^```[a-zA-Z]*\n", "", raw_output)
                    raw_output = re.sub(r"\n```$", "", raw_output)
                parsed = json.loads(raw_output)
                logger.info("Gemini Interactions (%s) succeeded.", model_id)
                return sanitize_llm_payload(text, parsed)
            except Exception as e:
                logger.warning("Model '%s' failed (%s). Trying next fallback...", model_id, e)

    ollama_resp = process_with_ollama(text, system_prompt)
    if ollama_resp:
        return ollama_resp

    return rule_based_fallback(text)


def preprocess_wav_audio(audio_bytes: bytes) -> tuple[bytes, float, float]:
    """
    Validates WAV bytes, checks duration and AC RMS energy, and normalizes quiet speech.
    Returns (processed_wav_bytes, duration_sec, rms_energy).
    """
    try:
        with wave.open(io.BytesIO(audio_bytes), "rb") as wf:
            channels = wf.getnchannels()
            sampwidth = wf.getsampwidth()
            framerate = wf.getframerate()
            frames = wf.readframes(wf.getnframes())
    except wave.Error as exc:
        raise ValueError(f"Invalid WAV stream: {exc}") from exc

    if sampwidth != 2 or framerate <= 0 or not frames:
        raise ValueError("Unsupported or empty PCM audio")

    samples = np.frombuffer(frames, dtype=np.int16).astype(np.float32)
    if channels > 1:
        samples = samples.reshape(-1, channels).mean(axis=1)

    duration_sec = len(samples) / float(framerate)
    if duration_sec < 0.15:
        return audio_bytes, duration_sec, 0.0

    # Strip any residual DC offset and measure AC RMS
    samples -= float(np.mean(samples))
    rms = float(np.sqrt(np.mean(np.square(samples))))
    if rms < MIN_AUDIO_RMS:
        return audio_bytes, duration_sec, rms

    # Gentle normalization for quiet speech so Whisper/Gemini hear clearly without clipping
    peak = float(np.max(np.abs(samples)))
    if 0.0 < peak < 18000.0:
        gain = min(8.0, 20000.0 / peak)
        samples = np.clip(samples * gain, -32767.0, 32767.0)

    out_pcm = samples.astype(np.int16).tobytes()
    out_buf = io.BytesIO()
    with wave.open(out_buf, "wb") as wf_out:
        wf_out.setnchannels(1)
        wf_out.setsampwidth(2)
        wf_out.setframerate(framerate)
        wf_out.writeframes(out_pcm)
    return out_buf.getvalue(), duration_sec, rms


def transcribe_audio_bytes(audio_bytes: bytes) -> str:
    """Transcribes validated WAV audio using faster-whisper or Gemini 3.5 Transcribe (v1beta)."""
    if STT_BACKEND == "faster-whisper" and whisper_model:
        try:
            lang = None if WHISPER_LANGUAGE in ("", "auto") else WHISPER_LANGUAGE
            segments, info = whisper_model.transcribe(
                io.BytesIO(audio_bytes),
                beam_size=3,
                language=lang,
                vad_filter=True,
                condition_on_previous_text=False,
            )
            transcribed_text = " ".join(segment.text for segment in segments).strip()
            logger.info(
                "Whisper transcribed (%s, prob=%.2f): '%s'",
                info.language,
                info.language_probability,
                transcribed_text,
            )
            if transcribed_text:
                return transcribed_text
        except Exception as e:
            logger.error("Whisper transcription error: %s", e)

    if gemini_transcribe_client:
        b64_audio = base64.b64encode(audio_bytes).decode("ascii")
        try:
            interaction = gemini_transcribe_client.interactions.create(
                model="gemini-3.5-transcribe",
                input=[{"type": "audio", "data": b64_audio, "mime_type": "audio/wav"}],
                store=False,
            )
            text = (interaction.output_text or "").strip()
            logger.info("Gemini 3.5 Transcribe output: '%s'", text)
            if text:
                return text
        except Exception as e:
            logger.warning("gemini-3.5-transcribe failed (%s), falling back to gemini-3.5-flash-lite.", e)
            try:
                interaction = gemini_client.interactions.create(
                    model="gemini-3.5-flash-lite",
                    input=[
                        {
                            "type": "text",
                            "text": "Transcribe the spoken words exactly. If only noise or silence, return an empty string.",
                        },
                        {"type": "audio", "data": b64_audio, "mime_type": "audio/wav"},
                    ],
                    store=False,
                )
                text = (interaction.output_text or "").strip()
                logger.info("Gemini Flash-Lite audio transcription: '%s'", text)
                return text
            except Exception as e2:
                logger.error("Gemini fallback transcription error: %s", e2)

    return ""


@app.get("/")
def read_root():
    return {
        "device": "HoloAI ESP32-S3 Assistant",
        "stt_engine": "faster-whisper" if (STT_BACKEND == "faster-whisper" and whisper_model) else "gemini-3.5-transcribe",
        "llm_engine": MODEL_NAME if gemini_client else ("ollama" if OLLAMA_MODEL else "offline_rule_based"),
        "status": "ready",
    }


@app.get("/health")
def health_check():
    return {"status": "ok"}


@app.post("/chat", response_model=DeviceResponse)
def text_chat(req: TextRequest):
    """Direct text input endpoint for testing without microphone."""
    text = req.text.strip()
    if not text:
        raise HTTPException(status_code=400, detail="Text cannot be empty")
    return process_command_text(text)


@app.post("/process_audio", response_model=DeviceResponse)
async def process_audio(request: Request):
    """
    Receives WAV audio recorded by the ESP32-S3 INMP441 microphone.
    Supports either direct audio/wav body or multipart/form-data.
    """
    content_type = request.headers.get("content-type", "")
    if "multipart/form-data" in content_type:
        form = await request.form()
        file_field = form.get("file") or form.get("audio")
        if not file_field:
            raise HTTPException(status_code=400, detail="Missing file or audio field in form-data")
        audio_bytes = await file_field.read()
    else:
        audio_bytes = await request.body()

    if len(audio_bytes) < 100:
        logger.warning("Audio payload too small: %d bytes", len(audio_bytes))
        return DeviceResponse(
            status="error",
            transcription="[No audio detected]",
            type="ai_response",
            action="none",
            color="red",
            display_title="AUDIO ERROR",
            display_text="No voice input detected. Please speak closer to mic.",
            beep=True,
            beep_pattern="error",
        )

    try:
        processed_wav, duration_sec, rms = preprocess_wav_audio(audio_bytes)
    except ValueError as exc:
        logger.warning("Invalid audio payload (%d bytes): %s", len(audio_bytes), exc)
        return DeviceResponse(
            status="error",
            transcription="[Invalid audio]",
            type="ai_response",
            action="none",
            color="red",
            display_title="AUDIO ERROR",
            display_text="Invalid audio format received from microphone.",
            beep=True,
            beep_pattern="error",
        )

    logger.info("Received WAV: %d bytes, %.2fs, RMS=%.1f", len(audio_bytes), duration_sec, rms)

    if rms < MIN_AUDIO_RMS:
        return DeviceResponse(
            status="error",
            transcription="[Silence / Too Quiet]",
            type="ai_response",
            action="none",
            color="yellow",
            display_title="NOT HEARD",
            display_text="Audio too quiet. Speak closer to the INMP441 mic.",
            beep=True,
            beep_pattern="error",
        )

    transcription = transcribe_audio_bytes(processed_wav)
    if not transcription:
        logger.info("Empty transcription.")
        return DeviceResponse(
            status="error",
            transcription="[Silence / Unclear]",
            type="ai_response",
            action="none",
            color="yellow",
            display_title="NOT HEARD",
            display_text="Could not understand speech. Please try again.",
            beep=True,
            beep_pattern="error",
        )

    logger.info("Processing command: '%s'", transcription)
    return process_command_text(transcription)


if __name__ == "__main__":
    import uvicorn

    host = os.getenv("HOST", "0.0.0.0")
    port = int(os.getenv("PORT", "8765"))
    logger.info("Starting HoloAI Backend on %s:%d", host, port)
    uvicorn.run(app, host=host, port=port)
