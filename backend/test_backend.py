"""
Automated verification tests for HoloAI Backend.
Verifies health, deterministic allowlisted hardware commands, LLM QA, and audio validation.
"""

import io
import math
import struct
import wave

from fastapi.testclient import TestClient
from main import ALLOWED_COLORS, app, sanitize_llm_payload

client = TestClient(app)


def make_wav_bytes(freq_hz: float = 0.0, duration_s: float = 0.5, amplitude: int = 0) -> bytes:
    sample_rate = 16000
    n_samples = int(sample_rate * duration_s)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(sample_rate)
        if amplitude <= 0 or freq_hz <= 0:
            wf.writeframes(b"\x00\x00" * n_samples)
        else:
            frames = bytearray()
            for i in range(n_samples):
                val = int(amplitude * math.sin(2.0 * math.pi * freq_hz * (i / sample_rate)))
                frames.extend(struct.pack("<h", max(-32768, min(32767, val))))
            wf.writeframes(bytes(frames))
    return buf.getvalue()


def test_health_and_root():
    res = client.get("/health")
    assert res.status_code == 200
    assert res.json() == {"status": "ok"}

    root = client.get("/")
    assert root.status_code == 200
    body = root.json()
    assert body["status"] == "ready"
    assert "llm_backend" in body and "llm_engine" in body
    print("✓ Health & root endpoints passed:", body)


def test_chat_allowlisted_commands():
    # 1. LED color command
    res = client.post("/chat", json={"text": "turn the light green"})
    assert res.status_code == 200
    data = res.json()
    assert data["action"] == "set_led"
    assert data["color"] == "green"
    assert data["beep"] is True
    print("✓ LED green rule passed:", data)

    # 2. Purple alias -> magenta allowlist
    res = client.post("/chat", json={"text": "make the light purple"})
    assert res.status_code == 200
    data = res.json()
    assert data["action"] == "set_led"
    assert data["color"] in ALLOWED_COLORS and data["color"] == "magenta"
    print("✓ LED purple->magenta allowlist passed:", data)

    # 3. Alert test
    res = client.post("/chat", json={"text": "activate alert mode"})
    assert res.status_code == 200
    data = res.json()
    assert data["action"] == "alert_mode"
    assert data["color"] == "red"
    assert data["beep_pattern"] == "alert"
    print("✓ Alert rule passed:", data)

    # 4. System status test
    res = client.post("/chat", json={"text": "check system status"})
    assert res.status_code == 200
    data = res.json()
    assert data["action"] == "system_status"
    assert data["color"] == "cyan"
    print("✓ System status rule passed:", data)

    # 5. Clear screen / return to idle
    res = client.post("/chat", json={"text": "return to idle"})
    assert res.status_code == 200
    data = res.json()
    assert data["action"] == "clear_screen"
    assert data["color"] == "blue"
    print("✓ Clear/idle rule passed:", data)


def test_chat_ai_question():
    res = client.post("/chat", json={"text": "What is IoT?"})
    assert res.status_code == 200
    data = res.json()
    assert data["type"] == "ai_response"
    assert data["action"] == "none"
    assert data["beep_pattern"] == "confirm"
    assert len(data["display_text"]) > 10
    assert data["display_text"].isascii()
    assert data["beep"] is True
    print("✓ AI question passed:", data)


def test_sanitizer_guards():
    # Ensure a small local LLM accidentally returning alert_mode + emoji on a Q&A cannot fire sirens
    guarded = sanitize_llm_payload(
        "What is photosynthesis?",
        {
            "type": "device_command",
            "action": "alert_mode",
            "color": "red",
            "display_title": "Photo\U0001f680",
            "display_text": "Plants convert sunlight \u2014 energy \u2728",
            "beep": True,
            "beep_pattern": "alert",
        },
    )
    assert guarded.action == "none"
    assert guarded.type == "ai_response"
    assert guarded.beep_pattern == "confirm"
    assert guarded.display_text.isascii() and guarded.display_title.isascii()
    print("✓ Local LLM safety/ASCII sanitizer passed:", guarded.model_dump())


def test_audio_endpoints():
    # 1. Too small payload
    res = client.post("/process_audio", content=b"tiny", headers={"Content-Type": "audio/wav"})
    assert res.status_code == 200
    assert res.json()["display_title"] == "AUDIO ERROR"

    # 2. Corrupt WAV bytes
    res = client.post("/process_audio", content=b"not_a_wav" * 30, headers={"Content-Type": "audio/wav"})
    assert res.status_code == 200
    assert res.json()["display_title"] == "AUDIO ERROR"

    # 3. Silent WAV should trigger NOT HEARD (not hallucinate text)
    silent_wav = make_wav_bytes(freq_hz=0.0, duration_s=0.5, amplitude=0)
    res = client.post("/process_audio", content=silent_wav, headers={"Content-Type": "audio/wav"})
    assert res.status_code == 200
    data = res.json()
    assert data["status"] == "error"
    assert data["display_title"] == "NOT HEARD"
    print("✓ Audio validation & silence gate passed")


if __name__ == "__main__":
    test_health_and_root()
    test_chat_allowlisted_commands()
    test_sanitizer_guards()
    test_chat_ai_question()
    test_audio_endpoints()
    print("\nAll backend verification tests passed!")
