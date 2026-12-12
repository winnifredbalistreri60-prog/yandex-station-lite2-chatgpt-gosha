#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define BASE "/data/opt/alisa-standalone/"
#define MIC_SOCK "/tmp/alisa-standalone/microphone.sock"
#define OPEN_MARK "/tmp/alisa-standalone/gosha-opening"

#ifndef KEY_VOICECOMMAND
#define KEY_VOICECOMMAND 582
#endif
#ifndef KEY_VOLUMEDOWN
#define KEY_VOLUMEDOWN 114
#endif
#ifndef KEY_VOLUMEUP
#define KEY_VOLUMEUP 115
#endif

static volatile sig_atomic_t stop_flag = 0;

static void on_sig(int sig) {
    (void)sig;
    stop_flag = 1;
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void sleep_ms(int ms) {
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&req, &req) == -1 && errno == EINTR && !stop_flag) {}
}

static int unmuted(void) {
    FILE *f = fopen("/sys/kernel/debug/gpio", "r");
    if (!f) return 0;
    char line[256];
    int ok = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "|mute-switch ") && strstr(line, " hi")) {
            ok = 1;
            break;
        }
    }
    fclose(f);
    return ok;
}

static int active(void) {
    return access(MIC_SOCK, F_OK) == 0;
}

static int is_active_or_opening(void) {
    if (active()) return 1;
    struct stat st;
    if (stat(OPEN_MARK, &st) == 0) {
        double age = difftime(time(NULL), st.st_mtime);
        if (age >= -5.0 && age <= 12.0) return 1;
        unlink(OPEN_MARK);
    }
    return 0;
}

static void write_str(const char *path, const char *val) {
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(val, f);
        fclose(f);
    }
}

static void flash_green(void) {
    if (!unmuted()) return;
    const char *cols[] = {"red", "green", "blue"};
    char p[80];
    for (int r = 1; r <= 3; r++) {
        for (int c = 0; c < 3; c++) {
            snprintf(p, sizeof(p), "/sys/class/leds/plum:%s:ring%d/trigger", cols[c], r);
            write_str(p, "none\n");
        }
    }
    for (int r = 1; r <= 3; r++) {
        for (int c = 0; c < 3; c++) {
            snprintf(p, sizeof(p), "/sys/class/leds/plum:%s:ring%d/brightness", cols[c], r);
            write_str(p, c == 1 ? "180\n" : "0\n");
        }
    }
    sleep_ms(450);
    if (!active()) {
        for (int r = 1; r <= 3; r++) {
            for (int c = 0; c < 3; c++) {
                snprintf(p, sizeof(p), "/sys/class/leds/plum:%s:ring%d/brightness", cols[c], r);
                write_str(p, "0\n");
                snprintf(p, sizeof(p), "/sys/class/leds/plum:%s:ring%d/trigger", cols[c], r);
                write_str(p, "led_ring_fb\n");
            }
        }
    }
}

static void spawn_action(int code) {
    pid_t pid = fork();
    if (pid == 0) {
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd >= 0) {
            dup2(nullfd, 0);
            dup2(nullfd, 1);
            dup2(nullfd, 2);
            if (nullfd > 2) close(nullfd);
        }
        execl(BASE "bin/alisa-standalone", "alisa-standalone",
              code == 1 ? "open" : "close", BASE "state", (char *)NULL);
        _exit(127);
    }
}

static int find_aw9610x(void) {
    char path[64], name[128];
    for (int i = 0; i < 10; i++) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        memset(name, 0, sizeof(name));
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
            if (strcmp(name, "aw9610x") == 0) {
                return fd;
            }
        }
        close(fd);
    }
    return -1;
}

static int create_uinput(void) {
    int ufd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (ufd < 0) return -1;

    if (ioctl(ufd, UI_SET_EVBIT, EV_SYN) < 0 ||
        ioctl(ufd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(ufd, UI_SET_KEYBIT, KEY_VOLUMEDOWN) < 0 ||
        ioctl(ufd, UI_SET_KEYBIT, KEY_VOLUMEUP) < 0 ||
        ioctl(ufd, UI_SET_KEYBIT, KEY_VOICECOMMAND) < 0) {
        close(ufd);
        return -1;
    }

    struct uinput_user_dev udev;
    memset(&udev, 0, sizeof(udev));
    snprintf(udev.name, UINPUT_MAX_NAME_SIZE, "gosha-touch");
    udev.id.bustype = BUS_VIRTUAL;
    udev.id.vendor = 0x0001;
    udev.id.product = 0x0002;
    udev.id.version = 1;

    if (write(ufd, &udev, sizeof(udev)) != (ssize_t)sizeof(udev) ||
        ioctl(ufd, UI_DEV_CREATE) < 0) {
        close(ufd);
        return -1;
    }
    return ufd;
}

static void emit_ev(int ufd, unsigned short type, unsigned short code, int value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ssize_t wr = write(ufd, &ev, sizeof(ev));
    (void)wr;
}

static void emit_syn(int ufd) {
    emit_ev(ufd, EV_SYN, SYN_REPORT, 0);
}

static void do_single_tap(void) {
    if (is_active_or_opening()) {
        unlink(OPEN_MARK);
        spawn_action(2);
        puts("button single=close");
        fflush(stdout);
    } else if (unmuted()) {
        int mk = open(OPEN_MARK, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (mk >= 0) close(mk);
        spawn_action(1);
        flash_green();
        puts("button single=open");
        fflush(stdout);
    } else {
        puts("button single=muted");
        fflush(stdout);
    }
}

static void do_double_tap(int ufd) {
    if (is_active_or_opening()) {
        unlink(OPEN_MARK);
        spawn_action(2);
        puts("button double=close");
        fflush(stdout);
    } else {
        emit_ev(ufd, EV_KEY, KEY_VOICECOMMAND, 1);
        emit_syn(ufd);
        sleep_ms(60);
        emit_ev(ufd, EV_KEY, KEY_VOICECOMMAND, 0);
        emit_syn(ufd);
        puts("button double=stop_pause");
        fflush(stdout);
    }
}

int main(void) {
    umask(077);
    signal(SIGCHLD, SIG_IGN);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    int evfd = find_aw9610x();
    if (evfd < 0) {
        puts("aw9610x not found");
        return 1;
    }

    int ufd = create_uinput();
    if (ufd < 0) {
        close(evfd);
        puts("uinput create failed");
        return 2;
    }

    if (ioctl(evfd, EVIOCGRAB, 1) < 0) {
        ioctl(ufd, UI_DEV_DESTROY);
        close(ufd);
        close(evfd);
        puts("evdev grab failed");
        return 3;
    }

    puts("button ready");
    fflush(stdout);

    int pressed = 0;
    int forwarded_long = 0;
    int suppress_release = 0;
    int pending_single = 0;
    int hold_syn = 0;
    long long press_ms = 0;
    long long first_release_ms = 0;
    long long last_action_ms = 0;

    struct pollfd pfd;
    pfd.fd = evfd;
    pfd.events = POLLIN;

    while (!stop_flag) {
        int timeout = -1;
        long long now = now_ms();
        if (pressed && !forwarded_long) {
            long long rem = 800 - (now - press_ms);
            timeout = (rem > 10) ? (int)rem : 10;
            if (timeout > 100) timeout = 100;
        } else if (pending_single) {
            long long rem = 320 - (now - first_release_ms);
            timeout = (rem > 10) ? (int)rem : 10;
        }

        int rc = poll(&pfd, 1, timeout);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }

        now = now_ms();

        if (pressed && !forwarded_long && (now - press_ms >= 800)) {
            emit_ev(ufd, EV_KEY, KEY_VOICECOMMAND, 1);
            emit_syn(ufd);
            forwarded_long = 1;
        }

        if (!pressed && pending_single && (now - first_release_ms >= 320)) {
            pending_single = 0;
            last_action_ms = now;
            do_single_tap();
        }

        if (rc == 0) continue;

        struct input_event ev;
        for (;;) {
            ssize_t n = read(evfd, &ev, sizeof(ev));
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                if (errno == EINTR) continue;
                stop_flag = 1;
                break;
            }
            if (n != (ssize_t)sizeof(ev)) break;

            now = now_ms();

            if (ev.type == EV_KEY && ev.code == KEY_VOICECOMMAND) {
                hold_syn = 1;
                if (ev.value == 1) {
                    if (pending_single && (now - first_release_ms <= 320)) {
                        pending_single = 0;
                        suppress_release = 1;
                        pressed = 1;
                        forwarded_long = 0;
                        last_action_ms = now;
                        do_double_tap(ufd);
                    } else {
                        pressed = 1;
                        forwarded_long = 0;
                        suppress_release = 0;
                        press_ms = now;
                    }
                } else if (ev.value == 0) {
                    if (suppress_release) {
                        suppress_release = 0;
                        pressed = 0;
                    } else if (forwarded_long) {
                        emit_ev(ufd, EV_KEY, KEY_VOICECOMMAND, 0);
                        emit_syn(ufd);
                        pressed = 0;
                        forwarded_long = 0;
                    } else if (pressed) {
                        pressed = 0;
                        if (now - last_action_ms >= 700) {
                            pending_single = 1;
                            first_release_ms = now;
                        }
                    }
                }
            } else if (ev.type == EV_KEY && (ev.code == KEY_VOLUMEDOWN || ev.code == KEY_VOLUMEUP)) {
                hold_syn = 0;
                emit_ev(ufd, ev.type, ev.code, ev.value);
            } else if (ev.type == EV_SYN) {
                if (!hold_syn) emit_syn(ufd);
                hold_syn = 0;
            }
        }
    }

    ioctl(evfd, EVIOCGRAB, 0);
    ioctl(ufd, UI_DEV_DESTROY);
    close(ufd);
    close(evfd);
    puts("button stopped");
    fflush(stdout);
    return 0;
}
