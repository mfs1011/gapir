# gapir — offline o'zbekcha TTS (terminal uchun)

Internetsiz ishlaydi, API kalit kerak emas. Model bilan birga o'rnatiladi.

| Tizim | Holat |
|---|---|
| Windows 10/11 (x64) | ✅ |
| macOS, Apple Silicon (M1–M4) | ✅ |
| Linux x64 va arm64 (Ubuntu 20.04+, Debian 10+, Oracle/RHEL 8+) | ✅ |
| Intel Mac | ❌ (onnxruntime chiqmaydi) |

## O'rnatish (bitta buyruq)

**macOS / Linux** (terminal):
```bash
curl -fsSL https://raw.githubusercontent.com/mfs1011/gapir/main/install.sh | sh
```

**Windows** (PowerShell):
```powershell
irm https://raw.githubusercontent.com/mfs1011/gapir/main/install.ps1 | iex
```

Boshqa hech narsa kerak emas: GitHub hisobi ham, `gh` ham shart emas.

Yangilash: `gapir --update` (yoki o'rnatish buyrug'ini qayta ishga tushiring). Eng oxirgi versiya o'rnatilgan bo'lsa, hech narsa yuklanmaydi.

**Large model** (sifatliroq, +1.1 GB):
- Windows: `$env:GAPIR_LARGE=1` ni yozing, keyin o'rnatish buyrug'ini qayta bering
- macOS/Linux: `... | sh -s -- --large`

**O'chirish:**
- Windows: `$env:GAPIR_UNINSTALL=1` ni yozing, keyin o'rnatish buyrug'ini qayta bering
- macOS/Linux: `... | sh -s -- --uninstall`

## Ishlatish

```bash
gapir "Assalomu alaykum!"                  # darhol ovoz chiqaradi
gapir -v m1 -m calm "Xotirjam erkak ovoz"
gapir "Jahlim chiqdi" -m angry
gapir -o javob.wav "Faylga yozish"
gapir -L "Sifatli ovoz"                    # large model (o'rnatilgan bo'lsa)
gapir -l                                   # rol va ohanglar
gapir -h                                   # yordam
gapir --update                             # yangilash
```

Birinchi chaqiruvda model bir necha soniya yuklanadi. Keyin fonda turadi va javob deyarli darhol keladi.
1 soat ishlatilmasa o'zi o'chadi. `gapir --status`, `gapir --stop` bilan boshqariladi.

## Litsenziya
Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
(https://huggingface.co/kyutai/pocket-tts), CC BY 4.0. Batafsil: `NOTICE.md`.
