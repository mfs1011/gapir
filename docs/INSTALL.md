# gapir — offline o'zbekcha TTS (terminal uchun)

Internetsiz ishlaydi, API kalit kerak emas. Faqat Apple Silicon Mac (M1/M2/M3/M4).

## O'rnatish

```bash
# private repo: avval `gh auth login`
gh release download --repo mfs1011/gapir --pattern 'gapir-*-macos-arm64.tar.gz'
# large model ham kerak bo'lsa (1.2 GB):
gh release download --repo mfs1011/gapir --pattern 'gapir-model-large.tar.gz'

tar -xzf gapir-*-macos-arm64.tar.gz
./gapir-*-macos-arm64/install.sh
```

O'rnatiladigan joylar: `~/.local/share/gapir` va `~/.local/bin/gapir`. O'chirish: `./install.sh --uninstall`.

## Ishlatish

```bash
gapir "Assalomu alaykum!"                  # darhol ovoz chiqaradi
gapir -v m1 -m calm "Xotirjam erkak ovoz"
gapir "Jahlim chiqdi" -m angry
echo "Uzun matn..." | gapir
gapir -o javob.wav "Faylga yozish"         # chalish: afplay javob.wav
gapir -L "Sifatli ovoz"                    # large model (o'rnatilgan bo'lsa)
gapir -l                                   # rol va ohanglar
gapir -h                                   # yordam
```

Birinchi chaqiruvda model ~10 s yuklanadi. Keyin fonda turadi va javob ~35 ms'da keladi.
1 soat ishlatilmasa o'zi o'chadi. `gapir --status`, `gapir --stop` bilan boshqariladi.

## Litsenziya
Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0. Batafsil: `NOTICE.md`.
