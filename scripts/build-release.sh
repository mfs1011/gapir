#!/usr/bin/env bash
# Build one gapir release archive for one platform, on that platform (CI runs it per OS):
#   dist/gapir-<ver>-<plat>.tar.gz   (macos-arm64, linux-x64, linux-arm64)
#   dist/gapir-<ver>-windows-x64.zip
# Contents: client, daemon, standalone CPython 3.13 with hash-locked wheels, edge model.
#
# Usage: scripts/build-release.sh 0.2.0 macos-arm64
# Env:   GAPIR_MODELS_DIR  folder with edge/ (default: download release models-v1 from GAPIR_REPO)
#        GAPIR_WHEELS      local wheel folder for an offline build (hashes are still checked)
#        GAPIR_REPO        owner/repo for the models release (default: $GITHUB_REPOSITORY or mfs1011/gapir)
set -euo pipefail

VERSION=${1:?versiya kerak, masalan: scripts/build-release.sh 0.2.0 macos-arm64}
PLAT=${2:?platforma kerak: macos-arm64 | linux-x64 | linux-arm64 | windows-x64}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
REPO=${GAPIR_REPO:-${GITHUB_REPOSITORY:-mfs1011/gapir}}

# Pinned standalone CPython (astral-sh/python-build-standalone) and its sha256 per platform.
PY_RELEASE=20261110
PY_VERSION=3.13.18
case $PLAT in
  macos-arm64) PY_TRIPLE=aarch64-apple-darwin      PY_SHA=7a2384641584ab9984221fcb0fc9265df465922af71be71410529e2a9c3f0540 ;;
  windows-x64) PY_TRIPLE=x86_64-pc-windows-msvc    PY_SHA=2e0fed09d48989f64c9305da9ff2d37a41c0d13ab2aa6283405b2b620dfbf805 ;;
  linux-x64)   PY_TRIPLE=x86_64-unknown-linux-gnu  PY_SHA=f2d2199eb25880e07863b391cf7124e7ffa1338b0d65600dfcec117c4223a7fb ;;
  linux-arm64) PY_TRIPLE=aarch64-unknown-linux-gnu PY_SHA=55c00325f7c1fddf325dfc621aabdfbbac4dc54adda224af88ec411dc12db239 ;;
  *) echo "noma'lum platforma: $PLAT" >&2; exit 1 ;;
esac
PY_TARBALL="cpython-${PY_VERSION}+${PY_RELEASE}-${PY_TRIPLE}-install_only_stripped.tar.gz"
PY_URL="https://github.com/astral-sh/python-build-standalone/releases/download/${PY_RELEASE}/${PY_TARBALL//+/%2B}"
EDGE_SHA=0cce40be1ed45e2038425911a7f53bdcfe779dcc2206f838ff5df24f1c8d8d76  # models-v1/gapir-model-edge.tar.gz

NAME="gapir-${VERSION}-${PLAT}"
BUILD="$ROOT/build/$PLAT"
STAGE="$BUILD/stage/$NAME"
CACHE="$ROOT/build/cache"
DIST="$ROOT/dist"

sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1" | cut -d' ' -f1; else shasum -a 256 "$1" | cut -d' ' -f1; fi; }
check() { [[ $(sha256 "$1") == "$2" ]] || { echo "sha256 mos emas: $1" >&2; exit 1; }; }
native() { if [[ $PLAT == windows-* ]]; then cygpath -w "$1"; else echo "$1"; fi; }  # path for .exe args

rm -rf "$BUILD"
mkdir -p "$STAGE/gapir"/{bin,libexec,models} "$CACHE" "$DIST"

echo "==> Python $PY_VERSION ($PY_TRIPLE)"
if [[ ! -f "$CACHE/$PY_TARBALL" ]]; then
  curl -fsSL --retry 3 -o "$CACHE/$PY_TARBALL.part" "$PY_URL"
  check "$CACHE/$PY_TARBALL.part" "$PY_SHA"
  mv "$CACHE/$PY_TARBALL.part" "$CACHE/$PY_TARBALL"
fi
check "$CACHE/$PY_TARBALL" "$PY_SHA"
tar -xzf "$CACHE/$PY_TARBALL" -C "$STAGE/gapir"          # -> gapir/python/
if [[ $PLAT == windows-* ]]; then PY="$STAGE/gapir/python/python.exe"; else PY="$STAGE/gapir/python/bin/python3"; fi

echo "==> Python paketlari (locks/$PLAT.txt, hash bilan)"
PIP=(--quiet --disable-pip-version-check --no-warn-script-location --require-hashes --only-binary=:all: --no-deps)
[[ -n ${GAPIR_WHEELS:-} ]] && PIP+=(--no-index --find-links "$(native "$GAPIR_WHEELS")")
"$PY" -m pip install "${PIP[@]}" -r "$(native "$ROOT/locks/$PLAT.txt")"
"$PY" -m pip uninstall --quiet -y pip
find "$STAGE/gapir/python" -maxdepth 3 -type d \( -name tkinter -o -name idlelib -o -name turtledemo -o -name ensurepip \) -prune -exec rm -rf {} +
# Tcl/Tk runtime (tkinter is gone). Exact versioned names only: Windows and macOS file systems are
# case-insensitive, and a loose "lib/thread*" once matched the stdlib's Lib/threading.py on Windows.
rm -rf "$STAGE/gapir/python/Scripts"  # pip console-script launchers, unused
if [[ $PLAT == windows-* ]]; then
  rm -rf "$STAGE/gapir/python/tcl"
else
  rm -rf "$STAGE/gapir/python/lib"/{tcl8,tk8,itcl4,thread2}*
fi
"$PY" -I -c 'import os; os.environ["HF_HUB_OFFLINE"]="1"; import gapiring, onnxruntime, numpy, soundfile; print("   ok: onnxruntime", onnxruntime.__version__)'

echo "==> edge model"
if [[ -n ${GAPIR_MODELS_DIR:-} ]]; then
  cp -R "$GAPIR_MODELS_DIR/edge" "$STAGE/gapir/models/"
else
  EDGE="$CACHE/gapir-model-edge.tar.gz"
  if [[ ! -f $EDGE ]] || [[ $(sha256 "$EDGE") != "$EDGE_SHA" ]]; then
    if command -v gh >/dev/null; then
      gh release download models-v1 --repo "$REPO" --pattern gapir-model-edge.tar.gz --dir "$CACHE" --clobber
    else  # e.g. inside the manylinux container: GitHub API + token
      : "${GH_TOKEN:?GH_TOKEN kerak, gh topilmadi}"
      url=$(curl -fsSL -H "Authorization: Bearer $GH_TOKEN" "https://api.github.com/repos/$REPO/releases/tags/models-v1" |
            "$PY" -I -c 'import json,sys; print(next(a["url"] for a in json.load(sys.stdin)["assets"] if a["name"]=="gapir-model-edge.tar.gz"))')
      curl -fsSL --retry 3 -H "Authorization: Bearer $GH_TOKEN" -H "Accept: application/octet-stream" -o "$EDGE" "$url"
    fi
  fi
  check "$EDGE" "$EDGE_SHA"
  tar -xzf "$EDGE" -C "$STAGE/gapir"                     # -> gapir/models/edge
fi

echo "==> klient"
CFLAGS=(-O2 -Wall -Wextra "-DGAPIR_VERSION=\"$VERSION\"")
case $PLAT in
  macos-*)
    cc "${CFLAGS[@]}" -o "$STAGE/gapir/bin/gapir" "$ROOT/gapir.c" -framework CoreFoundation -framework CoreAudio -framework AudioToolbox
    codesign -s - -f "$STAGE/gapir/bin/gapir" 2>/dev/null
    EXE="$STAGE/gapir/bin/gapir" ;;
  linux-*)
    cc "${CFLAGS[@]}" -o "$STAGE/gapir/bin/gapir" "$ROOT/gapir.c" -lpthread -ldl -lm
    strip "$STAGE/gapir/bin/gapir"
    EXE="$STAGE/gapir/bin/gapir" ;;
  windows-*)
    command -v gcc >/dev/null || { echo "gcc (MinGW-w64) kerak" >&2; exit 1; }
    gcc "${CFLAGS[@]}" -static -s -o "$STAGE/gapir/bin/gapir.exe" "$ROOT/gapir.c" -lws2_32 -lole32 -lshell32
    EXE="$STAGE/gapir/bin/gapir.exe" ;;
esac
cp "$ROOT/gapird.py" "$STAGE/gapir/libexec/"
cp "$ROOT/NOTICE.md" "$STAGE/"
cp "$ROOT/docs/INSTALL.md" "$STAGE/README.md"

echo "==> sinov"
SMOKE=$(mktemp -d)
export GAPIR_STATE; GAPIR_STATE=$(native "$SMOKE/state")
GAPIR_IDLE=120 "$EXE" -o "$(native "$SMOKE/t.wav")" "Sinov, bir ikki uch. Salom dunyo!"
"$EXE" -m angry -o "$(native "$SMOKE/t2.wav")" "Ikkinchi so'rov."
"$EXE" --stop
size=$(wc -c < "$SMOKE/t.wav"); [[ $size -gt 20000 ]] || { echo "sinov audio juda kichik: $size" >&2; cat "$SMOKE/state/daemon.log" >&2; exit 1; }
"$EXE" --version
rm -rf "$SMOKE"; unset GAPIR_STATE
find "$STAGE" -name .DS_Store -delete
find "$STAGE" -name __pycache__ -path '*/libexec/*' -prune -exec rm -rf {} +

echo "==> arxiv"
if [[ $PLAT == windows-* ]]; then
  (cd "$BUILD/stage" && 7z a -tzip -mx=5 -bso0 -bsp0 "$(native "$DIST/$NAME.zip")" "$NAME")
else
  COPYFILE_DISABLE=1 tar -C "$BUILD/stage" -czf "$DIST/$NAME.tar.gz" "$NAME"
fi
ls -l "$DIST"
