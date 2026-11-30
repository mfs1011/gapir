# gapir — terminal uchun offline o'zbekcha TTS

## O'rnatish
```bash
# macOS (Apple Silicon) / Linux
curl -fsSL https://raw.githubusercontent.com/mfs1011/gapir/main/install.sh | sh
```
```powershell
# Windows (PowerShell)
irm https://raw.githubusercontent.com/mfs1011/gapir/main/install.ps1 | iex
```
Bu oddiy (edge) model bilan o'rnatadi: tez, kichik (~100 MB).

### Large model (sifatliroq, +1.1 GB)
Xohlagan paytda keyin qo'shiladi: o'sha buyruqning oxiriga `--large` yozing.
```bash
curl -fsSL https://raw.githubusercontent.com/mfs1011/gapir/main/install.sh | sh -s -- --large
```
```powershell
$env:GAPIR_LARGE=1; irm https://raw.githubusercontent.com/mfs1011/gapir/main/install.ps1 | iex
```
gapir qaytadan yuklanmaydi, faqat model qo'shiladi; oxirida `modellar: edge, large` chiqadi.
Ishlatish: `gapir -L "Matn"`. Large ~1.5 GB RAM oladi va sekinroq: ovoz yozish, audiokitob kabi
sifat muhim ishlar uchun. Boshidanoq ikkalasini o'rnatish ham mumkin (birinchi buyruqning o'zi `--large` bilan).

Yangilash: `gapir --update` (large saqlanib qoladi). Batafsil: [docs/INSTALL.md](docs/INSTALL.md).

## Ishlatish

```bash
gapir "Assalomu alaykum!"                      # darhol ovoz chiqaradi
gapir -v m1 -r operator -m calm "Matn"          # erkak ovoz, operator, xotirjam
echo "Uzun matn..." | gapir                     # stdin
gapir -o salom.wav "Salom"                      # faylga (16-bit, 24 kHz)
gapir -L "Sifatli ovoz"                         # large model
gapir "Jahlim chiqdi" -m angry                  # opsiya istalgan joyda; rol ohangdan topiladi
gapir --voice=m1 --manner=warm "Matn"           # uzun shakllar ham bor
gapir -l                                        # barcha rol va ohanglar
gapir --status | --stop | -h
```

## Qanday ishlaydi
- `gapir` (C, `gapir.c`): kichik klient, matnni 127.0.0.1 orqali yuboradi va PCM'ni miniaudio bilan chaladi (Windows/Linux/macOS).
- `gapird.py`: fon daemoni, modelni xotirada ushlaydi; port va token `~/.cache/gapir/daemon.port` (Windows: `%LOCALAPPDATA%\\gapir`).
  Birinchi chaqiruvda o'zi ishga tushadi (~10 s), 1 soat ishlatilmasa o'zi to'xtaydi.
- Issiq holatda birinchi ovoz ~35 ms'da keladi; edge modeli real vaqtdan ~6x tez.

Muhit o'zgaruvchilari: `GAPIR_THREADS` (standart 1, eng tezi), `GAPIR_IDLE` (soniya, 0 = abadiy),
`GAPIR_PRELOAD` (edge|large), `GAPIR_MODELS`, `GAPIR_STATE`, `GAPIR_HOME`.

## Qayta yig'ish
```bash
make && make install        # ~/.local/bin/gapir
```
Python paketlari faqat `~/gapiring-offline/wheels` dan o'rnatilgan; `gapiring` 0.1.2 da qolsin.

## Litsenziya
Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0

## Release
Tag push qilinsa GitHub Actions har bir OS'ni o'z mashinasida yig'adi, sinaydi va release chiqaradi:
```bash
git tag v0.2.0 && git push origin v0.2.0
```
Release'siz sinov: `gh workflow run release.yml`. Lokal yig'ish (masalan, Mac):
```bash
GAPIR_MODELS_DIR=~/gapiring-offline/models GAPIR_WHEELS=~/gapiring-offline/wheels \
  scripts/build-release.sh 0.2.0 macos-arm64
```
- Modellar `models-v1` release'ida (edge, large). Python paketlari `locks/<plat>.txt` da hash bilan qotirilgan.
- Foydalanuvchi uchun o'rnatish: `docs/INSTALL.md` (`install.sh`, `install.ps1`).
