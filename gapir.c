// gapir: tiny client for gapird (offline Uzbek TTS, Gapiring v1).
// Streams float32 PCM from the daemon straight into CoreAudio, or writes a WAV.
//
// Gapiring by Gapi (https://gapi.uz), an adaptation of Kyutai Pocket TTS
// (https://huggingface.co/kyutai/pocket-tts), CC BY 4.0
#include <AudioToolbox/AudioToolbox.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <libgen.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef GAPIR_VERSION
#define GAPIR_VERSION "dev"
#endif
#define RATE 24000
#define PREBUF_BYTES (RATE * 4 / 8)  // 125 ms before playback starts

static char sock_path[1024], home_dir[1024];

static void die(const char *fmt, const char *arg) {
    fprintf(stderr, "gapir: ");
    fprintf(stderr, fmt, arg);
    fputc('\n', stderr);
    exit(1);
}

static void usage(void) {
    fputs(
        "gapir — offline o'zbekcha TTS (Gapiring v1)\n\n"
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

static int try_connect(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    strncpy(a.sun_path, sock_path, sizeof a.sun_path - 1);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) return fd;
    close(fd);
    return -1;
}

static int exists(const char *p) { return access(p, F_OK) == 0; }

// Install layout: <base>/bin/gapir, <base>/libexec/gapird.py, <base>/python/bin/python3, <base>/models
// Dev layout:     <base>/gapir,     <base>/gapird.py,         <base>/.venv/bin/python
static void start_daemon(void) {
    char py[1100], script[1100], log[1100];
    snprintf(py, sizeof py, "%s/python/bin/python3", home_dir);
    if (!exists(py)) snprintf(py, sizeof py, "%s/.venv/bin/python", home_dir);
    snprintf(script, sizeof script, "%s/libexec/gapird.py", home_dir);
    if (!exists(script)) snprintf(script, sizeof script, "%s/gapird.py", home_dir);
    if (!exists(py) || !exists(script)) die("o'rnatish buzilgan: %s ichida python yoki gapird.py yo'q", home_dir);
    snprintf(log, sizeof log, "%s.log", sock_path);
    pid_t pid = fork();
    if (pid < 0) die("fork: %s", strerror(errno));
    if (pid == 0) {
        setsid();
        if (fork() != 0) _exit(0);  // double fork: fully detached
        int n = open("/dev/null", O_RDWR), l = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        dup2(n, 0), dup2(n, 1), dup2(l < 0 ? n : l, 2);
        execl(py, py, "-I", script, (char *)NULL);
        _exit(127);
    }
    waitpid(pid, NULL, 0);
}

static int connect_or_start(void) {
    int fd = try_connect();
    if (fd >= 0) return fd;
    unlink(sock_path);  // stale socket from a crashed daemon
    fprintf(stderr, "gapir: model yuklanmoqda...\r");
    start_daemon();
    for (int i = 0; i < 300; i++) {  // up to 30 s
        struct timespec ts = {0, 100 * 1000 * 1000};
        nanosleep(&ts, NULL);
        if ((fd = try_connect()) >= 0) {
            fprintf(stderr, "                          \r");
            return fd;
        }
    }
    die("daemon ishga tushmadi, logni qarang: %s.log", sock_path);
    return -1;
}

static void write_all(int fd, const void *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            die("yozish xatosi: %s", strerror(errno));
        }
        p = (const char *)p + w, n -= (size_t)w;
    }
}

// ---------- CoreAudio playback ----------
static AudioQueueRef q;
static dispatch_semaphore_t done_sem;
static int started;

static void out_cb(void *u, AudioQueueRef aq, AudioQueueBufferRef b) {
    (void)u;
    AudioQueueFreeBuffer(aq, b);
}

static void running_cb(void *u, AudioQueueRef aq, AudioQueuePropertyID id) {
    (void)u;
    UInt32 r = 0, sz = sizeof r;
    AudioQueueGetProperty(aq, id, &r, &sz);
    if (!r) dispatch_semaphore_signal(done_sem);
}

static void play_init(void) {
    AudioStreamBasicDescription f = {
        .mSampleRate = RATE, .mFormatID = kAudioFormatLinearPCM,
        .mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked,
        .mBytesPerPacket = 4, .mFramesPerPacket = 1, .mBytesPerFrame = 4,
        .mChannelsPerFrame = 1, .mBitsPerChannel = 32};
    if (AudioQueueNewOutput(&f, out_cb, NULL, NULL, NULL, 0, &q)) die("%s", "audio chiqishi ochilmadi");
    done_sem = dispatch_semaphore_create(0);
    AudioQueueAddPropertyListener(q, kAudioQueueProperty_IsRunning, running_cb, NULL);
}

static void play_push(const char *p, size_t n) {
    AudioQueueBufferRef b;
    if (AudioQueueAllocateBuffer(q, (UInt32)n, &b)) die("%s", "audio bufer xatosi");
    memcpy(b->mAudioData, p, n);
    b->mAudioDataByteSize = (UInt32)n;
    AudioQueueEnqueueBuffer(q, b, 0, NULL);
}

static void play_start(void) {
    if (!started && AudioQueueStart(q, NULL) == 0) started = 1;
}

static void play_finish(void) {
    play_start();
    if (!started) return;
    AudioQueueFlush(q);
    AudioQueueStop(q, false);  // async: drains what is queued, then IsRunning -> 0
    dispatch_semaphore_wait(done_sem, DISPATCH_TIME_FOREVER);
    AudioQueueDispose(q, true);
}

// ---------- WAV output ----------
static void put16(unsigned char *p, uint16_t v) { p[0] = v, p[1] = v >> 8; }
static void put32(unsigned char *p, uint32_t v) { p[0] = v, p[1] = v >> 8, p[2] = v >> 16, p[3] = v >> 24; }

static void wav_header(int fd, uint32_t samples) {
    unsigned char h[44];
    memcpy(h, "RIFF", 4), put32(h + 4, 36 + samples * 2), memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16), put16(h + 20, 1), put16(h + 22, 1), put32(h + 24, RATE);
    put32(h + 28, RATE * 2), put16(h + 32, 2), put16(h + 34, 16);
    memcpy(h + 36, "data", 4), put32(h + 40, samples * 2);
    lseek(fd, 0, SEEK_SET);
    write_all(fd, h, 44);
}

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
    int tty = isatty(fileno(f));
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

static int daemon_ctl(int stop) {
    int fd = try_connect();
    if (fd < 0) { puts("daemon ishlamayapti"); return stop ? 0 : 1; }
    if (!stop) { close(fd); puts("daemon ishlayapti"); return 0; }
    pid_t pid = 0;  // the daemon's pid is the socket peer
    socklen_t len = sizeof pid;
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &len) == 0 && pid > 0) kill(pid, SIGTERM);
    close(fd);
    puts("daemon to'xtatildi");
    return 0;
}

int main(int argc, char **argv) {
    const char *voice = "f1", *role = NULL, *manner = "neutral", *seed = "0", *model = "edge", *out = NULL;
    const char *h = getenv("HOME");
    if (!h) die("%s", "HOME yo'q");
    const char *gh = getenv("GAPIR_HOME");
    if (gh) snprintf(home_dir, sizeof home_dir, "%s", gh);
    else {  // directory of the real executable (follows the ~/.local/bin symlink)
        char exe[PATH_MAX], real[PATH_MAX];
        uint32_t sz = sizeof exe;
        if (_NSGetExecutablePath(exe, &sz) != 0 || !realpath(exe, real)) die("%s", "o'z joyimni topa olmadim");
        char *dir = dirname(real);
        size_t dl = strlen(dir);
        if (dl >= 4 && !strcmp(dir + dl - 4, "/bin")) dir[dl - 4] = 0;
        snprintf(home_dir, sizeof home_dir, "%s", dir);
    }
    const char *gs = getenv("GAPIR_SOCK");
    if (gs) snprintf(sock_path, sizeof sock_path, "%s", gs);
    else snprintf(sock_path, sizeof sock_path, "%s/.cache/gapir/gapir.sock", h);

    static struct option longopts[] = {
        {"voice", required_argument, NULL, 'v'}, {"role", required_argument, NULL, 'r'},
        {"manner", required_argument, NULL, 'm'}, {"seed", required_argument, NULL, 's'},
        {"out", required_argument, NULL, 'o'}, {"large", no_argument, NULL, 'L'},
        {"list", no_argument, NULL, 'l'}, {"version", no_argument, NULL, 3}, {"help", no_argument, NULL, 'h'},
        {"status", no_argument, NULL, 1}, {"stop", no_argument, NULL, 2}, {NULL, 0, NULL, 0}};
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
            case 1: return daemon_ctl(0);
            case 2: return daemon_ctl(1);
            case 3: puts("gapir " GAPIR_VERSION); return 0;
            case ':':
            case '?':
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
        if (isatty(0)) usage();
        ssize_t r;
        for (;;) {
            if (len + 4096 > cap) text = realloc(text, cap *= 2);
            if ((r = read(0, text + len, cap - len)) <= 0) break;
            len += (size_t)r;
        }
    }
    if (!len) usage();

    char head[512];
    int hl = snprintf(head, sizeof head, "model=%s\nvoice=%s\nrole=%s\nmanner=%s\nseed=%s\n\n", model, voice, role, manner, seed);
    if (hl >= (int)sizeof head) die("%s", "opsiyalar juda uzun");

    signal(SIGPIPE, SIG_IGN);
    int fd = connect_or_start();
    write_all(fd, head, (size_t)hl);
    write_all(fd, text, len);
    shutdown(fd, SHUT_WR);

    char status;
    if (read(fd, &status, 1) != 1) die("%s", "daemon javob bermadi");
    static char buf[1 << 16];
    ssize_t n;
    if (status != 0) {
        size_t m = 0;
        while ((n = read(fd, buf + m, sizeof buf - 1 - m)) > 0) m += (size_t)n;
        buf[m] = 0;
        die("%s", buf);
    }

    int wfd = -1;
    uint32_t samples = 0;
    if (out) {
        wfd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (wfd < 0) die("%s: ochib bo'lmadi", out);
        wav_header(wfd, 0);
    } else {
        play_init();
    }

    size_t have = 0, queued = 0;  // have: bytes in buf (may end mid-sample)
    while ((n = read(fd, buf + have, sizeof buf - have)) > 0 || (n < 0 && errno == EINTR)) {
        if (n < 0) continue;
        have += (size_t)n;
        size_t whole = have & ~(size_t)3;
        if (!whole) continue;
        if (out) {
            static int16_t pcm[sizeof buf / 4];
            const float *f = (const float *)buf;
            size_t k = whole / 4;
            for (size_t j = 0; j < k; j++) {
                float x = f[j] > 1 ? 1 : f[j] < -1 ? -1 : f[j];
                pcm[j] = (int16_t)(x * 32767);
            }
            write_all(wfd, pcm, k * 2);
            samples += (uint32_t)k;
        } else {
            play_push(buf, whole);
            queued += whole;
            if (queued >= PREBUF_BYTES && strcmp(model, "large")) play_start();  // large is ~1x real time: play when complete
        }
        memmove(buf, buf + whole, have - whole);
        have -= whole;
    }
    close(fd);

    if (out) {
        wav_header(wfd, samples);
        close(wfd);
        fprintf(stderr, "%s: %.2f s\n", out, samples / (double)RATE);
    } else {
        play_finish();
    }
    return 0;
}
