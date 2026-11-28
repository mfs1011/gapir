# gapir — terminal uchun offline o'zbekcha TTS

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
- `gapir` (C, `gapir.c`): kichik klient, matnni socket orqali yuboradi va PCM'ni CoreAudio'ga oqim qilib beradi.
- `gapird.py`: fon daemoni, modelni xotirada ushlaydi (`~/.cache/gapir/gapir.sock`).
  Birinchi chaqiruvda o'zi ishga tushadi (~10 s), 1 soat ishlatilmasa o'zi to'xtaydi.
- Issiq holatda birinchi ovoz ~35 ms'da keladi; edge modeli real vaqtdan ~6x tez.

Muhit o'zgaruvchilari: `GAPIR_THREADS` (standart 1, eng tezi), `GAPIR_IDLE` (soniya, 0 = abadiy),
`GAPIR_PRELOAD` (edge|large), `GAPIR_MODELS`, `GAPIR_SOCK`, `GAPIR_HOME`.

## Qayta yig'ish
```bash
make && make install        # ~/.local/bin/gapir
```
Python paketlari faqat `~/gapiring-offline/wheels` dan o'rnatilgan; `gapiring` 0.1.2 da qolsin.

## Litsenziya
Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0

## Release
```bash
scripts/build-release.sh 0.1.0     # dist/: asosiy arxiv (python + edge), large model, SHA256SUMS
gh release create v0.1.0 dist/* --title "gapir 0.1.0" --notes-file docs/INSTALL.md
```
Foydalanuvchi uchun o'rnatish yo'riqnomasi: `docs/INSTALL.md`.
