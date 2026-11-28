"""gapir-api: HTTP API for Uzbek TTS (Gapiring), meant to sit behind nginx (TLS).

Runs with the Python bundled in a gapir release (stdlib + gapiring, nothing else):
    /opt/gapir/python/bin/python3 -I gapir-api.py

Endpoints
  GET  /health            -> {"ok": true, "models": [...]}             (no key)
  GET  /v1/roles          -> {"voices": [...], "roles": {role: [manner, ...]}}
  POST /v1/tts            JSON {"text", "voice"?, "role"?, "manner"?, "seed"?, "model"?,
                                "register"? (literary|conversational), "temperature"? (0.05-1)}
                          -> audio/wav (24 kHz, mono, 16-bit)
Auth: "Authorization: Bearer <key>" or "X-API-Key: <key>". Keys live in GAPIR_API_KEYS,
one "<name> <key>" per line (# comments allowed); the file is re-read when it changes.

Env: GAPIR_API_KEYS (default /etc/gapir-api/keys), GAPIR_MODELS (default <release>/models),
     GAPIR_API_ADDR (127.0.0.1), GAPIR_API_PORT (8090), GAPIR_THREADS (2), GAPIR_MAX_CHARS (2000),
     GAPIR_MAX_QUEUE (8)

Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0
"""
import os

os.environ["HF_HUB_OFFLINE"] = "1"

import hmac
import io
import json
import re
import sys
import threading
import time
import wave
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import numpy as np
from gapiring import ROLES, Gapiring, manners

_release_models = Path(sys.executable).resolve().parents[2] / "models"  # <base>/python/bin/python3
MODELS = Path(os.environ.get("GAPIR_MODELS") or _release_models)
KEYS_FILE = Path(os.environ.get("GAPIR_API_KEYS", "/etc/gapir-api/keys"))
ADDR = os.environ.get("GAPIR_API_ADDR", "127.0.0.1")
PORT = int(os.environ.get("GAPIR_API_PORT", 8090))
THREADS = int(os.environ.get("GAPIR_THREADS", 2))
MAX_CHARS = int(os.environ.get("GAPIR_MAX_CHARS", 2000))
MAX_QUEUE = int(os.environ.get("GAPIR_MAX_QUEUE", 8))
VOICES = ("f1", "m1")
REGISTERS = ("literary", "conversational")
TEMPERATURE = (0.05, 1.0)  # model default 0.3
RATE = 24000

AVAILABLE = [m for m in ("edge", "large") if (MODELS / m).is_dir()]
_models: dict[str, Gapiring] = {}
_lock = threading.Lock()  # one synthesis at a time: the CPU is the bottleneck anyway
_waiting = 0
_waiting_lock = threading.Lock()


def log(msg: str) -> None:
    print(time.strftime("%Y-%m-%dT%H:%M:%S"), msg, flush=True)


# ---- keys ------------------------------------------------------------------
_keys: dict[str, str] = {}  # key -> name
_keys_mtime = -1.0


def key_name(key: str) -> str | None:
    global _keys, _keys_mtime
    try:
        mtime = KEYS_FILE.stat().st_mtime
        if mtime != _keys_mtime:
            keys = {}
            for line in KEYS_FILE.read_text().splitlines():
                parts = line.split("#", 1)[0].split()
                if len(parts) == 2:
                    keys[parts[1]] = parts[0]
            _keys, _keys_mtime = keys, mtime
    except OSError:
        _keys = {}
    for k, name in _keys.items():
        if key and hmac.compare_digest(k, key):
            return name
    return None


# ---- text ------------------------------------------------------------------
CYR = dict(zip("абвгдезийклмнопрстуфхцчшъьэюяёўқғҳ",
               ["a", "b", "v", "g", "d", "e", "z", "i", "y", "k", "l", "m", "n", "o", "p", "r", "s", "t", "u", "f",
                "x", "ts", "ch", "sh", "'", "", "e", "yu", "ya", "yo", "o'", "q", "g'", "h"]))
CYR["ж"] = "j"


def latin(text: str) -> str:
    """Uzbek Cyrillic -> Latin (the model reads Latin only)."""
    if not re.search("[Ѐ-ӿ]", text):
        return text
    out = []
    for i, c in enumerate(text):
        lo = c.lower()
        if lo == "е":  # word-initial / after a vowel -> "ye"
            prev = text[i - 1].lower() if i else " "
            r = "ye" if not prev.isalpha() or prev in "аоуэиеёюяўъь" else "e"
        else:
            r = CYR.get(lo)
        if r is None:
            out.append(c)
        elif c != lo and r:
            out.append(r[0].upper() + r[1:])
        else:
            out.append(r)
    return "".join(out)


TAG = re.compile(r"\[([A-Za-z ]{1,20})\]")


def tags_lower(text: str) -> str:
    """[LAUGH] -> [laugh]: the normaliser only knows lowercase tags and spells others out."""
    return TAG.sub(lambda m: "[" + m.group(1).lower() + "]", text)


# ---- names / pronunciation ---------------------------------------------------
# The normaliser reads a capital "G" before an apostrophe as a lone letter
# ("G'ayrat" -> "Jiayrat") and spells out words in capitals ("NAVOIY" ->
# "en-ey-vi-..."). Fix both before it runs, and apply the owner's lexicon.
APOS = "‘’'ʻʼ`"
G_APOS = re.compile(rf"\bG[{APOS}](?=[a-z])")
CAPS_WORD = re.compile(rf"\b[A-Z][A-Z{APOS}]{{4,}}\b")  # 5+ letters: names, not SMS/QR
LEXICON_FILE = Path(os.environ.get("GAPIR_LEXICON", "/etc/gapir-api/lexicon"))
_lex: list[tuple[re.Pattern, str]] = []
_lex_mtime = -1.0


def lexicon() -> list[tuple[re.Pattern, str]]:
    """Lines "Yozilishi = O'qilishi" (# comments); re-read when the file changes."""
    global _lex, _lex_mtime
    try:
        mtime = LEXICON_FILE.stat().st_mtime
        if mtime != _lex_mtime:
            rules = []
            for line in LEXICON_FILE.read_text(encoding="utf-8").splitlines():
                line = line.split("#", 1)[0]
                if "=" in line:
                    src, dst = (x.strip() for x in line.split("=", 1))
                    if src and dst:
                        rules.append((re.compile(rf"(?<!\w){re.escape(src)}(?!\w)", re.I), dst))
            rules.sort(key=lambda r: -len(r[0].pattern))  # longer phrases first
            _lex, _lex_mtime = rules, mtime
    except OSError:
        _lex = []
    return _lex


def names(text: str) -> str:
    for pat, dst in lexicon():
        text = pat.sub(dst, text)
    text = CAPS_WORD.sub(lambda m: m.group(0)[0] + m.group(0)[1:].lower(), text)
    return G_APOS.sub("g'", text)


def sentences(text: str):
    for line in text.splitlines():
        for s in re.split(r"(?<=[.!?…])\s+", line.strip()):
            if s.strip():
                yield s.strip()


# ---- synthesis -------------------------------------------------------------
class BadRequest(Exception):
    pass


def model(name: str) -> Gapiring:
    if name not in AVAILABLE:
        raise BadRequest(f"model {name!r} yo'q. Bor: {', '.join(AVAILABLE)}")
    if name not in _models:
        _models[name] = Gapiring(name, path=MODELS, normalize="literary", threads=THREADS)
    return _models[name]


def options(req: dict) -> dict:
    voice = req.get("voice", "f1")
    if voice not in VOICES:
        raise BadRequest(f"voice {voice!r}: f1 yoki m1")
    manner = req.get("manner", "neutral")
    role = req.get("role")
    if role is None:  # infer the role from the manner, like the CLI
        role = next((r for r in ("assistant", "operator", "emotional") if manner in manners(r)), None)
        if role is None:
            raise BadRequest(f"manner {manner!r} hech bir rolda yo'q (GET /v1/roles)")
    if role not in ROLES:
        raise BadRequest(f"role {role!r}: {', '.join(ROLES)}")
    if manner not in manners(role):
        raise BadRequest(f"{role} roli uchun manner: {', '.join(manners(role))}")
    try:
        seed = int(req.get("seed", 0))
    except (TypeError, ValueError):
        raise BadRequest("seed butun son bo'lishi kerak") from None
    register = req.get("register", "literary")
    if register not in REGISTERS:
        raise BadRequest(f"register {register!r}: literary yoki conversational")
    temperature = req.get("temperature")
    if temperature is not None:
        if not isinstance(temperature, (int, float)) or isinstance(temperature, bool) \
                or not TEMPERATURE[0] <= temperature <= TEMPERATURE[1]:
            raise BadRequest(f"temperature {TEMPERATURE[0]} va {TEMPERATURE[1]} oralig'ida son bo'lishi kerak")
        temperature = float(temperature)
    return dict(voice=voice, role=role, manner=manner, seed=seed, register=register, temperature=temperature)


def synthesize(req: dict) -> bytes:
    text = req.get("text")
    if not isinstance(text, str) or not text.strip():
        raise BadRequest("text bo'sh")
    if len(text) > MAX_CHARS:
        raise BadRequest(f"text juda uzun ({len(text)} > {MAX_CHARS} belgi)")
    kw = options(req)
    name = req.get("model", "edge")
    parts = list(sentences(names(tags_lower(latin(text)))))
    with _lock:
        tts = model(name)
        eng = tts._tts  # gapiring 0.1.2 hides register/temperature; set them on the engine (under the lock)
        eng.normalize = kw.pop("register")
        chunks = [np.asarray(a, np.float32) for s in parts for a in eng.speak(s, **kw)]
    pcm = np.clip(np.concatenate(chunks), -1, 1)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes((pcm * 32767).astype("<i2").tobytes())
    return buf.getvalue()


# ---- HTTP ------------------------------------------------------------------
class Handler(BaseHTTPRequestHandler):
    server_version = "gapir-api"
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):  # we log ourselves
        pass

    def send(self, code: int, body: bytes, ctype: str, extra: dict | None = None) -> None:
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def json(self, code: int, obj) -> None:
        self.send(code, json.dumps(obj, ensure_ascii=False).encode(), "application/json; charset=utf-8")

    def error(self, code: int, msg: str) -> None:
        self.json(code, {"error": msg})

    def client(self) -> str | None:
        auth = self.headers.get("Authorization", "")
        key = auth[7:].strip() if auth.lower().startswith("bearer ") else self.headers.get("X-API-Key", "")
        return key_name(key.strip())

    def do_GET(self):
        if self.path == "/health":
            return self.json(200, {"ok": True, "models": AVAILABLE})
        if self.path == "/v1/roles":
            if not self.client():
                return self.error(401, "API kalit noto'g'ri yoki yo'q")
            return self.json(200, {"voices": VOICES, "models": AVAILABLE, "registers": REGISTERS,
                                   "temperature": {"min": TEMPERATURE[0], "max": TEMPERATURE[1], "default": 0.3},
                                   "roles": {r: manners(r) for r in ROLES}})
        self.error(404, "bunday manzil yo'q")

    def do_POST(self):
        global _waiting
        if self.path != "/v1/tts":
            return self.error(404, "bunday manzil yo'q")
        who = self.client()
        if not who:
            return self.error(401, "API kalit noto'g'ri yoki yo'q")
        try:
            n = int(self.headers.get("Content-Length", 0))
        except ValueError:
            n = -1
        if not 0 < n <= MAX_CHARS * 8 + 1024:
            return self.error(413 if n > 0 else 400, "so'rov hajmi noto'g'ri")
        try:
            req = json.loads(self.rfile.read(n))
            if not isinstance(req, dict):
                raise ValueError
        except ValueError:
            return self.error(400, "JSON noto'g'ri")

        with _waiting_lock:
            if _waiting >= MAX_QUEUE:
                return self.error(503, "server band, birozdan keyin urinib ko'ring")
            _waiting += 1
        t0 = time.monotonic()
        try:
            wav = synthesize(req)
        except BadRequest as e:
            return self.error(400, str(e))
        except Exception as e:  # noqa: BLE001
            log(f"{who} ERROR {type(e).__name__}: {e}")
            return self.error(500, "ichki xato")
        finally:
            with _waiting_lock:
                _waiting -= 1
        took = time.monotonic() - t0
        secs = (len(wav) - 44) / 2 / RATE
        log(f"{who} {req.get('model', 'edge')} {len(req['text'])} belgi -> {secs:.1f}s audio, {took:.2f}s")
        self.send(200, wav, "audio/wav", {"X-Audio-Seconds": f"{secs:.2f}", "X-Synth-Seconds": f"{took:.2f}"})


def main() -> None:
    if not AVAILABLE:
        sys.exit(f"gapir-api: {MODELS} da model yo'q")
    for name in AVAILABLE:  # load and warm up everything before accepting requests
        model(name).speak("Salom.")
    srv = ThreadingHTTPServer((ADDR, PORT), Handler)
    srv.daemon_threads = True
    log(f"gapir-api: http://{ADDR}:{PORT} models={AVAILABLE} threads={THREADS} keys={KEYS_FILE}")
    srv.serve_forever()


if __name__ == "__main__":
    main()
