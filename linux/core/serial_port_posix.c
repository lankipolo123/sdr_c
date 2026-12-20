/* Linux version of src/serial_port.c (same header, same behaviour):
 * termios instead of DCB/COMMTIMEOUTS. Used for the temperature sensors'
 * Modbus port - the rack itself goes through libtransit.so.
 *
 *  - port names: "/dev/ttyUSB0" (or just "ttyUSB0").
 *  - opened exclusively (like Windows' no-sharing open): a port another
 *    program has open fails with ERROR_ACCESS_DENIED, which is what
 *    sensor_connect() retries on.
 *  - serial_read never blocks (returns what's already there, maybe 0).
 *  - DTR on, RTS off, 1 stop bit, no flow control - as on Windows.
 *  - port list: ttyUSB*, ttyACM*, real ttyS*, plus anything in
 *    $ECM_EXTRA_PORTS (':'-separated) listed first. */
#include "serial_port.h"

#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/serial.h>
#endif

static int fd_of(const SerialPort *sp) {
    return SHIM_FD_FROM_HANDLE(sp->handle);
}

static speed_t baud_constant(DWORD baud) {
    switch (baud) {
        case 1200: return B1200;
        case 2400: return B2400;
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
        case 230400: return B230400;
#ifdef B460800
        case 460800: return B460800;
#endif
#ifdef B921600
        case 921600: return B921600;
#endif
        default: return 0;
    }
}

static void fail_with(int err) {
    /* "in use by another program" reads as access denied, as on Windows */
    SetLastError((DWORD)((err == EBUSY || err == EWOULDBLOCK) ? ERROR_ACCESS_DENIED : err));
}

bool serial_open(SerialPort *sp, const char *port_name, DWORD baud, char parity, uint8_t data_bits) {
    char path[64];
    struct termios tio;
    speed_t speed = baud_constant(baud);
    int fd, bits;

    sp->handle = INVALID_HANDLE_VALUE;
    if (speed == 0) {
        SetLastError(EINVAL);
        return false;
    }
    snprintf(path, sizeof(path), "%s%s", strchr(port_name, '/') ? "" : "/dev/", port_name);
    fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fail_with(errno);
        return false;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 || tcgetattr(fd, &tio) != 0) {
        fail_with(errno);
        close(fd);
        return false;
    }
    ioctl(fd, TIOCEXCL);

    cfmakeraw(&tio);
    cfsetispeed(&tio, speed);
    cfsetospeed(&tio, speed);
    bits = (data_bits >= 5 && data_bits <= 8) ? data_bits : 8;
    tio.c_cflag &= ~(tcflag_t)(CSIZE | PARENB | PARODD | CSTOPB);
#ifdef CMSPAR
    tio.c_cflag &= ~(tcflag_t)CMSPAR;
#endif
#ifdef CRTSCTS
    tio.c_cflag &= ~(tcflag_t)CRTSCTS;
#endif
    tio.c_cflag |= (bits == 5 ? CS5 : bits == 6 ? CS6 : bits == 7 ? CS7 : CS8) | CLOCAL | CREAD;
    switch (parity) {
        case 'O': tio.c_cflag |= PARENB | PARODD; break;
        case 'E': tio.c_cflag |= PARENB; break;
#ifdef CMSPAR
        case 'M': tio.c_cflag |= PARENB | PARODD | CMSPAR; break;
        case 'S': tio.c_cflag |= PARENB | CMSPAR; break;
#endif
        default: break;
    }
    tio.c_iflag &= ~(tcflag_t)(IXON | IXOFF | IXANY);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        fail_with(errno);
        ioctl(fd, TIOCNXCL);
        close(fd);
        return false;
    }
    {
        int dtr = TIOCM_DTR, rts = TIOCM_RTS;
        ioctl(fd, TIOCMBIS, &dtr); /* both fail harmlessly on ports without modem lines */
        ioctl(fd, TIOCMBIC, &rts);
    }
    tcflush(fd, TCIOFLUSH);
    sp->handle = SHIM_HANDLE_FROM_FD(fd);
    return true;
}

void serial_close(SerialPort *sp) {
    if (serial_is_open(sp)) {
        ioctl(fd_of(sp), TIOCNXCL);
        close(fd_of(sp));
    }
    sp->handle = INVALID_HANDLE_VALUE;
}

bool serial_is_open(const SerialPort *sp) {
    return sp->handle != NULL && sp->handle != INVALID_HANDLE_VALUE;
}

/* Blocks until everything is written, like a Windows WriteFile with no
 * write timeout - but gives up after 2 s so a stuck adapter can't hang
 * the app. */
bool serial_write(SerialPort *sp, const uint8_t *data, DWORD len, DWORD *out_written) {
    DWORD done = 0;
    ULONGLONG give_up = GetTickCount64() + 2000;
    bool ok = serial_is_open(sp);
    while (ok && done < len) {
        ssize_t n = write(fd_of(sp), data + done, len - done);
        if (n > 0) {
            done += (DWORD)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && errno == EAGAIN && GetTickCount64() < give_up) {
            struct pollfd p;
            p.fd = fd_of(sp);
            p.events = POLLOUT;
            p.revents = 0;
            poll(&p, 1, 50);
        } else {
            SetLastError((DWORD)errno);
            ok = false;
        }
    }
    if (out_written) {
        *out_written = done;
    }
    return ok;
}

bool serial_read(SerialPort *sp, uint8_t *buf, DWORD buf_size, DWORD *out_len) {
    ssize_t n;
    if (out_len) {
        *out_len = 0;
    }
    if (!serial_is_open(sp)) {
        return false;
    }
    do {
        n = read(fd_of(sp), buf, buf_size);
    } while (n < 0 && errno == EINTR);
    if (n < 0) {
        if (errno == EAGAIN) {
            return true; /* nothing waiting - not an error */
        }
        SetLastError((DWORD)errno); /* e.g. EIO: adapter unplugged */
        return false;
    }
    if (out_len) {
        *out_len = (DWORD)n;
    }
    return true;
}

/* ttyS ports exist even when there's no hardware behind them; only list
 * the real ones. */
static bool real_ttyS(const char *path) {
#ifdef TIOCGSERIAL
    struct serial_struct ss;
    int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    bool real;
    if (fd < 0) {
        return errno == EBUSY; /* someone's using it, so it's real */
    }
    real = ioctl(fd, TIOCGSERIAL, &ss) == 0 && ss.type != PORT_UNKNOWN;
    close(fd);
    return real;
#else
    (void)path;
    return false;
#endif
}

static int add_glob(const char *pattern, bool check_real, char names[][16], int max_ports, int count) {
    glob_t g;
    size_t i;
    if (glob(pattern, 0, NULL, &g) != 0) {
        return count;
    }
    /* ttyUSB2 before ttyUSB10 */
    for (i = 1; i < g.gl_pathc; i++) {
        size_t j = i;
        while (j > 0) {
            char *a = g.gl_pathv[j - 1], *b = g.gl_pathv[j];
            size_t la = strlen(a), lb = strlen(b);
            if (la < lb || (la == lb && strcmp(a, b) <= 0)) break;
            g.gl_pathv[j - 1] = b;
            g.gl_pathv[j] = a;
            j--;
        }
    }
    for (i = 0; i < g.gl_pathc; i++) {
        if (strlen(g.gl_pathv[i]) >= 16 || (check_real && !real_ttyS(g.gl_pathv[i]))) {
            continue;
        }
        if (count < max_ports) {
            snprintf(names[count], 16, "%s", g.gl_pathv[i]);
        }
        count++;
    }
    globfree(&g);
    return count;
}

int serial_list_ports(char names[][16], int max_ports) {
    int count = 0;
    const char *extra = getenv("ECM_EXTRA_PORTS"); /* e.g. "/dev/ttyAMA0:/dev/rfcomm0" - odd devices, tests */
    if (extra != NULL) {
        char copy[256], *save = NULL, *p;
        snprintf(copy, sizeof(copy), "%s", extra);
        for (p = strtok_r(copy, ":,", &save); p != NULL; p = strtok_r(NULL, ":,", &save)) {
            if (strlen(p) < 16) {
                if (count < max_ports) snprintf(names[count], 16, "%s", p);
                count++;
            }
        }
    }
    count = add_glob("/dev/ttyUSB*", false, names, max_ports, count);
    count = add_glob("/dev/ttyACM*", false, names, max_ports, count);
    count = add_glob("/dev/ttyS*", true, names, max_ports, count);
    return count;
}
