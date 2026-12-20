/* ecm-probe: hardware check for the field test (used by ecm-check.sh).
 * Never sends a channel command - only Transit's hello (the same one the
 * app sends to find the rack) and the sensors' Modbus read.
 *
 *   ecm-probe ports           serial ports found, and whether they can be opened
 *   ecm-probe rack            asks every port whether the rack answers (through libtransit.so)
 *   ecm-probe sensor PORT     reads the 4 temperature sensors on PORT for 3 s
 *   ecm-probe password        type a password: does this libtransit.so accept it?
 *
 * Close the app first - it keeps the rack and sensor ports open. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "connection.h"
#include "platform.h"
#include "sensor.h"
#include "serial_port.h"
#include "transit_dll.h"

static int list(char names[][16], int max) {
    int n = serial_list_ports(names, max);
    return n > max ? max : n;
}

static int cmd_ports(void) {
    char names[32][16];
    int n = list(names, 32), i;
    printf("serial ports found: %d\n", n);
    for (i = 0; i < n; i++) {
        int fd = open(names[i], O_RDWR | O_NOCTTY | O_NONBLOCK);
        if (fd >= 0) {
            printf("  %-14s opens OK\n", names[i]);
            close(fd);
        } else {
            printf("  %-14s CANNOT open: %s%s\n", names[i], strerror(errno),
                   errno == EACCES ? "  (not in the dialout group? log out/in after adding)" : "");
        }
    }
    if (n == 0) printf("  none - is the USB serial adapter plugged in? (see the adapter / brltty notes in the report)\n");
    return 0;
}

static int cmd_rack(void) {
    TransitDll dll;
    char names[32][16], buf[64];
    int n = list(names, 32), i, found = 0;
    if (!transit_dll_load(&dll, "lib/libtransit.so")) {
        char reason[200];
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, dll.last_error, 0, reason, sizeof(reason), NULL);
        printf("rack: cannot load lib/libtransit.so: %s\n", reason);
        return 1;
    }
    printf("rack: asking each port (hello only, no commands)\n");
    for (i = 0; i < n; i++) {
        setenv("TRANSIT_PORTS", names[i], 1);
        buf[0] = '\0';
        dll.auto_connect_sdr(buf, sizeof(buf));
        if (strcmp(buf, "Connected") == 0) {
            buf[0] = '\0';
            dll.check_connection(buf, sizeof(buf));
            printf("  %-14s RACK ANSWERS (check again: %s)\n", names[i], buf);
            dll.disconnect_sdr(buf, sizeof(buf));
            found++;
        } else {
            printf("  %-14s no answer (or busy - close the app first)\n", names[i]);
        }
    }
    unsetenv("TRANSIT_PORTS");
    buf[0] = '\0';
    dll.auto_connect_sdr(buf, sizeof(buf));
    printf("rack: automatic search (what the app does) -> %s\n", buf);
    dll.disconnect_sdr(buf, sizeof(buf));
    if (!found) printf("rack: NOT FOUND on any port\n");
    return found ? 0 : 1;
}

static int cmd_sensor(const char *port) {
    static Sensor s;
    int i, t;
    sensor_init(&s);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) sensor_set_unit_address(&s, i, SENSOR_UNIT_ADDR_DEFAULT[i]);
    if (!sensor_connect(&s, port, SENSOR_BAUD, SENSOR_PARITY, SENSOR_DATABITS)) {
        printf("sensors: cannot open %s: %s\n", port, strerror((int)GetLastError()));
        return 1;
    }
    for (t = 0; t < 300; t++) { /* 3 s at the app's 10 ms granularity */
        sensor_poll(&s);
        Sleep(10);
    }
    printf("sensors on %s (9600 8N1, Modbus function 04):\n", port);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        const SensorState *u = sensor_get_state(&s, i);
        if (u->has_reading) {
            printf("  BAY%d (address %d): %.1f C  %.1f %%RH\n", i + 1, sensor_get_unit_address(&s, i), u->temperature_c,
                   u->humidity_pct);
        } else {
            printf("  BAY%d (address %d): no reading - %d requests, last reply %u bytes%s\n", i + 1,
                   sensor_get_unit_address(&s, i), u->attempt_count, u->last_rx_len,
                   u->last_rx_len == 0 ? " (nothing answered)" : " (answered but not valid)");
        }
    }
    sensor_disconnect(&s);
    return 0;
}

static int cmd_password(void) {
    TransitDll dll;
    char pw[128];
    struct termios old, quiet;
    bool tty = tcgetattr(0, &old) == 0;
    if (!transit_dll_load(&dll, "lib/libtransit.so") || dll.validate_dll_password == NULL) {
        printf("password: lib/libtransit.so not loadable\n");
        return 1;
    }
    printf("password to test: ");
    fflush(stdout);
    if (tty) {
        quiet = old;
        quiet.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(0, TCSANOW, &quiet);
    }
    if (!fgets(pw, sizeof(pw), stdin)) pw[0] = '\0';
    if (tty) tcsetattr(0, TCSANOW, &old);
    pw[strcspn(pw, "\r\n")] = '\0';
    printf("\npassword: %s\n", (dll.validate_dll_password(pw) & 0xFF) ? "ACCEPTED" : "refused");
    memset(pw, 0, sizeof(pw));
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 2 && strcmp(argv[1], "ports") == 0) return cmd_ports();
    if (argc >= 2 && strcmp(argv[1], "rack") == 0) return cmd_rack();
    if (argc >= 3 && strcmp(argv[1], "sensor") == 0) return cmd_sensor(argv[2]);
    if (argc >= 2 && strcmp(argv[1], "password") == 0) return cmd_password();
    fprintf(stderr, "usage: ecm-probe ports | rack | sensor PORT | password\n");
    return 2;
}
