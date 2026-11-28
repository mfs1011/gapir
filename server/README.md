# gapir-api (server)

HTTP API around the same Gapiring models, for apps that can't run gapir locally
(Telegram bots, Flutter, web). Deployed at https://tts.kamgapir.uz (Oracle `oracle2`).

```
POST /v1/tts   Authorization: Bearer <key>
{"text": "Salom", "voice": "f1|m1", "role": "...", "manner": "...", "seed": 0, "model": "edge"}
-> audio/wav (24 kHz mono 16-bit); headers X-Audio-Seconds, X-Synth-Seconds
GET /v1/roles  (key)   GET /health  (no key)
```

## Deploy (Ubuntu, x64 or arm64)
1. Unpack a release to `/opt/gapir` (its `python/` and `models/` are used; nothing else installed).
2. `useradd --system --no-create-home --shell /usr/sbin/nologin gapir`
3. `/opt/gapir-api/gapir-api.py` ← `server/gapir-api.py`
4. `/etc/gapir-api/keys` (root:gapir 640): one `<name> <key>` per line; re-read on change.
5. `gapir-api.service` → `/etc/systemd/system/`, `systemctl enable --now gapir-api`
6. `nginx.conf` → `/etc/nginx/sites-available/gapir-api` (certbot adds TLS), open 80/443 in
   iptables (`/etc/iptables/rules.v4`) and the OCI security list.

E2.1.Micro (1/8 OCPU, 1 GB): edge only, ~1x real time with GAPIR_THREADS=1 (2 threads is 3x
slower). Large needs ~1.5 GB RAM: move to an A1 instance when one is available.
