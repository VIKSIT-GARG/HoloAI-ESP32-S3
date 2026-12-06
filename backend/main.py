"""
HoloAI - AI Backend Service
FastAPI application integrating faster-whisper STT with Local Ollama LLM (and optional Google Gemini) for ESP32-S3.
"""

import base64
import io
import json
import logging
import os
import re
import threading
import urllib.error
import urllib.request
import wave
from contextlib import asynccontextmanager
from typing import Any, Literal, Optional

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
LLM_BACKEND = os.getenv("LLM_BACKEND", "auto").strip().lower()  # "ollama", "auto", "gemini", "offline"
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
OLLAMA_URL = (os.getenv("OLLAMA_URL", "http://127.0.0.1:11434").strip() or "http://127.0.0.1:11434").rstrip("/")
OLLAMA_MODEL = os.getenv("OLLAMA_MODEL", "").strip()
OLLAMA_TIMEOUT = float(os.getenv("OLLAMA_TIMEOUT", "22.0"))
OLLAMA_KEEP_ALIVE = os.getenv("OLLAMA_KEEP_ALIVE", "15m").strip() or "15m"
OLLAMA_NUM_CTX = int(os.getenv("OLLAMA_NUM_CTX", "2048"))
OLLAMA_NUM_PREDICT = int(os.getenv("OLLAMA_NUM_PREDICT", "220"))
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

# Initialize Google GenAI Clients only when cloud Gemini is enabled
gemini_client = None
gemini_transcribe_client = None
use_cloud_gemini = LLM_BACKEND in ("auto", "gemini")
if use_cloud_gemini and GEMINI_API_KEY and GEMINI_API_KEY != "your_gemini_api_key_here":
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
    logger.info("Cloud Gemini disabled (LLM_BACKEND=%s). Using Local Ollama / deterministic rules.", LLM_BACKEND)


def fetch_ollama_models(timeout: float = 1.5) -> list[dict[str, Any]]:
    """Queries the local Ollama server for installed models."""
    try:
        req = urllib.request.Request(f"{OLLAMA_URL}/api/tags", method="GET")
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            data = json.loads(resp.read().decode("utf-8"))
        models = data.get("models", [])
        return models if isinstance(models, list) else []
    except Exception:
        return []


def _is_embedding_model(model_info: dict[str, Any]) -> bool:
    name = str(model_info.get("name", "")).lower()
    caps = model_info.get("capabilities") or []
    return "embed" in name or caps == ["embedding"]


def resolve_ollama_model() -> tuple[Optional[str], bool]:
    """
    Determines the best local Ollama model to use.
    Returns (model_name, ollama_reachable).
    """
    models = fetch_ollama_models(timeout=1.5)
    reachable = bool(models)
    explicit = OLLAMA_MODEL if OLLAMA_MODEL and OLLAMA_MODEL.lower() != "auto" else ""

    if explicit:
        return explicit, reachable

    candidates = [m for m in models if not _is_embedding_model(m) and m.get("name")]
    if not candidates:
        return None, reachable

    # Prefer general fast chat models over large >10 GB or vision-heavy models for ESP32 latency
    def _rank(m: dict[str, Any]) -> tuple[int, int, str]:
        name = str(m.get("name", "")).lower()
        size_bytes = int(m.get("size") or 0)
        too_big = 1 if size_bytes > 10_000_000_000 else 0
        is_vl = 1 if "vl" in name else 0
        return (too_big, is_vl, str(size_bytes).zfill(15) + name)

    best = sorted(candidates, key=_rank)[0]
    return str(best["name"]), True


def warmup_ollama_background() -> None:
    """Preloads the selected local Ollama model into memory without blocking server startup."""
    if LLM_BACKEND == "offline":
        return
    if LLM_BACKEND == "gemini" and gemini_client:
        return
    if LLM_BACKEND == "auto" and gemini_client:
        return

    model_name, reachable = resolve_ollama_model()
    if not model_name or not reachable:
        logger.warning(
            "Local Ollama not reachable or no chat models found at %s (LLM_BACKEND=%s).",
            OLLAMA_URL,
            LLM_BACKEND,
        )
        return

    def _preload():
        try:
            payload = json.dumps({"model": model_name, "prompt": "", "keep_alive": OLLAMA_KEEP_ALIVE}).encode("utf-8")
            req = urllib.request.Request(
                f"{OLLAMA_URL}/api/generate",
                data=payload,
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            with urllib.request.urlopen(req, timeout=max(OLLAMA_TIMEOUT, 30.0)):
                pass
            logger.info("Local Ollama model '%s' preloaded into memory (keep_alive=%s).", model_name, OLLAMA_KEEP_ALIVE)
        except Exception as exc:
            logger.warning("Local Ollama warmup skipped (%s).", exc)

    threading.Thread(target=_preload, daemon=True, name="ollama-warmup").start()


@asynccontextmanager
async def lifespan(_app: FastAPI):
    warmup_ollama_background()
    yield


app = FastAPI(
    title="HoloAI Assistant Backend",
    version="1.2.0",
    description="Speech recognition, Local Ollama / Gemini intent analysis, and hardware command server for ESP32-S3 HoloAI",
    lifespan=lifespan,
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


class IntentPayload(BaseModel):
    type: Literal["device_command", "ai_response"] = Field(
        description="Use device_command for LED/alert/status/clear actions; ai_response for questions and greetings."
    )
    action: Literal["set_led", "alert_mode", "system_status", "clear_screen", "none"] = Field(
        description="Allowlisted device action."
    )
    color: Optional[
        Literal["red", "green", "blue", "yellow", "cyan", "magenta", "white", "orange", "off"]
    ] = Field(default="cyan", description="RGB LED color to show.")
    display_title: str = Field(description="Short uppercase ASCII header, max 14 chars.")
    display_text: str = Field(
        description="Concise plain ASCII answer for a 128x160 TFT display, max 160 characters."
    )
    beep: bool = Field(default=True, description="Whether to play confirmation beep.")
    beep_pattern: Literal["confirm", "alert", "error", "none"] = Field(
        default="confirm", description="Buzzer pattern."
    )


GeminiIntentPayload = IntentPayload


def to_tft_ascii(text: str) -> str:
    """Normalizes quotes/dashes and removes non-ASCII symbols unsupported by ST7735 fonts."""
    if not text:
        return ""
    replacements = {
        "\u2018": "'",
        "\u2019": "'",
        "\u201c": '"',
        "\u201d": '"',
        "\u2013": "-",
        "\u2014": "-",
        "\u2026": "...",
    }
    for src, dst in replacements.items():
        text = text.replace(src, dst)
    return text.encode("ascii", "ignore").decode("ascii")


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
    """Offline rule-based fallback when both Local Ollama and optional Cloud Gemini are unavailable."""
    cmd = match_allowlisted_command(text)
    if cmd:
        return cmd

    norm = text.lower().strip()
    is_question = norm.startswith(
        ("what ", "why ", "how ", "who ", "when ", "where ", "explain ", "define ", "describe ", "tell me ")
    ) or norm.endswith("?")
    if not is_question:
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
            f"Heard: '{to_tft_ascii(text)}'. AI engine unavailable right now; offline command mode active."
        ),
        beep=True,
        beep_pattern="confirm",
    )


def _text_allows_hardware_action(text: str) -> bool:
    """Prevents general Q&A utterances from accidentally triggering LED or siren actions."""
    norm = re.sub(r"[^\w\s?]", " ", text.lower()).strip()
    if norm.endswith("?") or norm.startswith(
        ("what ", "why ", "how ", "who ", "when ", "where ", "explain ", "define ", "describe ", "tell me ")
    ):
        return False
    hw_keywords = (
        "light", "led", "lamp", "color", "glow",
        "alert", "emergency", "security", "alarm", "siren",
        "status", "clear", "reset", "idle",
    )
    return any(k in norm for k in hw_keywords)


def sanitize_llm_payload(text: str, data: dict) -> DeviceResponse:
    """Validates and normalizes LLM output against strict device allowlists and TFT ASCII limits."""
    action = str(data.get("action", "none")).strip().lower()
    if action not in ALLOWED_ACTIONS:
        action = "none"

    if action != "none" and not _text_allows_hardware_action(text):
        action = "none"

    resp_type = str(data.get("type", "ai_response")).strip().lower()
    if action == "none":
        resp_type = "ai_response"
    elif resp_type not in ("device_command", "ai_response"):
        resp_type = "device_command"

    default_color = "red" if action == "alert_mode" else ("blue" if action == "clear_screen" else "cyan")
    if action == "none":
        color = "blue" if any(g in text.lower() for g in ("hello", "hi ", "good morning", "good evening")) else "cyan"
    else:
        color = normalize_color(data.get("color"), default=default_color)

    beep_pattern = str(data.get("beep_pattern", "confirm")).strip().lower()
    if action == "alert_mode":
        beep_pattern = "alert"
    elif beep_pattern not in ALLOWED_BEEP_PATTERNS or beep_pattern in ("none", "alert"):
        beep_pattern = "confirm"

    title = to_tft_ascii(str(data.get("display_title") or "HOLO/AI")).strip().upper()[:14] or "HOLO/AI"
    display_text = smart_truncate(to_tft_ascii(str(data.get("display_text") or "")), max_len=200)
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


def _extract_json_object(raw_text: str) -> dict[str, Any]:
    cleaned = (raw_text or "").strip()
    if cleaned.startswith("```"):
        cleaned = re.sub(r"^```[a-zA-Z]*\n", "", cleaned)
        cleaned = re.sub(r"\n```$", "", cleaned).strip()
    try:
        return json.loads(cleaned)
    except json.JSONDecodeError:
        start = cleaned.find("{")
        end = cleaned.rfind("}")
        if start != -1 and end > start:
            return json.loads(cleaned[start : end + 1])
        raise


def process_with_ollama(text: str, system_prompt: str) -> Optional[DeviceResponse]:
    """Queries the local Ollama LLM server with structured JSON output and automatic model resolution."""
    model_name, reachable = resolve_ollama_model()
    if not model_name:
        logger.warning("No local Ollama chat model configured or installed at %s.", OLLAMA_URL)
        return None
    if not reachable and OLLAMA_MODEL.lower() in ("", "auto"):
        logger.warning("Local Ollama daemon is unreachable at %s.", OLLAMA_URL)
        return None

    schema = IntentPayload.model_json_schema()
    base_body = {
        "model": model_name,
        "messages": [
            {"role": "system", "content": system_prompt},
            {"role": "user", "content": f"User input: {text}"},
        ],
        "stream": False,
        "keep_alive": OLLAMA_KEEP_ALIVE,
        "options": {
            "temperature": 0.2,
            "num_ctx": OLLAMA_NUM_CTX,
            "num_predict": OLLAMA_NUM_PREDICT,
        },
    }

    for fmt in (schema, "json"):
        payload = json.dumps({**base_body, "format": fmt}).encode("utf-8")
        req = urllib.request.Request(
            f"{OLLAMA_URL}/api/chat",
            data=payload,
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(req, timeout=OLLAMA_TIMEOUT) as resp:
                body = json.loads(resp.read().decode("utf-8"))
            raw = body.get("message", {}).get("content", "")
            if raw:
                parsed = _extract_json_object(raw)
                logger.info("Local Ollama (%s) succeeded.", model_name)
                return sanitize_llm_payload(text, parsed)
        except urllib.error.HTTPError as http_err:
            if http_err.code == 400 and fmt != "json":
                logger.debug("Ollama rejected JSON schema format; retrying with format='json'.")
                continue
            logger.warning("Local Ollama HTTP error (%s): %s", model_name, http_err)
            return None
        except Exception as exc:
            logger.warning("Local Ollama request failed (%s): %s", model_name, exc)
            return None
    return None


def _run_gemini_intent(text: str, system_prompt: str) -> Optional[DeviceResponse]:
    if not gemini_client:
        return None
    from google.genai import types

    candidate_models = []
    for m in [MODEL_NAME, *FALLBACK_MODELS]:
        if m and m not in candidate_models:
            candidate_models.append(m)

    schema = IntentPayload.model_json_schema()
    gen_config = types.GenerateContentConfig(
        system_instruction=system_prompt,
        response_mime_type="application/json",
        response_schema=IntentPayload,
    )
    for model_id in candidate_models:
        try:
            response = gemini_client.models.generate_content(
                model=model_id,
                contents=f"User command: {text}",
                config=gen_config,
            )
            parsed = _extract_json_object(response.text or "")
            logger.info("Gemini generate_content (%s) succeeded.", model_id)
            return sanitize_llm_payload(text, parsed)
        except Exception as e:
            logger.warning("generate_content '%s' failed (%s). Trying interactions...", model_id, e)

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
            parsed = _extract_json_object(interaction.output_text or "")
            logger.info("Gemini Interactions (%s) succeeded.", model_id)
            return sanitize_llm_payload(text, parsed)
        except Exception as e:
            logger.warning("Model '%s' failed (%s). Trying next fallback...", model_id, e)
    return None


def process_command_text(text: str) -> DeviceResponse:
    """Routes explicit commands fast-path (<2ms), then dispatches to Local Ollama or optional Gemini."""
    direct_cmd = match_allowlisted_command(text)
    if direct_cmd:
        logger.info("Matched deterministic command: action=%s color=%s", direct_cmd.action, direct_cmd.color)
        return direct_cmd

    system_prompt = (
        "You are HoloAI, a concise voice assistant on an ESP32-S3 with a 128x160 TFT display, RGB LED, and buzzer. "
        "Output JSON matching this exact schema: "
        '{"type":"ai_response|device_command","action":"none|set_led|alert_mode|system_status|clear_screen",'
        '"color":"cyan|blue|red|green|yellow|magenta|white|orange|off","display_title":"<=14 UPPERCASE ASCII",'
        '"display_text":"<=160 plain ASCII chars","beep":true,"beep_pattern":"confirm|alert|error|none"}.\n'
        "Rules:\n"
        "1. For questions, explanations, jokes, or greetings, ALWAYS use type='ai_response', action='none', "
        "color='cyan' (or 'blue' for greeting), beep=true, beep_pattern='confirm'.\n"
        "2. Only use set_led/alert_mode/system_status/clear_screen if the user explicitly asked for hardware control.\n"
        "3. Use plain ASCII only (no emojis, no markdown) and keep display_text under 160 characters (1-2 clear sentences)."
    )

    if LLM_BACKEND in ("ollama", "local"):
        ollama_resp = process_with_ollama(text, system_prompt)
        if ollama_resp:
            return ollama_resp
        return rule_based_fallback(text)

    if LLM_BACKEND == "gemini":
        gem_resp = _run_gemini_intent(text, system_prompt)
        if gem_resp:
            return gem_resp
        return rule_based_fallback(text)

    if LLM_BACKEND == "offline":
        return rule_based_fallback(text)

    # LLM_BACKEND == "auto": prefer Gemini only if a real key is configured; otherwise Local Ollama first
    if gemini_client:
        gem_resp = _run_gemini_intent(text, system_prompt)
        if gem_resp:
            return gem_resp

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
    ollama_model, ollama_ok = resolve_ollama_model()
    if LLM_BACKEND == "offline":
        engine = "offline_rule_based"
    elif LLM_BACKEND in ("ollama", "local"):
        engine = f"ollama:{ollama_model}" if ollama_model else "offline_rule_based"
    elif LLM_BACKEND == "gemini":
        engine = MODEL_NAME if gemini_client else "offline_rule_based"
    elif gemini_client:
        engine = MODEL_NAME
    elif ollama_model:
        engine = f"ollama:{ollama_model}"
    else:
        engine = "offline_rule_based"

    return {
        "device": "HoloAI ESP32-S3 Assistant",
        "stt_engine": "faster-whisper" if (STT_BACKEND == "faster-whisper" and whisper_model) else "gemini-3.5-transcribe",
        "llm_backend": LLM_BACKEND,
        "llm_engine": engine,
        "ollama_available": ollama_ok,
        "ollama_model": ollama_model,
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
