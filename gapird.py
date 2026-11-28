"""gapird: keeps Gapiring models loaded and streams PCM to the `gapir` client.

Runs on Windows, Linux and macOS. Listens on 127.0.0.1 (random port); the port and a
random token are written to <state>/daemon.port only once the model is warm, so the file
appearing means "ready". <state> is %LOCALAPPDATA%\\gapir on Windows, else
$XDG_CACHE_HOME/gapir or ~/.cache/gapir; GAPIR_STATE overrides it.

Protocol:
  request : "key=value\\n" lines, an empty line, then UTF-8 text until EOF.
            token=<token> must come first. cmd=ping|stop for control requests; otherwise
            model, voice, role, manner, seed select the synthesis.
  response: 1 status byte. 0 = OK, then raw float32 LE mono 24 kHz until close.
            1 = error, then a UTF-8 message until close.

Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0
"""
import os

os.environ["HF_HUB_OFFLINE"] = "1"

import hmac
import re
import secrets
import signal
import socket
import sys
import threading
import time
from pathlib import Path


def _state_dir() -> Path:
    if os.environ.get("GAPIR_STATE"):
        return Path(os.environ["GAPIR_STATE"])
    if os.name == "nt":
        return Path(os.environ["LOCALAPPDATA"]) / "gapir"
    return Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "gapir"


STATE = _state_dir()
STATE.mkdir(parents=True, exist_ok=True)
PORT_FILE = STATE / "daemon.port"
# pythonw on Windows has no stderr at all: always log to a file
sys.stderr = sys.stdout = open(STATE / "daemon.log", "w", encoding="utf-8", buffering=1)

import numpy as np  # noqa: E402  (after the log is set up, so import errors are logged)
from gapiring import Gapiring  # noqa: E402

_bundled = Path(__file__).resolve().parent.parent / "models"  # release layout: <base>/libexec/gapird.py
MODELS = Path(os.environ.get("GAPIR_MODELS") or (_bundled if _bundled.is_dir() else Path.home() / "gapiring-offline/models"))
IDLE = float(os.environ.get("GAPIR_IDLE", 3600))  # seconds idle before exit; 0 = never
THREADS = int(os.environ.get("GAPIR_THREADS", 1))  # benchmarked: 1 is fastest on M-series
TOKEN = secrets.token_hex(16)

_models: dict[str, Gapiring] = {}
_lock = threading.Lock()  # one synthesis at a time; ONNX sessions are shared
_last = time.monotonic()
_port = 0

CYR = dict(zip("абвгдезийклмнопрстуфхцчшъьэюяёўқғҳ",
               ["a", "b", "v", "g", "d", "e", "z", "i", "y", "k", "l", "m", "n", "o", "p", "r", "s", "t", "u", "f",
                "x", "ts", "ch", "sh", "'", "", "e", "yu", "ya", "yo", "o'", "q", "g'", "h"]))
CYR["ж"] = "j"


def latin(text: str) -> str:
    if not re.search("[Ѐ-ӿ]", text):
        return text
    out = []
    for i, c in enumerate(text):
        lo = c.lower()
        if lo == "е":  # word-initial / after vowel -> "ye"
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


def sentences(text: str):
    for line in text.splitlines():
        for s in re.split(r"(?<=[.!?…])\s+", line.strip()):
            if s.strip():
                yield s.strip()


def model(name: str) -> Gapiring:
    if name not in ("edge", "large"):
        raise ValueError(f"model {name!r}: edge yoki large")
    if not (MODELS / name).is_dir():
        raise ValueError(f"{name} modeli o'rnatilmagan ({MODELS / name} yo'q)")
    if name not in _models:
        _models[name] = Gapiring(name, path=MODELS, normalize="literary", threads=THREADS)
    return _models[name]


def bye(*_):
    try:  # remove the port file only if it is still ours
        if PORT_FILE.read_text().split()[0] == str(_port):
            PORT_FILE.unlink()
    except (OSError, IndexError):
        pass
    os._exit(0)


def handle(conn: socket.socket) -> None:
    global _last
    with conn:
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        conn.settimeout(30)
        data = b""
        while chunk := conn.recv(65536):
            data += chunk
        conn.settimeout(None)
        head, _, body = data.partition(b"\n\n")
        opts = dict(l.split("=", 1) for l in head.decode("utf-8", "replace").splitlines() if "=" in l)
        if not hmac.compare_digest(opts.get("token", ""), TOKEN):
            return  # not our client
        cmd = opts.get("cmd")
        if cmd == "ping":
            conn.sendall(b"\0")
            return
        if cmd == "stop":
            conn.sendall(b"\0")
            conn.close()
            bye()
        text = tags_lower(latin(body.decode("utf-8", "replace")))
        try:
            with _lock:
                tts = model(opts.get("model", "edge"))
                kw = dict(voice=opts.get("voice", "f1"), role=opts.get("role", "assistant"),
                          manner=opts.get("manner", "neutral"), seed=int(opts.get("seed", 0)))
                parts = list(sentences(text))
                if not parts:
                    raise ValueError("matn bo'sh")
                ok = False
                for s in parts:
                    for audio in tts.stream(s, **kw):
                        if not ok:
                            conn.sendall(b"\0")
                            ok = True
                        conn.sendall(np.asarray(audio, "<f4").tobytes())
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass
        except Exception as e:  # report to client
            try:
                conn.sendall(b"\1" + str(e).encode())
            except OSError:
                pass
        finally:
            _last = time.monotonic()


def already_running() -> bool:
    try:
        port, token = PORT_FILE.read_text().split()[:2]
        with socket.create_connection(("127.0.0.1", int(port)), timeout=2) as s:
            s.sendall(f"token={token}\ncmd=ping\n\n".encode())
            s.shutdown(socket.SHUT_WR)
            return s.recv(1) == b"\0"
    except (OSError, ValueError):
        return False


def main() -> None:
    global _port
    if already_running():
        print("gapird: boshqa daemon allaqachon ishlayapti", file=sys.stderr)
        return
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.bind(("127.0.0.1", 0))
    _port = srv.getsockname()[1]
    model(os.environ.get("GAPIR_PRELOAD", "edge"))  # warm up before announcing the port
    next(iter(_models.values())).speak("Salom.")
    srv.listen(16)

    tmp = PORT_FILE.with_suffix(".tmp")
    tmp.write_text(f"{_port} {TOKEN}\n")
    if os.name != "nt":
        os.chmod(tmp, 0o600)
    os.replace(tmp, PORT_FILE)  # appears only when ready

    if os.name != "nt":
        signal.signal(signal.SIGTERM, bye)
    signal.signal(signal.SIGINT, bye)
    if IDLE > 0:
        def watchdog():
            while True:
                time.sleep(30)
                if not _lock.locked() and time.monotonic() - _last > IDLE:
                    bye()
        threading.Thread(target=watchdog, daemon=True).start()
    print(f"gapird: 127.0.0.1:{_port} ({THREADS} threads, models: {MODELS})", file=sys.stderr)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=handle, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    try:
        main()
    except Exception:
        import traceback
        traceback.print_exc()
        sys.exit(1)
