#!/bin/sh
# gapir installer for macOS (Apple Silicon) and Linux (x64, arm64). Needs the GitHub CLI
# logged in to an account with access to the (private) repo:
#
#   gh api -H "Accept: application/vnd.github.raw" repos/mfs1011/gapir/contents/install.sh | sh
#   ... | sh -s -- --large        also install the large model (1.1 GB)
#   ... | sh -s -- --uninstall    remove gapir
#
# Env: GAPIR_VERSION=v0.2.0 (default: latest release), GAPIR_PREFIX, GAPIR_BIN, GAPIR_REPO
set -eu

REPO=${GAPIR_REPO:-mfs1011/gapir}
MODELS_TAG=models-v1
PREFIX=${GAPIR_PREFIX:-$HOME/.local/share/gapir}
BIN=${GAPIR_BIN:-$HOME/.local/bin}
LARGE=0
UNINSTALL=0
for a in "$@"; do
  case $a in
    --large) LARGE=1 ;;
    --uninstall) UNINSTALL=1 ;;
    *) echo "gapir: noma'lum opsiya: $a (bor: --large, --uninstall)" >&2; exit 2 ;;
  esac
done

say() { printf '%s\n' "$*"; }
fail() { printf 'gapir: %s\n' "$*" >&2; exit 1; }
stop_daemon() { if [ -x "$PREFIX/bin/gapir" ]; then "$PREFIX/bin/gapir" --stop >/dev/null 2>&1 || true; fi; }

if [ "$UNINSTALL" = 1 ]; then
  stop_daemon
  rm -rf "$PREFIX" "${XDG_CACHE_HOME:-$HOME/.cache}/gapir"
  if [ -L "$BIN/gapir" ]; then rm -f "$BIN/gapir"; fi
  say "gapir o'chirildi"
  exit 0
fi

os=$(uname -s)
arch=$(uname -m)
case "$os-$arch" in
  Darwin-arm64) PLAT=macos-arm64 ;;
  Darwin-x86_64) fail "Intel Mac qo'llab-quvvatlanmaydi (onnxruntime Intel Mac uchun chiqmaydi). Apple Silicon (M1-M4) kerak." ;;
  Linux-x86_64 | Linux-amd64) PLAT=linux-x64 ;;
  Linux-aarch64 | Linux-arm64) PLAT=linux-arm64 ;;
  *) fail "bu tizim qo'llab-quvvatlanmaydi: $os $arch" ;;
esac
command -v gh >/dev/null 2>&1 || fail "GitHub CLI (gh) kerak: https://cli.github.com"
gh auth status >/dev/null 2>&1 || fail "avval GitHub'ga kiring: gh auth login"

sha256() {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1
  else shasum -a 256 "$1" | cut -d' ' -f1; fi
}
verify() {  # verify FILE SHA256SUMS
  name=$(basename "$1")
  want=$(awk -v f="$name" '$2 == f || $2 == "*" f {print $1}' "$2")
  [ -n "$want" ] || fail "$name uchun hash topilmadi"
  [ "$(sha256 "$1")" = "$want" ] || fail "$name buzilib yuklandi (sha256 mos emas), qaytadan urinib ko'ring"
}

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT INT TERM

say "==> gapir ($PLAT) yuklanmoqda..."
# shellcheck disable=SC2086  # empty GAPIR_VERSION means "latest"
gh release download ${GAPIR_VERSION:-} --repo "$REPO" --pattern "gapir-*-$PLAT.tar.gz" --pattern SHA256SUMS --dir "$TMP" ||
  fail "yuklab bo'lmadi. $REPO repoga kirish huquqingiz bormi?"
ARCHIVE=$(ls "$TMP"/gapir-*-"$PLAT".tar.gz | head -n 1)
verify "$ARCHIVE" "$TMP/SHA256SUMS"
tar -xzf "$ARCHIVE" -C "$TMP"
SRC=$(ls -d "$TMP"/gapir-*-"$PLAT" | head -n 1)/gapir

say "==> $PREFIX ga o'rnatilmoqda"
stop_daemon
mkdir -p "$(dirname "$PREFIX")" "$BIN"
rm -rf "$PREFIX.new" "$PREFIX.old"
cp -R "$SRC" "$PREFIX.new"
if [ -d "$PREFIX/models/large" ]; then mv "$PREFIX/models/large" "$PREFIX.new/models/large"; fi
if [ -d "$PREFIX" ]; then mv "$PREFIX" "$PREFIX.old"; fi
mv "$PREFIX.new" "$PREFIX"
rm -rf "$PREFIX.old"

if [ "$LARGE" = 1 ] && [ ! -d "$PREFIX/models/large" ]; then
  say "==> large model yuklanmoqda (1.1 GB)..."
  mkdir -p "$TMP/m"
  gh release download "$MODELS_TAG" --repo "$REPO" --pattern gapir-model-large.tar.gz --pattern SHA256SUMS --dir "$TMP/m" ||
    fail "large modelni yuklab bo'lmadi"
  verify "$TMP/m/gapir-model-large.tar.gz" "$TMP/m/SHA256SUMS"
  tar -xzf "$TMP/m/gapir-model-large.tar.gz" -C "$PREFIX"
fi

if [ "$os" = Darwin ]; then xattr -dr com.apple.quarantine "$PREFIX" 2>/dev/null || true; fi
ln -sf "$PREFIX/bin/gapir" "$BIN/gapir"

say "==> $("$BIN/gapir" --version) o'rnatildi"
if [ -d "$PREFIX/models/large" ]; then say "    modellar: edge, large"; else say "    modellar: edge  (large uchun: ... | sh -s -- --large)"; fi

case ":$PATH:" in
  *":$BIN:"*) say "Sinab ko'ring:  gapir \"Assalomu alaykum\"" ;;
  *)
    case $(basename "${SHELL:-sh}") in
      zsh) rc="$HOME/.zshrc" ;;
      bash) if [ "$os" = Darwin ]; then rc="$HOME/.bash_profile"; else rc="$HOME/.bashrc"; fi ;;
      *) rc="$HOME/.profile" ;;
    esac
    if ! grep -qs '# gapir PATH' "$rc"; then
      printf '\nexport PATH="%s:$PATH"  # gapir PATH\n' "$BIN" >> "$rc"
    fi
    say "PATH'ga qo'shildi ($rc). Yangi terminal oching, keyin:  gapir \"Assalomu alaykum\""
    ;;
esac
