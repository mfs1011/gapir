#!/bin/bash
# gapir installer. Run from the unpacked release folder:
#   ./install.sh               install (or upgrade)
#   ./install.sh --uninstall   remove
# If gapir-model-large.tar.gz sits next to this folder (or in it), the large model is installed too.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
PREFIX=${GAPIR_PREFIX:-$HOME/.local/share/gapir}
BIN=${GAPIR_BIN:-$HOME/.local/bin}

stop_daemon() { [[ -x "$PREFIX/bin/gapir" ]] && "$PREFIX/bin/gapir" --stop >/dev/null 2>&1 || true; }

if [[ ${1:-} == "--uninstall" ]]; then
  stop_daemon
  rm -rf "$PREFIX" "$HOME/.cache/gapir"
  [[ -L "$BIN/gapir" ]] && rm "$BIN/gapir"
  echo "gapir o'chirildi"
  exit 0
fi

[[ $(uname -sm) == "Darwin arm64" ]] || { echo "gapir faqat Apple Silicon (M1/M2/M3/M4) Mac uchun" >&2; exit 1; }
[[ -d "$HERE/gapir/python" ]] || { echo "install.sh ni ochilgan release papkasidan ishga tushiring" >&2; exit 1; }

echo "==> $PREFIX ga o'rnatilmoqda"
stop_daemon
mkdir -p "$(dirname "$PREFIX")" "$BIN"
rm -rf "$PREFIX.new"
cp -R "$HERE/gapir" "$PREFIX.new"
if [[ -d "$PREFIX/models/large" ]]; then          # keep an already installed large model
  mv "$PREFIX/models/large" "$PREFIX.new/models/large"
fi
rm -rf "$PREFIX.old"
[[ -d "$PREFIX" ]] && mv "$PREFIX" "$PREFIX.old"
mv "$PREFIX.new" "$PREFIX"
rm -rf "$PREFIX.old"

for f in "$HERE/gapir-model-large.tar.gz" "$HERE/../gapir-model-large.tar.gz"; do
  if [[ -f "$f" ]]; then
    echo "==> large model o'rnatilmoqda (1.2 GB)"
    tar -xzf "$f" -C "$PREFIX"
    break
  fi
done

xattr -dr com.apple.quarantine "$PREFIX" 2>/dev/null || true
ln -sf "$PREFIX/bin/gapir" "$BIN/gapir"

echo "==> $("$BIN/gapir" --version) o'rnatildi"
[[ -d "$PREFIX/models/large" ]] && echo "    modellar: edge, large" || echo "    modellar: edge"
case ":$PATH:" in
  *":$BIN:"*) echo "Sinab ko'ring:  gapir \"Assalomu alaykum\"" ;;
  *) echo "DIQQAT: $BIN PATH'da yo'q. ~/.zshrc ga qo'shing:"
     echo "  export PATH=\"$BIN:\$PATH\"" ;;
esac
