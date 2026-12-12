#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LED_COUNT 36
#define ORIG_DIR "/tmp/gosha-display/original"
#define SHAD_DIR "/tmp/gosha-display/shadow"
#define ROOT_DIR "/tmp/gosha-display"
#define MIC_SOCK "/tmp/alisa-standalone/microphone.sock"
#define OPEN_MARK "/tmp/alisa-standalone/gosha-opening"
#define STATUS_CMD "/data/opt/alisa-standalone/bin/alisa-standalone status /data/opt/alisa-standalone/state 2>/dev/null"

enum {
    MODE_OPENING = 0,
    MODE_LISTENING = 1,
    MODE_THINKING = 2,
    MODE_SPEAKING = 3
};

static const char *const PARTS[LED_COUNT] = {
    "A0", "B0", "C0", "D0", "E0", "F0", "G0", "H0",
    "A1", "B1", "C1", "D1", "E1", "F1", "G1", "H1",
    "A2", "B2", "C2", "D2", "E2", "F2", "G2", "H2",
    "A3", "B3", "C3", "D3", "E3", "F3", "G3", "H3",
    "DH", "DM", "DL", "DEGREE"
};

static const int PERIM[12] = {
    0, 8, 16, 24, 25, 26, 27, 19, 11, 3, 4, 5
};

static volatile sig_atomic_t stop_flag = 0;
static char leds_dir[PATH_MAX];
static int acquired = 0;
static int orig_mounted = 0;
static int seg_mounted[LED_COUNT];
static int prev_frame[LED_COUNT];
static int base_level = 130;
static long prev_audible = -1;
static int speak_hold = 0;
static int speak_energy = 2;

static void on_sig(int sig) {
    (void)sig;
    stop_flag = 1;
}

static void sleep_ms(int ms) {
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR && !stop_flag) {}
}

static int read_int_file(const char *path, int def_val) {
    FILE *f = fopen(path, "r");
    if (!f) return def_val;
    int v = def_val;
    if (fscanf(f, "%d", &v) != 1) v = def_val;
    fclose(f);
    return v;
}

static int write_int_file(const char *path, int val) {
    int fd = open(path, O_WRONLY | O_TRUNC);
    if (fd < 0) fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    char buf[16];
    int len = snprintf(buf, sizeof(buf), "%d\n", val);
    ssize_t wr = write(fd, buf, (size_t)len);
    close(fd);
    return (wr == len) ? 0 : -1;
}

static int resolve_leds_dir(void) {
    char resolved[PATH_MAX];
    if (!realpath("/sys/class/leds/plum:white:clockA0", resolved)) return -1;
    char *slash = strrchr(resolved, '/');
    if (!slash) return -1;
    *slash = '\0';
    if (strncmp(resolved, "/sys/devices/", 13) != 0) return -1;
    size_t len = strlen(resolved);
    if (len < 5 || strcmp(resolved + len - 5, "/leds") != 0) return -1;
    snprintf(leds_dir, sizeof(leds_dir), "%s", resolved);
    return 0;
}

static int has_existing_mount(void) {
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (!f) return 1;
    char line[1024];
    int found = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "gosha-display") || strstr(line, "plum:white:clockA0/brightness")) {
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

static void apply_frame(const int frame[LED_COUNT], int force) {
    char p[PATH_MAX];
    for (int i = 0; i < LED_COUNT; i++) {
        int v = frame[i];
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        if (force || prev_frame[i] != v) {
            snprintf(p, sizeof(p), "%s/plum:white:clock%s/brightness", ORIG_DIR, PARTS[i]);
            write_int_file(p, v);
            prev_frame[i] = v;
        }
    }
}

static void set_digit_mask(int frame[LED_COUNT], int d, unsigned int mask, int br) {
    if (d < 0 || d > 3) return;
    int off = d * 8;
    for (int bit = 0; bit < 8; bit++) {
        if (mask & (1u << bit)) frame[off + bit] = br;
    }
}

static unsigned int char_mask(char ch) {
    switch (ch) {
        case 'G': return 0x3D; /* ACDEF */
        case 'o': return 0x5C; /* CDEG */
        case 'S': return 0x6D; /* ACDFG */
        case 'H': return 0x76; /* BCEFG */
        case 'A': return 0x77; /* ABCEFG */
        case 'P': return 0x73; /* ABEFG */
        case 't': return 0x78; /* DEFG */
        case 'O': return 0x3F; /* ABCDEF */
        case 'r': return 0x31; /* AEF = Г */
        case '[': return 0x3E; /* BCDEF = Ш left */
        case ']': return 0x0E; /* BCD = Ш right */
        case '^': return 0x23; /* ABF */
        case '-': return 0x40; /* G */
        case '*': return 0x63; /* ABFG */
        default:  return 0x00;
    }
}

static void release_clock(int animate_bye) {
    if (!acquired && !orig_mounted) return;

    if (orig_mounted && animate_bye) {
        int f[LED_COUNT] = {0};
        set_digit_mask(f, 0, char_mask('o'), base_level);
        set_digit_mask(f, 3, char_mask('o'), base_level);
        apply_frame(f, 0);
        sleep_ms(90);
        memset(f, 0, sizeof(f));
        set_digit_mask(f, 0, char_mask('-'), base_level);
        set_digit_mask(f, 3, char_mask('-'), base_level);
        apply_frame(f, 0);
        sleep_ms(120);
    }

    if (orig_mounted) {
        int restored[LED_COUNT];
        char sp[PATH_MAX];
        for (int i = 0; i < LED_COUNT; i++) {
            snprintf(sp, sizeof(sp), "%s/%s", SHAD_DIR, PARTS[i]);
            restored[i] = read_int_file(sp, 0);
        }
        apply_frame(restored, 1);
    }

    char target[PATH_MAX];
    for (int i = 0; i < LED_COUNT; i++) {
        if (seg_mounted[i]) {
            snprintf(target, sizeof(target), "%s/plum:white:clock%s/brightness", leds_dir, PARTS[i]);
            if (umount2(target, 0) != 0) umount2(target, MNT_DETACH);
            seg_mounted[i] = 0;
        }
        snprintf(target, sizeof(target), "%s/%s", SHAD_DIR, PARTS[i]);
        unlink(target);
    }

    if (orig_mounted) {
        if (umount2(ORIG_DIR, 0) != 0) umount2(ORIG_DIR, MNT_DETACH);
        orig_mounted = 0;
    }

    rmdir(ORIG_DIR);
    rmdir(SHAD_DIR);
    rmdir(ROOT_DIR);
    acquired = 0;
}

static int acquire_clock(void) {
    if (acquired) return 0;
    if (resolve_leds_dir() != 0) return -1;
    if (has_existing_mount()) return -1;

    umask(077);
    mkdir(ROOT_DIR, 0700);
    if (mkdir(ORIG_DIR, 0700) != 0 && errno != EEXIST) return -1;
    if (mkdir(SHAD_DIR, 0700) != 0 && errno != EEXIST) return -1;

    if (mount(leds_dir, ORIG_DIR, NULL, MS_BIND, NULL) != 0) {
        release_clock(0);
        return -1;
    }
    orig_mounted = 1;

    int max_br = 0;
    char op[PATH_MAX], sp[PATH_MAX], tp[PATH_MAX];
    for (int i = 0; i < LED_COUNT; i++) {
        snprintf(op, sizeof(op), "%s/plum:white:clock%s/brightness", ORIG_DIR, PARTS[i]);
        int val = read_int_file(op, 0);
        if (val > max_br) max_br = val;
        prev_frame[i] = val;
        snprintf(sp, sizeof(sp), "%s/%s", SHAD_DIR, PARTS[i]);
        if (write_int_file(sp, val) != 0) {
            release_clock(0);
            return -1;
        }
    }

    if (max_br < 55) base_level = 130;
    else if (max_br > 220) base_level = 220;
    else base_level = max_br;

    for (int i = 0; i < LED_COUNT; i++) {
        snprintf(sp, sizeof(sp), "%s/%s", SHAD_DIR, PARTS[i]);
        snprintf(tp, sizeof(tp), "%s/plum:white:clock%s/brightness", leds_dir, PARTS[i]);
        if (mount(sp, tp, NULL, MS_BIND, NULL) != 0) {
            release_clock(0);
            return -1;
        }
        seg_mounted[i] = 1;
    }

    acquired = 1;
    return 0;
}

static int eq_height_mask(int h) {
    switch (h) {
        case 1: return 0x08; /* D */
        case 2: return 0x1C; /* CDE */
        case 3: return 0x5C; /* CDEG */
        case 4: return 0x7F; /* ABCDEFG */
        default: return 0;
    }
}

static void draw_eyes(int f[LED_COUNT], char eye, int br) {
    set_digit_mask(f, 0, char_mask(eye), br);
    set_digit_mask(f, 3, char_mask(eye), br);
}

static void render_frame(int mode, unsigned int tick) {
    int f[LED_COUNT] = {0};
    int hi = base_level;
    int mid = (base_level * 48) / 100;
    int lo = (base_level * 16) / 100;

    if (mode == MODE_OPENING) {
        if (tick < 2) {
            draw_eyes(f, '-', hi);
        } else if (tick < 4) {
            draw_eyes(f, 'o', hi);
        } else if (tick < 18) {
            draw_eyes(f, 'O', hi);
        } else {
            int head = (int)(tick % 12);
            f[PERIM[head]] = hi;
            f[PERIM[(head + 11) % 12]] = mid;
            f[PERIM[(head + 10) % 12]] = lo;
            if ((tick % 6) < 3) f[32] = f[34] = mid;
        }
    } else if (mode == MODE_LISTENING) {
        /* Calm natural eyes with gentle breathing and occasional blink */
        static const int breath[24] = {
            82, 84, 87, 90, 93, 96, 98, 100, 100, 98, 96, 93,
            90, 87, 84, 82, 82, 83, 85, 88, 91, 94, 96, 98
        };
        int b = (base_level * breath[tick % 24]) / 100;
        unsigned int sub = tick % 78;
        if (sub == 72 || sub == 76) draw_eyes(f, 'o', b);
        else if (sub >= 73 && sub <= 75) draw_eyes(f, '-', b);
        else draw_eyes(f, 'O', b);
    } else if (mode == MODE_THINKING) {
        int head = (int)(tick % 12);
        f[PERIM[head]] = hi;
        f[PERIM[(head + 11) % 12]] = (base_level * 62) / 100;
        f[PERIM[(head + 10) % 12]] = (base_level * 28) / 100;
        f[PERIM[(head + 9) % 12]] = (base_level * 10) / 100;
        f[32] = ((tick % 8) < 4) ? mid : lo;
        f[34] = ((tick % 8) >= 4) ? mid : lo;
    } else {
        /* MODE_SPEAKING: real-audio-driven 4-bar equalizer scaled by speak_energy (1..4) */
        static const int bars[12][4] = {
            {1, 3, 2, 1}, {2, 4, 3, 2}, {3, 2, 4, 3}, {4, 3, 2, 4},
            {2, 4, 3, 1}, {1, 3, 4, 2}, {3, 1, 3, 4}, {4, 2, 2, 3},
            {2, 3, 4, 2}, {1, 4, 2, 3}, {3, 3, 1, 2}, {2, 2, 3, 1}
        };
        const int *row = bars[tick % 12];
        int cap = speak_energy;
        if (cap < 1) cap = 1;
        if (cap > 4) cap = 4;
        for (int d = 0; d < 4; d++) {
            int h = (row[d] * cap + 3) / 4;
            if (h < 1) h = 1;
            if (h > 4) h = 4;
            set_digit_mask(f, d, (unsigned int)eq_height_mask(h), hi);
        }
        f[34] = ((tick % 4) < 2) ? mid : 0;
    }

    apply_frame(f, 0);
}

static int file_fresh(const char *path, double max_age_s) {
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    time_t now = time(NULL);
    double age = difftime(now, st.st_mtime);
    if (age > max_age_s) {
        unlink(path);
        return 0;
    }
    return 1;
}

static int parse_long_field(const char *buf, const char *key, long *out) {
    const char *p = strstr(buf, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == '\t') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return 0;
    *out = v;
    return 1;
}

static int poll_status(int *mode_out) {
    FILE *p = popen(STATUS_CMD, "r");
    if (!p) return -1;
    char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, p);
    buf[n] = '\0';
    pclose(p);

    if (strstr(buf, "\"phase\": \"active\"")) {
        unlink(OPEN_MARK);
        long cur_aud = 0;
        long delta = 0;
        if (parse_long_field(buf, "\"audible_blocks\":", &cur_aud)) {
            if (prev_audible >= 0 && cur_aud >= prev_audible) {
                delta = cur_aud - prev_audible;
            }
            prev_audible = cur_aud;
        }
        int srv_speaking = (strstr(buf, "\"last_server_state\": \"speaking\"") != NULL);
        int srv_thinking = (strstr(buf, "\"last_server_state\": \"thinking\"") != NULL);

        if (delta > 0 || srv_speaking) {
            speak_hold = 2;
            if (delta >= 7) speak_energy = 4;
            else if (delta >= 4) speak_energy = 3;
            else speak_energy = 2;
            *mode_out = MODE_SPEAKING;
        } else if (speak_hold > 0) {
            speak_hold--;
            speak_energy = 1;
            *mode_out = MODE_SPEAKING;
        } else if (srv_thinking) {
            *mode_out = MODE_THINKING;
        } else {
            *mode_out = MODE_LISTENING;
        }
        return 1;
    }
    if (strstr(buf, "\"phase\": \"opening\"") || strstr(buf, "\"phase\": \"connecting\"")) {
        *mode_out = MODE_OPENING;
        return 1;
    }
    if (file_fresh(OPEN_MARK, 12.0)) {
        *mode_out = MODE_OPENING;
        return 1;
    }
    return 0;
}

static int run_preview(void) {
    if (acquire_clock() != 0) {
        puts("acquire failed");
        return 1;
    }
    prev_audible = -1;
    speak_hold = 0;
    speak_energy = 2;
    puts("preview start");
    fflush(stdout);
    /* 125 frames * 65ms ~= 8.1s showcase */
    for (unsigned int t = 0; t < 125 && !stop_flag; t++) {
        int mode;
        unsigned int local_t = t;
        if (t < 35) {
            mode = MODE_LISTENING;
            local_t = t + 50;
        } else if (t < 60) {
            mode = MODE_THINKING;
            local_t = t - 35;
        } else if (t < 106) {
            mode = MODE_SPEAKING;
            local_t = t - 60;
            if (local_t < 10) speak_energy = 2;
            else if (local_t < 24) speak_energy = 4;
            else if (local_t < 38) speak_energy = 3;
            else speak_energy = 1;
        } else {
            mode = MODE_LISTENING;
            local_t = t - 106;
        }
        render_frame(mode, local_t);
        sleep_ms(65);
    }
    release_clock(!stop_flag);
    puts("preview done");
    fflush(stdout);
    return 0;
}

int main(int argc, char **argv) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    if (argc > 1 && strcmp(argv[1], "preview") == 0) {
        return run_preview();
    }

    puts("display ready");
    fflush(stdout);

    int mode = MODE_OPENING;
    unsigned int tick = 0;

    while (!stop_flag) {
        int want = (access(MIC_SOCK, F_OK) == 0) || file_fresh(OPEN_MARK, 12.0);
        if (!want) {
            sleep_ms(150);
            continue;
        }
        if (acquire_clock() != 0) {
            sleep_ms(500);
            continue;
        }

        mode = (access(MIC_SOCK, F_OK) == 0) ? MODE_LISTENING : MODE_OPENING;
        tick = 0;
        prev_audible = -1;
        speak_hold = 0;
        speak_energy = 2;

        while (!stop_flag) {
            if (tick % 3 == 0) {
                int st = poll_status(&mode);
                if (st == 0 && access(MIC_SOCK, F_OK) != 0) break;
            }
            render_frame(mode, tick);
            tick++;
            sleep_ms(66);
        }

        release_clock(!stop_flag);
    }

    release_clock(0);
    return 0;
}
