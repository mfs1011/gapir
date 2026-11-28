#!/bin/bash
# Build gapir release archives (macOS arm64):
#   dist/gapir-<ver>-macos-arm64.tar.gz   client + daemon + standalone Python + edge model
#   dist/gapir-model-large.tar.gz         optional large model
#   dist/SHA256SUMS
# Usage: scripts/build-release.sh 0.1.0
set -euo pipefail

VERSION=${1:?versiya kerak, masalan: scripts/build-release.sh 0.1.0}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OFFLINE=${GAPIR_OFFLINE:-$HOME/gapiring-offline}   # wheels/, requirements.lock, models/

# Pinned standalone CPython (astral-sh/python-build-standalone); wheels are cp313 arm64.
PY_RELEASE=20261110
PY_VERSION=3.13.18
PY_TARBALL="cpython-${PY_VERSION}+${PY_RELEASE}-aarch64-apple-darwin-install_only_stripped.tar.gz"
PY_URL="https://github.com/astral-sh/python-build-standalone/releases/download/${PY_RELEASE}"

NAME="gapir-${VERSION}-macos-arm64"
BUILD="$ROOT/build"
STAGE="$BUILD/stage/$NAME"
DIST="$ROOT/dist"
CACHE="$BUILD/cache"

[[ $(uname -sm) == "Darwin arm64" ]] || { echo "faqat macOS arm64 da yig'iladi" >&2; exit 1; }
for p in wheels requirements.lock models/edge models/large; do
  [[ -e "$OFFLINE/$p" ]] || { echo "$OFFLINE/$p yo'q" >&2; exit 1; }
done

rm -rf "$BUILD/stage" "$DIST"
mkdir -p "$STAGE/gapir"/{bin,libexec,models} "$DIST" "$CACHE"

echo "==> Python $PY_VERSION"
if [[ ! -f "$CACHE/$PY_TARBALL" ]]; then
  curl -fL --retry 3 -o "$CACHE/$PY_TARBALL.part" "$PY_URL/${PY_TARBALL//+/%2B}"
  curl -fsSL --retry 3 -o "$CACHE/SHA256SUMS-$PY_RELEASE" "$PY_URL/SHA256SUMS"
  want=$(awk -v f="$PY_TARBALL" '$2 == f {print $1}' "$CACHE/SHA256SUMS-$PY_RELEASE")
  have=$(shasum -a 256 "$CACHE/$PY_TARBALL.part" | awk '{print $1}')
  [[ -n "$want" && "$want" == "$have" ]] || { echo "Python sha256 mos emas: $have != $want" >&2; exit 1; }
  mv "$CACHE/$PY_TARBALL.part" "$CACHE/$PY_TARBALL"
fi
tar -xzf "$CACHE/$PY_TARBALL" -C "$STAGE/gapir"          # -> gapir/python/

echo "==> Python paketlari (faqat lokal wheels'dan)"
PY="$STAGE/gapir/python/bin/python3"
"$PY" -m pip install --quiet --no-index --find-links "$OFFLINE/wheels" -r "$OFFLINE/requirements.lock"
"$PY" -m pip uninstall --quiet -y pip
rm -rf "$STAGE/gapir/python/lib/python3.13/ensurepip" "$STAGE/gapir/python/lib/python3.13/idlelib" \
       "$STAGE/gapir/python/lib/python3.13/tkinter" "$STAGE/gapir/python/lib/python3.13/turtledemo"
"$PY" -I -c 'import os; os.environ["HF_HUB_OFFLINE"]="1"; import gapiring, onnxruntime, numpy; print("   gapiring", gapiring.__version__ if hasattr(gapiring, "__version__") else "ok")'

echo "==> klient"
cc -O2 -Wall -Wextra -DGAPIR_VERSION="\"$VERSION\"" -o "$STAGE/gapir/bin/gapir" "$ROOT/gapir.c" -framework AudioToolbox
codesign -s - -f "$STAGE/gapir/bin/gapir" 2>/dev/null
cp "$ROOT/gapird.py" "$STAGE/gapir/libexec/"
cp -R "$OFFLINE/models/edge" "$STAGE/gapir/models/"
cp "$ROOT/install.sh" "$ROOT/NOTICE.md" "$STAGE/"
cp "$ROOT/docs/INSTALL.md" "$STAGE/README.md"

echo "==> sinov"
SMOKE=$(mktemp -d /tmp/gapir-smoke.XXXX)
GAPIR_SOCK="$SMOKE/s.sock" GAPIR_IDLE=60 "$STAGE/gapir/bin/gapir" -o "$SMOKE/t.wav" "Sinov, bir ikki uch."
GAPIR_SOCK="$SMOKE/s.sock" "$STAGE/gapir/bin/gapir" --stop >/dev/null
[[ $(stat -f %z "$SMOKE/t.wav") -gt 10000 ]] || { echo "sinov audio bo'sh" >&2; exit 1; }
rm -rf "$SMOKE"
find "$STAGE" -name .DS_Store -delete

echo "==> arxivlar"
COPYFILE_DISABLE=1 tar -C "$BUILD/stage" -czf "$DIST/$NAME.tar.gz" "$NAME"
COPYFILE_DISABLE=1 tar -C "$OFFLINE" -czf "$DIST/gapir-model-large.tar.gz" models/large
(cd "$DIST" && shasum -a 256 *.tar.gz > SHA256SUMS)
ls -lh "$DIST"
