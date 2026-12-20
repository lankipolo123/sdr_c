/* libtransit.so - the Linux build of Transit, the library the app sends
 * every rack command through.
 *
 * Why it exists: the app must never put raw bytes on the serial line by
 * itself. Every command goes through SendCommandToSDR, which only knows a
 * fixed set of words and refuses some combinations (see "Safety check"
 * below). On Windows that is ECM's Transit.dll. This file is the same
 * library for Linux, rebuilt from what that DLL does - checked line for
 * line against the real DLL with tests/transit_compat (probe.c runs the
 * same commands through both and the outputs must match).
 *
 * Exports (same names and argument shapes as Transit.dll):
 *   AutoConnectSDR(buf, len)    find the rack, write "Connected" or "DisConnected" into buf
 *   CheckConnection(buf, len)   is the rack still answering? same strings
 *   DisconnectSDR(buf, len)     close the port
 *   CommandTokens(in, out, len) show how words map (X#B <-> 02 ...) - sends nothing
 *   SendCommandToSDR(cmd, len)  check + send a command; returns bytes written or
 *                                 -1 not connected / write failed
 *                                 -2 a word it doesn't know (nothing is sent)
 *                                 -3 blocked by the safety check (nothing is sent)
 *   ValidateDllPassword(pw)     1 if the password is right, 0 if not
 *
 * Not included: DevTemp / GetCachedDevTemp / Start-/StopBackgroundTempPolling.
 * The app doesn't call them (it reads temperatures itself).
 *
 * Serial ports: tries /dev/ttyUSB*, /dev/ttyACM* (USB adapters), then the
 * built-in /dev/ttyS* ports that really exist (like the DLL trying every
 * COM port), or exactly the ports listed in TRANSIT_PORTS (':' or ','),
 * e.g. TRANSIT_PORTS=/dev/ttyS0. The user needs to be in the "dialout"
 * group to open them.
 *
 * Password: only a SHA-256 of it is built in, from
 *   -DTRANSIT_PASSWORD_SHA256="<64 hex chars>"
 * (make PASSWORD_SHA256=...). Built without one, every password is
 * refused. */
#define _DEFAULT_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif

#define EXPORT __attribute__((visibility("default")))

/* ---------------------------------------------------------------- serial */

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_fd = -1; /* the rack's port while connected */

static const unsigned char HELLO[7] = {0x7E, 0x7E, 0xBF, 0xFF, 0x00, 0x0A, 0x0D};
static const unsigned char HELLO_REPLY[4] = {0x7E, 0x7E, 0xBF, 0xFF};

static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

/* Same timing as the DLL's COMMTIMEOUTS: give up after 100 ms + 10 ms per
 * byte asked for, or 50 ms after the last byte once something arrived. */
static size_t port_read(int fd, unsigned char *buf, size_t want) {
    size_t got = 0;
    long deadline = now_ms() + 100 + 10 * (long)want;
    while (got < want) {
        struct pollfd p;
        long wait = deadline - now_ms();
        ssize_t n;
        if (got > 0 && wait > 50) {
            wait = 50;
        }
        if (wait <= 0) {
            break;
        }
        p.fd = fd;
        p.events = POLLIN;
        p.revents = 0;
        if (poll(&p, 1, (int)wait) <= 0) {
            break;
        }
        n = read(fd, buf + got, want - got);
        if (n <= 0) {
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
                continue;
            }
            break;
        }
        got += (size_t)n;
    }
    return got;
}

/* Write timeout like the DLL's: 50 ms + 10 ms per byte. Returns bytes
 * written, or -1 if the port failed (unplugged). */
static long port_write(int fd, const unsigned char *buf, size_t len) {
    size_t done = 0;
    long deadline = now_ms() + 50 + 10 * (long)len;
    while (done < len) {
        ssize_t n = write(fd, buf + done, len - done);
        if (n > 0) {
            done += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n < 0 && errno == EAGAIN) {
            struct pollfd p;
            long wait = deadline - now_ms();
            if (wait <= 0) {
                break;
            }
            p.fd = fd;
            p.events = POLLOUT;
            p.revents = 0;
            if (poll(&p, 1, (int)wait) <= 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL))) {
                return -1;
            }
            continue;
        }
        return -1;
    }
    /* Windows' WriteFile returns once the bytes are out; write() returns
     * once they're queued. Wait for them, so the next purge can never
     * throw away part of a command (the app sends one byte per call). */
    if (done == len && tcdrain(fd) != 0 && errno != EINTR) {
        return -1;
    }
    return (long)done;
}

/* PurgeComm: drop stale bytes the rack sent that nobody read. (Nothing
 * unsent is ever waiting on the way out - port_write drains.) */
static void port_purge(int fd) {
    tcflush(fd, TCIFLUSH);
}

/* Open one port the way the DLL opens a COM port: exclusive, 115200 8N1,
 * raw. Returns the fd or -1. */
static int port_open(const char *path) {
    struct termios tio;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    /* Windows opens COM ports with no sharing; do the same so a second
     * program can't talk to the rack at the same time. */
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    ioctl(fd, TIOCEXCL);
    if (tcgetattr(fd, &tio) != 0) {
        close(fd);
        return -1;
    }
    cfmakeraw(&tio);
    cfsetispeed(&tio, B115200);
    cfsetospeed(&tio, B115200);
    tio.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | CSTOPB);
#ifdef CRTSCTS
    tio.c_cflag &= ~(tcflag_t)CRTSCTS;
#endif
    tio.c_cflag |= CS8 | CLOCAL | CREAD;
    tio.c_iflag &= ~(tcflag_t)(IXON | IXOFF | IXANY);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void port_close(int fd) {
    port_purge(fd);
    ioctl(fd, TIOCNXCL);
    close(fd);
}

/* Like GetCommModemStatus failing on a pulled USB cable. */
static int port_broken(int fd) {
    struct pollfd p;
    p.fd = fd;
    p.events = 0;
    p.revents = 0;
    if (fcntl(fd, F_GETFL) < 0) {
        return 1;
    }
    return poll(&p, 1, 0) > 0 && (p.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0;
}

static int reply_is_hello(const unsigned char *buf, size_t n) {
    return n >= 4 && memcmp(buf, HELLO_REPLY, 4) == 0;
}

/* Send the hello on a freshly opened port and see if a rack answers. */
static int port_is_rack(int fd) {
    unsigned char buf[32];
    port_purge(fd);
    if (port_write(fd, HELLO, sizeof(HELLO)) != (long)sizeof(HELLO)) {
        return 0;
    }
    sleep_ms(50);
    return reply_is_hello(buf, port_read(fd, buf, sizeof(buf)));
}

static void put_status(char *buf, long len, const char *text) {
    if (buf != NULL && len > 0) {
        snprintf(buf, (size_t)len, "%s", text);
    }
}

/* Try one candidate port; on success it becomes g_fd. */
static int try_port(const char *path) {
    int fd = port_open(path);
    if (fd < 0) {
        return 0;
    }
    if (port_is_rack(fd)) {
        g_fd = fd;
        return 1;
    }
    port_close(fd);
    return 0;
}

/* ttyS0..ttyS31 exist even with no hardware behind them - skip those
 * (otherwise each would cost a hello timeout). */
static int real_serial_port(const char *path) {
#ifdef TIOCGSERIAL
    struct serial_struct ss;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC), real;
    if (fd < 0) {
        return 0;
    }
    real = ioctl(fd, TIOCGSERIAL, &ss) == 0 && ss.type != PORT_UNKNOWN;
    close(fd);
    return real;
#else
    (void)path;
    return 0;
#endif
}

static int try_glob(const char *pattern) {
    glob_t g;
    size_t i;
    int found = 0;
    if (glob(pattern, 0, NULL, &g) != 0) {
        return 0;
    }
    /* ttyUSB10 after ttyUSB9: sort by length, then name. */
    for (i = 1; i < g.gl_pathc; i++) {
        size_t j = i;
        while (j > 0) {
            char *a = g.gl_pathv[j - 1], *b = g.gl_pathv[j];
            size_t la = strlen(a), lb = strlen(b);
            if (la < lb || (la == lb && strcmp(a, b) <= 0)) {
                break;
            }
            g.gl_pathv[j - 1] = b;
            g.gl_pathv[j] = a;
            j--;
        }
    }
    for (i = 0; i < g.gl_pathc && !found; i++) {
        if (strncmp(g.gl_pathv[i], "/dev/ttyS", 9) == 0 && !real_serial_port(g.gl_pathv[i])) {
            continue;
        }
        found = try_port(g.gl_pathv[i]);
    }
    globfree(&g);
    return found;
}

EXPORT long AutoConnectSDR(char *buf, long len) {
    int ok;
    pthread_mutex_lock(&g_lock);
    if (g_fd < 0) {
        const char *list = getenv("TRANSIT_PORTS");
        if (list != NULL && list[0] != '\0') {
            char copy[1024], *save = NULL, *path;
            snprintf(copy, sizeof(copy), "%s", list);
            for (path = strtok_r(copy, ":,", &save); path != NULL && g_fd < 0;
                 path = strtok_r(NULL, ":,", &save)) {
                try_port(path);
            }
        } else if (!try_glob("/dev/ttyUSB*") && !try_glob("/dev/ttyACM*")) {
            try_glob("/dev/ttyS*");
        }
    }
    ok = g_fd >= 0;
    put_status(buf, len, ok ? "Connected" : "DisConnected");
    pthread_mutex_unlock(&g_lock);
    return ok;
}

EXPORT long CheckConnection(char *buf, long len) {
    int ok = 0;
    pthread_mutex_lock(&g_lock);
    if (g_fd >= 0) {
        unsigned char reply[4];
        if (!port_broken(g_fd)) {
            port_purge(g_fd);
            if (port_write(g_fd, HELLO, sizeof(HELLO)) == (long)sizeof(HELLO)) {
                sleep_ms(20);
                ok = reply_is_hello(reply, port_read(g_fd, reply, sizeof(reply)));
            }
        }
        if (!ok) {
            port_close(g_fd);
            g_fd = -1;
        }
    }
    put_status(buf, len, ok ? "Connected" : "DisConnected");
    pthread_mutex_unlock(&g_lock);
    return ok;
}

EXPORT long DisconnectSDR(char *buf, long len) {
    (void)buf;
    (void)len;
    pthread_mutex_lock(&g_lock);
    if (g_fd >= 0) {
        port_close(g_fd);
        g_fd = -1;
    }
    pthread_mutex_unlock(&g_lock);
    return 0;
}

/* --------------------------------------------------------------- words */

#define MAX_WORDS 512
#define WORD_LEN 32

/* Split on whitespace and upper-case, like the DLL. Words longer than
 * WORD_LEN-1 can't be valid, so they're kept as a marker that never
 * matches anything. Returns the word count, or -1 if there are too many. */
static int split_words(const char *in, char words[][WORD_LEN]) {
    int n = 0;
    while (*in != '\0') {
        size_t k = 0;
        while (*in != '\0' && isspace((unsigned char)*in)) {
            in++;
        }
        if (*in == '\0') {
            break;
        }
        if (n == MAX_WORDS) {
            return -1;
        }
        while (*in != '\0' && !isspace((unsigned char)*in)) {
            if (k < WORD_LEN - 1) {
                words[n][k++] = (char)toupper((unsigned char)*in);
            } else {
                words[n][0] = '\x01'; /* too long: matches nothing */
            }
            in++;
        }
        words[n][k] = '\0';
        n++;
    }
    return n;
}

/* One-byte words: X#0, X#A..X#P are 00..10 (X#A..X#P are also the
 * addresses of units 1..16) and X#X is D0. Returns the byte or -1. */
static int token_value(const char *w) {
    if (w[0] != 'X' || w[1] != '#' || w[2] == '\0' || w[3] != '\0') {
        return -1;
    }
    if (w[2] == '0') {
        return 0x00;
    }
    if (w[2] >= 'A' && w[2] <= 'P') {
        return w[2] - 'A' + 1;
    }
    if (w[2] == 'X') {
        return 0xD0;
    }
    return -1;
}

/* X#1F..X#10F: a unit's frequency as two bytes (MHz, high byte first). */
static const unsigned short FREQ_MHZ[16] = {
    750, 859, 920, 1470, 1795, 2045, 2325, 2375,
    2450, 3375, 3550, 3725, 5250, 5450, 5650, 5850,
};

/* Returns the unit 1..16 a frequency word belongs to, or 0. */
static int freq_unit(const char *w) {
    char name[8];
    int u;
    for (u = 1; u <= 16; u++) {
        snprintf(name, sizeof(name), "X#%XF", (unsigned)u);
        if (strcmp(w, name) == 0) {
            return u;
        }
    }
    return 0;
}

/* Whole Signal Control frames by name (uplink / downlink, mode 1..3). */
static const struct {
    const char *name;
    unsigned char frame[12];
} NAMED[] = {
    {"X#UL1", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x00, 0x02, 0xD5, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL1", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x00, 0x03, 0x0C, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL1M2", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x01, 0x02, 0xD5, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL1M2", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x01, 0x03, 0x0C, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL1M3", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x02, 0x02, 0xD5, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL1M3", {0x7E, 0x7E, 0x02, 0x01, 0x05, 0x02, 0x03, 0x0C, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL2", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x00, 0x03, 0x3D, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL2", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x00, 0x03, 0x6A, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#UL2M2", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x01, 0x03, 0x3D, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL2M2", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x01, 0x03, 0x6A, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#UL2M3", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x02, 0x03, 0x3D, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL2M3", {0x7E, 0x7E, 0x02, 0x02, 0x05, 0x02, 0x03, 0x6A, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#UL3", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x00, 0x03, 0x79, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL3", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x00, 0x03, 0xAE, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL3M2", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x01, 0x03, 0x79, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL3M2", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x01, 0x03, 0xAE, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL3M3", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x02, 0x03, 0x79, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#DL3M3", {0x7E, 0x7E, 0x02, 0x03, 0x05, 0x02, 0x03, 0xAE, 0x02, 0x00, 0x0A, 0x0D}},
    {"X#UL5", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x00, 0x06, 0xD3, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL5", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x00, 0x07, 0x32, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL5M2", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x01, 0x06, 0xD3, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL5M2", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x01, 0x07, 0x32, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL5M3", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x02, 0x06, 0xD3, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL5M3", {0x7E, 0x7E, 0x02, 0x05, 0x05, 0x02, 0x07, 0x32, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL6", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x00, 0x07, 0x9E, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL6", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x00, 0x08, 0x5C, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL6M2", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x01, 0x07, 0x9E, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL6M2", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x01, 0x08, 0x5C, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL6M3", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x02, 0x07, 0x9E, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#DL6M3", {0x7E, 0x7E, 0x02, 0x06, 0x05, 0x02, 0x08, 0x5C, 0x03, 0x00, 0x0A, 0x0D}},
    {"X#UL7", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x00, 0x09, 0x06, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL7", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x00, 0x09, 0x15, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#UL7M2", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x01, 0x09, 0x06, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL7M2", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x01, 0x09, 0x15, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#UL7M3", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x02, 0x09, 0x06, 0x01, 0x00, 0x0A, 0x0D}},
    {"X#DL7M3", {0x7E, 0x7E, 0x02, 0x07, 0x05, 0x02, 0x09, 0x15, 0x01, 0x00, 0x0A, 0x0D}},
};

static const unsigned char *named_frame(const char *w) {
    size_t i;
    for (i = 0; i < sizeof(NAMED) / sizeof(NAMED[0]); i++) {
        if (strcmp(w, NAMED[i].name) == 0) {
            return NAMED[i].frame;
        }
    }
    return NULL;
}

/* A plain hex byte: the whole word must parse and be below 0x100. */
static int hex_byte(const char *w) {
    char *end;
    unsigned long v;
    errno = 0;
    v = strtoul(w, &end, 16);
    if (errno != 0 || end == w || *end != '\0' || v >= 0x100) {
        return -1;
    }
    return (int)v;
}

/* Safety check: a command that addresses a unit by word ("X#B" followed
 * by X#A..X#P = unit 1..16 - the first such pair counts) must not carry
 * another unit's frequency word (the last X#nF word counts). Same rule,
 * same corner cases as the Windows DLL (tests/transit_compat). */
static int blocked_by_safety(char words[][WORD_LEN], int n) {
    int unit = 0, freq = 0, i;
    for (i = 0; i + 1 < n && unit == 0; i++) {
        if (strcmp(words[i], "X#B") == 0) {
            int a = token_value(words[i + 1]);
            if (a >= 1 && a <= 16) {
                unit = a;
            }
        }
    }
    for (i = 0; i < n; i++) {
        int u = freq_unit(words[i]);
        if (u != 0) {
            freq = u;
        }
    }
    return unit != 0 && freq != 0 && freq != unit;
}

EXPORT long CommandTokens(char *in, char *out, long len) {
    static char words[MAX_WORDS][WORD_LEN];
    static const char *const fwd[4][2] = {{"00", "0"}, {"01", "1"}, {"02", "2"}, {"03", "3"}};
    static const char *const names[4] = {"X#0", "X#A", "X#B", "X#C"};
    char result[MAX_WORDS * 4 + 1];
    size_t used = 0;
    int n, i;

    pthread_mutex_lock(&g_lock);
    result[0] = '\0';
    n = in != NULL ? split_words(in, words) : 0;
    for (i = 0; i < n; i++) {
        const char *mapped = "??";
        int t = token_value(words[i]), k;
        if (t >= 0 && t < 4) { /* only X#0..X#C are shown */
            mapped = fwd[t][0];
        } else {
            for (k = 0; k < 4; k++) {
                if (strcmp(words[i], fwd[k][0]) == 0 || strcmp(words[i], fwd[k][1]) == 0) {
                    mapped = names[k];
                }
            }
        }
        used += (size_t)snprintf(result + used, sizeof(result) - used, "%s%s", i ? " " : "", mapped);
    }
    put_status(out, len, result);
    pthread_mutex_unlock(&g_lock);
    return 0;
}

EXPORT long SendCommandToSDR(char *cmd, long len) {
    static char words[MAX_WORDS][WORD_LEN];
    static unsigned char bytes[MAX_WORDS * 12];
    size_t nbytes = 0;
    long result;
    int n, i;

    (void)len; /* the DLL ignores it too: cmd is a C string */
    pthread_mutex_lock(&g_lock);
    if (g_fd < 0 || cmd == NULL) {
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    n = split_words(cmd, words);
    if (n < 0) {
        pthread_mutex_unlock(&g_lock);
        return -2;
    }
    if (blocked_by_safety(words, n)) {
        pthread_mutex_unlock(&g_lock);
        return -3;
    }
    for (i = 0; i < n; i++) {
        const unsigned char *frame;
        int v = token_value(words[i]), u;
        if (v >= 0) {
            bytes[nbytes++] = (unsigned char)v;
        } else if ((frame = named_frame(words[i])) != NULL) {
            memcpy(bytes + nbytes, frame, 12);
            nbytes += 12;
        } else if ((u = freq_unit(words[i])) != 0) {
            bytes[nbytes++] = (unsigned char)(FREQ_MHZ[u - 1] >> 8);
            bytes[nbytes++] = (unsigned char)(FREQ_MHZ[u - 1] & 0xFF);
        } else if ((v = hex_byte(words[i])) >= 0) {
            bytes[nbytes++] = (unsigned char)v;
        } else {
            pthread_mutex_unlock(&g_lock);
            return -2;
        }
    }
    if (nbytes == 0) {
        pthread_mutex_unlock(&g_lock);
        return 0;
    }
    port_purge(g_fd);
    result = port_write(g_fd, bytes, nbytes);
    pthread_mutex_unlock(&g_lock);
    return result;
}

/* --------------------------------------------------------------- password */

/* SHA-256 (FIPS 180-4), small and self-contained. */
typedef struct {
    uint32_t h[8];
    unsigned char block[64];
} Sha256;

static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(Sha256 *s, const unsigned char *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha256(const unsigned char *data, size_t len, unsigned char out[32]) {
    static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    Sha256 s;
    size_t padlen, i;
    uint64_t bits = (uint64_t)len * 8;
    memcpy(s.h, init, sizeof(init));
    while (len >= 64) {
        sha_block(&s, data);
        data += 64;
        len -= 64;
    }
    memcpy(s.block, data, len);
    padlen = (len < 56) ? 64 : 128;
    {
        unsigned char last[128];
        memset(last, 0, sizeof(last));
        memcpy(last, s.block, len);
        last[len] = 0x80;
        for (i = 0; i < 8; i++) {
            last[padlen - 1 - i] = (unsigned char)(bits >> (8 * i));
        }
        sha_block(&s, last);
        if (padlen == 128) {
            sha_block(&s, last + 64);
        }
    }
    for (i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(s.h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(s.h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(s.h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)s.h[i];
    }
}

#ifndef TRANSIT_PASSWORD_SHA256
#define TRANSIT_PASSWORD_SHA256 ""
#endif

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

EXPORT long ValidateDllPassword(const char *candidate) {
    static const char want_hex[] = TRANSIT_PASSWORD_SHA256;
    unsigned char want[32], got[32], diff = 0;
    int i;
    if (candidate == NULL || sizeof(want_hex) != 65) {
        return 0; /* no password built in: refuse everything */
    }
    for (i = 0; i < 32; i++) {
        int hi = hex_nibble(want_hex[i * 2]), lo = hex_nibble(want_hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return 0;
        }
        want[i] = (unsigned char)(hi << 4 | lo);
    }
    sha256((const unsigned char *)candidate, strlen(candidate), got);
    for (i = 0; i < 32; i++) {
        diff |= (unsigned char)(want[i] ^ got[i]);
    }
    return diff == 0;
}
