// gapir: tiny cross-platform client for gapird (offline Uzbek TTS, Gapiring v1).
// Sends text to the warm daemon over 127.0.0.1 and streams the float32 PCM it returns
// to the speakers (miniaudio) or to a 16-bit WAV file. Windows, Linux, macOS.
//
// Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
// (https://huggingface.co/kyutai/pocket-tts), CC BY 4.0
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#define MA_NO_RUNTIME_LINKING  // link the frameworks directly
#endif
#include <errno.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#include "vendor/miniaudio.h"

#ifndef GAPIR_VERSION
#define GAPIR_VERSION "dev"
#endif
#ifndef GAPIR_REPO
#define GAPIR_REPO "mfs1011/gapir"  // private GitHub repo that holds releases and installers
#endif
#define RATE 24000
#define PREBUF_FRAMES (RATE / 8)  // 125 ms before playback starts
#define START_TIMEOUT_S 120       // first start on Windows can be slow (antivirus scans python)

#ifdef _WIN32
typedef SOCKET sock_t;
#define BAD_SOCK INVALID_SOCKET
#define sock_close closesocket
#define SHUT_WR SD_SEND
#define SEP "\\"
static void sleep_ms(int ms) { Sleep((DWORD)ms); }
#else
typedef int sock_t;
#define BAD_SOCK (-1)
#define sock_close close
#define SEP "/"
static void sleep_ms(int ms) {
    struct timespec ts = {ms / 1000, (long)(ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}
#endif

static char base_dir[2048], state_dir[2048], port_file[2100], log_file[2100], token[80];
static int use_color = 1;  // cleared on Windows consoles without VT support

static void die(const char *fmt, const char *arg) {
    fprintf(stderr, "gapir: ");
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    exit(1);
}

// ---------- platform helpers ----------
#ifdef _WIN32
static wchar_t *W(const char *s) {  // UTF-8 -> UTF-16 (malloc'd)
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)n * sizeof *w);
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static char *U(const wchar_t *w) {  // UTF-16 -> UTF-8 (malloc'd)
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    return s;
}
#endif

static FILE *fopen_u8(const char *path, const char *mode) {
#ifdef _WIN32
    wchar_t *wp = W(path), *wm = W(mode);
    FILE *f = _wfopen(wp, wm);
    free(wp), free(wm);
    return f;
#else
    return fopen(path, mode);
#endif
}

static int exists(const char *p) {
#ifdef _WIN32
    wchar_t *w = W(p);
    DWORD a = GetFileAttributesW(w);
    free(w);
    return a != INVALID_FILE_ATTRIBUTES;
#else
    return access(p, F_OK) == 0;
#endif
}

static void remove_u8(const char *p) {
#ifdef _WIN32
    wchar_t *w = W(p);
    _wremove(w);
    free(w);
#else
    remove(p);
#endif
}

// Directory holding the real executable; a trailing "bin" component is dropped.
static void find_base_dir(void) {
    const char *env = getenv("GAPIR_HOME");
    if (env) {
        snprintf(base_dir, sizeof base_dir, "%s", env);
        return;
    }
#ifdef _WIN32
    wchar_t wexe[4096];
    DWORD n = GetModuleFileNameW(NULL, wexe, 4096);
    if (!n || n >= 4096) die("%s", "o'z joyimni topa olmadim");
    char *exe = U(wexe);
    snprintf(base_dir, sizeof base_dir, "%s", exe);
    free(exe);
#elif defined(__APPLE__)
    char exe[PATH_MAX];
    uint32_t sz = sizeof exe;
    if (_NSGetExecutablePath(exe, &sz) != 0 || !realpath(exe, base_dir)) die("%s", "o'z joyimni topa olmadim");
#else
    ssize_t n = readlink("/proc/self/exe", base_dir, sizeof base_dir - 1);
    if (n <= 0) die("%s", "o'z joyimni topa olmadim");
    base_dir[n] = 0;
#endif
    char *s = strrchr(base_dir, SEP[0]);
    if (s) *s = 0;  // drop the file name
    size_t l = strlen(base_dir);
    if (l >= 4 && !strcmp(base_dir + l - 4, SEP "bin")) base_dir[l - 4] = 0;
}

static void find_state_dir(void) {
    const char *env = getenv("GAPIR_STATE");
    if (env) snprintf(state_dir, sizeof state_dir, "%s", env);
    else {
#ifdef _WIN32
        const wchar_t *la = _wgetenv(L"LOCALAPPDATA");
        if (!la) die("%s", "LOCALAPPDATA yo'q");
        char *s = U(la);
        snprintf(state_dir, sizeof state_dir, "%s\\gapir", s);
        free(s);
#else
        const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
        if (x && *x) snprintf(state_dir, sizeof state_dir, "%s/gapir", x);
        else if (h) snprintf(state_dir, sizeof state_dir, "%s/.cache/gapir", h);
        else die("%s", "HOME yo'q");
#endif
    }
    snprintf(port_file, sizeof port_file, "%s" SEP "daemon.port", state_dir);
    snprintf(log_file, sizeof log_file, "%s" SEP "daemon.log", state_dir);
}

// ---------- daemon connection ----------
static sock_t try_connect(void) {
    FILE *f = fopen_u8(port_file, "r");
    if (!f) return BAD_SOCK;
    int port = 0;
    int ok = fscanf(f, "%d %79s", &port, token) == 2;
    fclose(f);
    if (!ok || port <= 0 || port > 65535) return BAD_SOCK;
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == BAD_SOCK) return BAD_SOCK;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0) {
        sock_close(s);
        return BAD_SOCK;
    }
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
    return s;
}

static void send_all(sock_t s, const void *p, size_t n) {
    while (n) {
        int w = (int)send(s, (const char *)p, (int)(n > 1 << 20 ? 1 << 20 : n), 0);
        if (w <= 0) {
#ifndef _WIN32
            if (w < 0 && errno == EINTR) continue;
#endif
            die("%s", "daemon bilan aloqa uzildi");
        }
        p = (const char *)p + w, n -= (size_t)w;
    }
}

static long recv_some(sock_t s, char *p, size_t n) {
    for (;;) {
        long r = (long)recv(s, p, (int)n, 0);
#ifndef _WIN32
        if (r < 0 && errno == EINTR) continue;
#endif
        return r;
    }
}

// Install layout: <base>/bin/gapir, <base>/libexec/gapird.py, <base>/python/..., <base>/models
// Dev layout:     <base>/gapir,     <base>/gapird.py,         <base>/.venv/bin/python
static void start_daemon(void) {
    char py[2200], script[2200];
#ifdef _WIN32
    snprintf(py, sizeof py, "%s\\python\\pythonw.exe", base_dir);
    if (!exists(py)) snprintf(py, sizeof py, "%s\\.venv\\Scripts\\pythonw.exe", base_dir);
#else
    snprintf(py, sizeof py, "%s/python/bin/python3", base_dir);
    if (!exists(py)) snprintf(py, sizeof py, "%s/.venv/bin/python", base_dir);
#endif
    snprintf(script, sizeof script, "%s" SEP "libexec" SEP "gapird.py", base_dir);
    if (!exists(script)) snprintf(script, sizeof script, "%s" SEP "gapird.py", base_dir);
    if (!exists(py) || !exists(script)) die("o'rnatish buzilgan: %s ichida python yoki gapird.py yo'q", base_dir);

#ifdef _WIN32
    wchar_t *wpy = W(py), *wscript = W(script);
    size_t len = wcslen(wpy) + wcslen(wscript) + 16;
    wchar_t *cmd = malloc(len * sizeof *cmd);
    wcscpy(cmd, L"\""), wcscat(cmd, wpy), wcscat(cmd, L"\" -I \""), wcscat(cmd, wscript), wcscat(cmd, L"\"");
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP | CREATE_NO_WINDOW;
    // Leave the console's job object if allowed, so closing the terminal keeps the daemon.
    if (!CreateProcessW(wpy, cmd, NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, NULL, &si, &pi) &&
        !CreateProcessW(wpy, cmd, NULL, NULL, FALSE, flags, NULL, NULL, &si, &pi))
        die("%s", "daemonni ishga tushirib bo'lmadi");
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    free(wpy), free(wscript), free(cmd);
#else
    pid_t pid = fork();
    if (pid < 0) die("fork: %s", strerror(errno));
    if (pid == 0) {
        setsid();
        if (fork() != 0) _exit(0);  // double fork: fully detached
        int n = open("/dev/null", O_RDWR);
        dup2(n, 0), dup2(n, 1), dup2(n, 2);
        execl(py, py, "-I", script, (char *)NULL);
        _exit(127);
    }
    waitpid(pid, NULL, 0);
#endif
}

static sock_t connect_or_start(void) {
    sock_t s = try_connect();
    if (s != BAD_SOCK) return s;
    remove_u8(port_file);  // stale file from a crashed daemon
    int tty = isatty(fileno(stderr));
    if (tty) fprintf(stderr, "gapir: model yuklanmoqda...\r");
    start_daemon();
    for (int i = 0; i < START_TIMEOUT_S * 10; i++) {
        sleep_ms(100);
        if ((s = try_connect()) != BAD_SOCK) {
            if (tty) fprintf(stderr, "                          \r");
            return s;
        }
    }
    die("daemon ishga tushmadi, logni qarang: %s", log_file);
    return BAD_SOCK;
}

static int daemon_ctl(const char *cmd) {  // "ping" or "stop"
    int stop = !strcmp(cmd, "stop");
    sock_t s = try_connect();
    if (s == BAD_SOCK) {
        puts("daemon ishlamayapti");
        return stop ? 0 : 1;
    }
    char head[200];
    int hl = snprintf(head, sizeof head, "token=%s\ncmd=%s\n\n", token, cmd);
    send_all(s, head, (size_t)hl);
    shutdown(s, SHUT_WR);
    char st = 1;
    long r = recv_some(s, &st, 1);
    sock_close(s);
    if (r != 1 || st != 0) {
        puts("daemon javob bermadi");
        return 1;
    }
    puts(stop ? "daemon to'xtatildi" : "daemon ishlayapti");
    return 0;
}

// gapir --update: run the repo's installer for this OS against the current install folder.
// The installer stops the daemon, skips the download when already up to date, keeps models/large.
static int self_update(void) {
    char py[2200];
    snprintf(py, sizeof py, "%s" SEP "python", base_dir);
    if (!exists(py)) die("bu dev nusxa (%s): yangilash uchun git pull && make", base_dir);
    const char *repo = getenv("GAPIR_REPO") ? getenv("GAPIR_REPO") : GAPIR_REPO;
#ifdef _WIN32
    wchar_t *wbase = W(base_dir), *wrepo = W(repo);
    SetEnvironmentVariableW(L"GAPIR_PREFIX", wbase);
    SetEnvironmentVariableW(L"GAPIR_REPO", wrepo);
    // gh output is captured first, so a failed download is not piped into iex as an empty script.
    wchar_t cmd[] =
        L"powershell.exe -NoProfile -ExecutionPolicy Bypass -Command \""
        L"$s = gh api -H 'Accept: application/vnd.github.raw' \\\"repos/$env:GAPIR_REPO/contents/install.ps1\\\"; "
        L"if ($LASTEXITCODE -ne 0) { Write-Host 'gapir: o''rnatuvchini yuklab bo''lmadi (gh auth login?)'; exit 1 }; "
        L"$s | Out-String | iex\"";
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        die("%s", "powershell ishga tushmadi");
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread), CloseHandle(pi.hProcess);
    free(wbase), free(wrepo);
    return (int)code;
#else
    setenv("GAPIR_PREFIX", base_dir, 1);
    setenv("GAPIR_REPO", repo, 1);
    execlp("sh", "sh", "-c",
           "s=$(gh api -H 'Accept: application/vnd.github.raw' \"repos/$GAPIR_REPO/contents/install.sh\") || "
           "{ echo \"gapir: o'rnatuvchini yuklab bo'lmadi (gh o'rnatilganmi? gh auth login?)\" >&2; exit 1; }; "
           "printf '%s\\n' \"$s\" | sh",
           (char *)NULL);
    die("%s", "sh ishga tushmadi");
    return 1;
#endif
}

// ---------- playback (miniaudio) ----------
static ma_device dev;
static ma_mutex mtx;
static float *pcm;
static size_t pcm_len, pcm_cap, pcm_pos;
static int dev_started;

static void data_cb(ma_device *d, void *out, const void *in, ma_uint32 frames) {
    (void)d, (void)in;
    float *o = out;
    ma_mutex_lock(&mtx);
    size_t n = pcm_len - pcm_pos;
    if (n > frames) n = frames;
    if (n) memcpy(o, pcm + pcm_pos, n * sizeof *o);
    pcm_pos += n;
    ma_mutex_unlock(&mtx);
    if (n < frames) memset(o + n, 0, (frames - n) * sizeof *o);  // underrun: silence
}

static void play_init(void) {
    ma_device_config c = ma_device_config_init(ma_device_type_playback);
    c.playback.format = ma_format_f32;
    c.playback.channels = 1;
    c.sampleRate = RATE;  // miniaudio resamples to the device rate
    c.dataCallback = data_cb;
    if (ma_device_init(NULL, &c, &dev) != MA_SUCCESS)
        die("%s", "audio qurilma ochilmadi (karnay ulanganmi?). Faylga yozish: gapir -o ovoz.wav \"matn\"");
    ma_mutex_init(&mtx);
}

static void play_push(const float *f, size_t frames) {
    ma_mutex_lock(&mtx);
    if (pcm_pos && pcm_pos == pcm_len) pcm_pos = pcm_len = 0;  // everything played: reuse the buffer
    if (pcm_len + frames > pcm_cap) {
        size_t cap = pcm_cap ? pcm_cap : RATE * 4;
        while (cap < pcm_len + frames) cap *= 2;
        float *p = realloc(pcm, cap * sizeof *p);
        if (!p) die("%s", "xotira yetmadi");
        pcm = p, pcm_cap = cap;
    }
    memcpy(pcm + pcm_len, f, frames * sizeof *f);
    pcm_len += frames;
    ma_mutex_unlock(&mtx);
}

static size_t play_buffered(void) {
    ma_mutex_lock(&mtx);
    size_t n = pcm_len - pcm_pos;
    ma_mutex_unlock(&mtx);
    return n;
}

static void play_start(void) {
    if (!dev_started && ma_device_start(&dev) == MA_SUCCESS) dev_started = 1;
}

static void play_finish(void) {
    play_start();
    if (dev_started) {
        while (play_buffered()) sleep_ms(10);
        // let the device's own buffer drain too
        ma_uint32 sr = dev.playback.internalSampleRate ? dev.playback.internalSampleRate : RATE;
        int ms = (int)((uint64_t)dev.playback.internalPeriodSizeInFrames * dev.playback.internalPeriods * 1000 / sr);
        sleep_ms(ms + 40);
    }
    ma_device_uninit(&dev);
}

// ---------- WAV output ----------
static void put16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)v, p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24);
}

static void wav_header(FILE *f, uint32_t samples) {
    unsigned char h[44];
    memcpy(h, "RIFF", 4), put32(h + 4, 36 + samples * 2), memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16), put16(h + 20, 1), put16(h + 22, 1), put32(h + 24, RATE);
    put32(h + 28, RATE * 2), put16(h + 32, 2), put16(h + 34, 16);
    memcpy(h + 36, "data", 4), put32(h + 40, samples * 2);
    fseek(f, 0, SEEK_SET);
    if (fwrite(h, 1, 44, f) != 44) die("%s", "faylga yozib bo'lmadi");
}

// ---------- roles and manners ----------
static const char *ROLES[][16] = {
    {"assistant", "neutral", "warm", "cheerful", "empathetic", "calm", "dictation", "soothing", NULL},
    {"operator", "neutral", "warm", "cheerful", "empathetic", "calm", "dictation", "persuasive", "brisk", NULL},
    {"emotional", "angry", "upset", "irritated", "worried", "tired", "sceptical", "confused", "hurried",
     "joking", "grateful", "curious", "friendly", "calm", "elderly", NULL},
};
#define NROLES 3

static int role_index(const char *r) {
    for (int k = 0; k < NROLES; k++)
        if (!strcmp(ROLES[k][0], r)) return k;
    return -1;
}

static int has_manner(int k, const char *m) {
    for (int j = 1; ROLES[k][j]; j++)
        if (!strcmp(ROLES[k][j], m)) return 1;
    return 0;
}

static const char *DESC[][2] = {
    // roles
    {"assistant", "ovozli yordamchi, bot"},
    {"operator", "call-markaz operatori"},
    {"emotional", "his-hayajonli ovoz: mijoz, personaj"},
    // manners
    {"neutral", "oddiy, betaraf"},
    {"warm", "iliq, samimiy"},
    {"cheerful", "quvnoq, xushchaqchaq"},
    {"empathetic", "hamdard, tushunib gapiradi"},
    {"calm", "xotirjam, sokin"},
    {"dictation", "aniq va sekin, diktovka kabi"},
    {"soothing", "tinchlantiruvchi, mayin"},
    {"persuasive", "ishontiruvchi"},
    {"brisk", "tez, ishchan"},
    {"angry", "jahldor"},
    {"upset", "xafa, ranjigan"},
    {"irritated", "asabiy, achchiqlangan"},
    {"worried", "xavotirli"},
    {"tired", "charchagan"},
    {"sceptical", "shubhali, ishonmaydi"},
    {"confused", "sarosimada, tushunmagan"},
    {"hurried", "shoshayotgan"},
    {"joking", "hazilkash"},
    {"grateful", "minnatdor"},
    {"curious", "qiziquvchan"},
    {"friendly", "do'stona"},
    {"elderly", "keksa odam ovozi"},
};

static const char *desc(const char *name) {
    for (size_t k = 0; k < sizeof DESC / sizeof *DESC; k++)
        if (!strcmp(DESC[k][0], name)) return DESC[k][1];
    return "";
}

// only < 0: every role; otherwise just that role
static void list_roles(FILE *f, int only) {
    int tty = use_color && isatty(fileno(f));
    const char *b = tty ? "\033[1m" : "", *d = tty ? "\033[2m" : "", *r = tty ? "\033[0m" : "";
    for (int k = 0; k < NROLES; k++) {
        if (only >= 0 && k != only) continue;
        fprintf(f, "%s-r %s%s  %s%s%s%s\n", b, ROLES[k][0], r, d, desc(ROLES[k][0]),
                k == 0 ? " (standart)" : "", r);
        for (int j = 1; ROLES[k][j]; j++)
            fprintf(f, "    -m %-12s %s%s\n", ROLES[k][j], desc(ROLES[k][j]),
                    k == 0 && j == 1 ? " (standart)" : "");
        if (only < 0 && k + 1 < NROLES) fputc('\n', f);
    }
    if (only < 0)
        fprintf(f, "\n%sRol berilmasa, ohangga qarab o'zi tanlanadi: gapir -m angry \"Matn\"%s\n", d, r);
}

static void usage(void) {
    fputs(
        "gapir - offline o'zbekcha TTS (Gapiring v1)\n\n"
        "  gapir [opsiyalar] \"matn\"        ovoz chiqaradi\n"
        "  echo \"matn\" | gapir             stdin'dan o'qiydi\n\n"
        "  -v, --voice f1|m1     ovoz: f1 ayol (standart), m1 erkak\n"
        "  -m, --manner OHANG    ohang: warm, calm, angry, joking, ... (standart neutral)\n"
        "  -r, --role ROL        assistant | operator | emotional (berilmasa ohangdan topiladi)\n"
        "  -s, --seed N          bir xil matnni boshqacha intonatsiyada aytadi\n"
        "  -L, --large           large model (sifatli, sekinroq)\n"
        "  -o, --out FAYL.wav    ovozni faylga yozadi (chalmaydi)\n"
        "  -l, --list            barcha rol va ohanglar\n"
        "      --status          daemon ishlayaptimi\n"
        "      --stop            daemonni to'xtatadi\n"
        "      --update          eng oxirgi versiyaga yangilash (gh kerak)\n"
        "      --version         versiya\n\n"
        "Misollar:\n"
        "  gapir Salom dunyo\n"
        "  gapir -v m1 -m calm \"Xotirjam ovoz\"\n"
        "  gapir \"Jahlim chiqdi\" -m angry          (opsiya matndan keyin ham bo'ladi)\n"
        "  gapir -o javob.wav -r operator -m warm \"Buyurtmangiz qabul qilindi\"\n\n"
        "Matn ichida: [laugh] [pause] [breath] [sigh]. Kirill matn avtomatik lotinga o'tadi.\n"
        "Gapiring by Gapi (https://gapi.uz), Kyutai Pocket TTS asosida, CC BY 4.0\n",
        stderr);
    exit(2);
}

int main(int argc, char **argv) {
#ifdef _WIN32
    {  // UTF-8 arguments, console and binary stdin
        int wargc;
        wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
        if (wargv) {
            argv = malloc(((size_t)wargc + 1) * sizeof *argv);
            for (int k = 0; k < wargc; k++) argv[k] = U(wargv[k]);
            argv[wargc] = NULL;
            argc = wargc;
            LocalFree(wargv);
        }
        SetConsoleOutputCP(CP_UTF8);
        _setmode(_fileno(stdin), _O_BINARY);
        DWORD mode;
        HANDLE ho = GetStdHandle(STD_OUTPUT_HANDLE);
        use_color = GetConsoleMode(ho, &mode) && SetConsoleMode(ho, mode | 0x0004 /* VT processing */);
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) die("%s", "tarmoq (winsock) ishlamadi");
    }
#else
    signal(SIGPIPE, SIG_IGN);
#endif
    const char *voice = "f1", *role = NULL, *manner = "neutral", *seed = "0", *model = "edge", *out = NULL;
    find_base_dir();
    find_state_dir();

    static struct option longopts[] = {
        {"voice", required_argument, NULL, 'v'}, {"role", required_argument, NULL, 'r'},
        {"manner", required_argument, NULL, 'm'}, {"seed", required_argument, NULL, 's'},
        {"out", required_argument, NULL, 'o'}, {"large", no_argument, NULL, 'L'},
        {"list", no_argument, NULL, 'l'}, {"version", no_argument, NULL, 3}, {"help", no_argument, NULL, 'h'},
        {"status", no_argument, NULL, 1}, {"stop", no_argument, NULL, 2}, {"update", no_argument, NULL, 4},
        {NULL, 0, NULL, 0}};
    opterr = 0;  // our own Uzbek messages
    int c;
    while ((c = getopt_long(argc, argv, "v:r:m:s:o:Llh", longopts, NULL)) != -1) {
        switch (c) {
            case 'v': voice = optarg; break;
            case 'r': role = optarg; break;
            case 'm': manner = optarg; break;
            case 's': seed = optarg; break;
            case 'o': out = optarg; break;
            case 'L': model = "large"; break;
            case 'l': list_roles(stdout, -1); return 0;
            case 'h': usage(); break;
            case 1: return daemon_ctl("ping");
            case 2: return daemon_ctl("stop");
            case 3: puts("gapir " GAPIR_VERSION); return 0;
            case 4: return self_update();
            default:
                if (optopt && strchr("vrmso", optopt)) fprintf(stderr, "gapir: -%c qiymat talab qiladi\n", optopt);
                else fprintf(stderr, "gapir: noma'lum opsiya: %s\n", argv[optind - 1]);
                fputs("yordam: gapir -h\n", stderr);
                return 2;
        }
    }
    int i = optind;

    if (strcmp(voice, "f1") && strcmp(voice, "m1")) die("ovoz '%s' yo'q: f1 (ayol) yoki m1 (erkak)", voice);
    for (const char *p = seed; *p; p++)
        if (*p < '0' || *p > '9') die("seed butun son bo'lishi kerak: %s", seed);
    int rk;
    if (role) {
        if ((rk = role_index(role)) < 0) {
            fprintf(stderr, "gapir: rol '%s' yo'q. Bor rollar: assistant, operator, emotional (batafsil: gapir -l)\n", role);
            return 1;
        }
    } else {  // no role given: pick the first one that has this manner
        for (rk = 0; rk < NROLES && !has_manner(rk, manner); rk++);
        if (rk == NROLES) rk = -1;
    }
    if (rk < 0 || !has_manner(rk, manner)) {
        if (role) {
            fprintf(stderr, "gapir: '%s' rolida '%s' ohangi yo'q. Bu rolda bor ohanglar:\n\n", role, manner);
            list_roles(stderr, rk);
        } else {
            fprintf(stderr, "gapir: '%s' degan ohang yo'q. Barcha ohanglar: gapir -l\n", manner);
        }
        return 1;
    }
    role = ROLES[rk][0];

    // text: arguments, else stdin
    size_t cap = 4096, len = 0;
    char *text = malloc(cap);
    if (i < argc) {
        for (; i < argc; i++) {
            size_t n = strlen(argv[i]);
            while (len + n + 2 > cap) text = realloc(text, cap *= 2);
            memcpy(text + len, argv[i], n), len += n, text[len++] = ' ';
        }
    } else {
        if (isatty(fileno(stdin))) usage();
        size_t r;
        for (;;) {
            if (len + 4096 > cap) text = realloc(text, cap *= 2);
            if ((r = fread(text + len, 1, cap - len, stdin)) == 0) break;
            len += r;
        }
    }
    if (!len) usage();

    sock_t s = connect_or_start();
    char head[512];
    int hl = snprintf(head, sizeof head, "token=%s\nmodel=%s\nvoice=%s\nrole=%s\nmanner=%s\nseed=%s\n\n",
                      token, model, voice, role, manner, seed);
    if (hl >= (int)sizeof head) die("%s", "opsiyalar juda uzun");
    send_all(s, head, (size_t)hl);
    send_all(s, text, len);
    shutdown(s, SHUT_WR);

    char status;
    if (recv_some(s, &status, 1) != 1) die("%s", "daemon javob bermadi");
    static char buf[1 << 16];
    long n;
    if (status != 0) {
        size_t m = 0;
        while (m < sizeof buf - 1 && (n = recv_some(s, buf + m, sizeof buf - 1 - m)) > 0) m += (size_t)n;
        buf[m] = 0;
        die("%s", buf);
    }

    FILE *wf = NULL;
    uint32_t samples = 0;
    if (out) {
        if (!(wf = fopen_u8(out, "wb"))) die("%s: ochib bo'lmadi", out);
        wav_header(wf, 0);
    } else {
        play_init();
    }

    int large = !strcmp(model, "large");  // ~1x real time: play only when complete
    size_t have = 0, queued = 0;          // have: bytes in buf (may end mid-sample)
    while ((n = recv_some(s, buf + have, sizeof buf - have)) > 0) {
        have += (size_t)n;
        size_t whole = have & ~(size_t)3, k = whole / 4;
        if (!whole) continue;
        static float f[sizeof buf / 4];
        memcpy(f, buf, whole);
        if (out) {
            static int16_t p16[sizeof buf / 4];
            for (size_t j = 0; j < k; j++) {
                float x = f[j] > 1 ? 1 : f[j] < -1 ? -1 : f[j];
                p16[j] = (int16_t)(x * 32767);
            }
            if (fwrite(p16, 2, k, wf) != k) die("%s", "faylga yozib bo'lmadi");
            samples += (uint32_t)k;
        } else {
            play_push(f, k);
            queued += k;
            if (queued >= PREBUF_FRAMES && !large) play_start();
        }
        memmove(buf, buf + whole, have - whole);
        have -= whole;
    }
    sock_close(s);

    if (out) {
        wav_header(wf, samples);
        fclose(wf);
        fprintf(stderr, "%s: %.2f s\n", out, samples / (double)RATE);
    } else {
        play_finish();
    }
    return 0;
}
