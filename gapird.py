"""gapird: keeps Gapiring models loaded and streams PCM to the `gapir` client.

Protocol (Unix socket):
  request : "key=value\n" lines, an empty line, then UTF-8 text until EOF
            keys: model, voice, role, manner, seed
  response: 1 status byte. 0 = OK, then raw float32 LE mono 24 kHz until close.
            1 = error, then a UTF-8 message until close.

Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0
"""
import os

os.environ["HF_HUB_OFFLINE"] = "1"

import re
import signal
import socket
import sys
import threading
import time
from pathlib import Path

import numpy as np
from gapiring import Gapiring

_bundled = Path(__file__).resolve().parent.parent / "models"  # release layout: <base>/libexec/gapird.py
MODELS = Path(os.environ.get("GAPIR_MODELS") or (_bundled if _bundled.is_dir() else Path.home() / "gapiring-offline/models"))
SOCK = Path(os.environ.get("GAPIR_SOCK", Path.home() / ".cache/gapir/gapir.sock"))
IDLE = float(os.environ.get("GAPIR_IDLE", 3600))  # seconds idle before exit; 0 = never
THREADS = int(os.environ.get("GAPIR_THREADS", 1))  # benchmarked: 1 is fastest on M-series

_models: dict[str, Gapiring] = {}
_lock = threading.Lock()  # one synthesis at a time; ONNX sessions are shared
_last = time.monotonic()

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


def handle(conn: socket.socket) -> None:
    global _last
    with conn:
        data = b""
        while chunk := conn.recv(65536):
            data += chunk
        head, _, body = data.partition(b"\n\n")
        opts = dict(l.split("=", 1) for l in head.decode().splitlines() if "=" in l)
        text = latin(body.decode("utf-8", "replace"))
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
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as e:  # report to client
            try:
                conn.sendall(b"\1" + str(e).encode())
            except OSError:
                pass
        finally:
            _last = time.monotonic()


def main() -> None:
    SOCK.parent.mkdir(parents=True, exist_ok=True)
    SOCK.unlink(missing_ok=True)
    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(str(SOCK.with_suffix(".tmp")))
    os.chmod(SOCK.with_suffix(".tmp"), 0o600)
    model(os.environ.get("GAPIR_PRELOAD", "edge"))  # warm up before accepting
    next(iter(_models.values())).speak("Salom.")
    srv.listen(16)
    os.replace(SOCK.with_suffix(".tmp"), SOCK)  # socket appears only when ready

    def bye(*_):
        SOCK.unlink(missing_ok=True)
        os._exit(0)

    signal.signal(signal.SIGTERM, bye)
    signal.signal(signal.SIGINT, bye)
    if IDLE > 0:
        def watchdog():
            while True:
                time.sleep(30)
                if not _lock.locked() and time.monotonic() - _last > IDLE:
                    bye()
        threading.Thread(target=watchdog, daemon=True).start()
    print(f"gapird: {SOCK} ({THREADS} threads)", file=sys.stderr, flush=True)
    while True:
        conn, _ = srv.accept()
        threading.Thread(target=handle, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    main()
