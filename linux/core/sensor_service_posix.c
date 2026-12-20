/* ECM Controller Sensor Logger for Linux - the same job as
 * src/sensor_service.c on Windows: keeps the temperature sensors' port
 * open all the time (app open or not), writes the weekly BAY1-4 CSV log
 * (sensor_log.c) and publishes live readings to the app through shared
 * memory (sensor_shared.c). Same shared code, same 100 ms loop; runs as a
 * systemd user service instead of a Windows service.
 *
 *   ecm-sensor-service              run in the foreground (Ctrl+C stops)
 *   ecm-sensor-service --install    install + start as a systemd user service
 *   ecm-sensor-service --uninstall  stop + remove it
 *
 * The sensor port comes from the app's settings ([Sensor] Port in
 * ECMController.ini next to the app, or in $ECM_DATA_DIR), re-read every
 * retry like on Windows. One difference: with no port saved, Windows
 * tries COM1; here it waits, because guessing /dev/ttyUSB0 could take the
 * rack's own adapter away from the app. */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "sensor.h"
#include "sensor_log.h"
#include "sensor_shared.h"
#include "serial_port.h"

#define UNIT_NAME "ecm-controller-sensor.service"

static volatile sig_atomic_t g_stop;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void get_gui_ini_path(char *path /* at least MAX_PATH + 20 bytes */) {
    char *slash;
    GetModuleFileNameA(NULL, path, MAX_PATH);
    slash = strrchr(path, PATH_SEP);
    if (slash) {
        slash[1] = '\0';
    } else {
        path[0] = '\0';
    }
    lstrcatA(path, "ECMController.ini");
}

static void read_configured_sensor_port(char *port_out, int port_out_size) {
    char ini_path[MAX_PATH + 20];
    get_gui_ini_path(ini_path);
    GetPrivateProfileStringA("Sensor", "Port", "", port_out, (DWORD)port_out_size, ini_path);
}

static void run_sensor_loop(void) {
    Sensor sensor;
    SensorShared shared;
    char port[16];
    char last_port[16];
    DWORD last_connect_attempt;
    int publish_counter, i;
    bool have_shared, first_try = true;

    sensor_init(&sensor);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        sensor_set_unit_address(&sensor, i, SENSOR_UNIT_ADDR_DEFAULT[i]);
    }
    have_shared = sensor_shared_open_writer(&shared);
    printf(have_shared ? "Shared memory published for the app.\n"
                       : "WARNING: could not open shared memory - the app's live view won't work, logging still will.\n");
    sensor_log_load_state();

    last_connect_attempt = 0;
    publish_counter = 0;
    last_port[0] = '\0';

    while (!g_stop) {
        if (!sensor_is_connected(&sensor)) {
            DWORD now = GetTickCount();
            if (first_try || now - last_connect_attempt >= 5000) {
                first_try = false;
                last_connect_attempt = now;
                read_configured_sensor_port(port, sizeof(port));
                if (port[0] == '\0') {
                    if (last_port[0] != '-') {
                        printf("No sensor port saved yet (set it in the app) - waiting.\n");
                        lstrcpynA(last_port, "-", sizeof(last_port));
                    }
                } else {
                    if (lstrcmpA(port, last_port) != 0) {
                        printf("Connecting to %s...\n", port);
                        lstrcpynA(last_port, port, sizeof(last_port));
                    }
                    sensor_connect(&sensor, port, SENSOR_BAUD, SENSOR_PARITY, SENSOR_DATABITS);
                    if (sensor_is_connected(&sensor)) {
                        printf("Connected.\n");
                    }
                }
                fflush(stdout);
            }
        }

        sensor_poll(&sensor);

        publish_counter++;
        if (have_shared && publish_counter >= 10) { /* ~1 s */
            publish_counter = 0;
            sensor_shared_publish(&shared, &sensor);
        }

        sensor_log_tick(&sensor);
        Sleep(100);
    }

    sensor_disconnect(&sensor);
    if (have_shared) {
        sensor_shared_close(&shared);
    }
    printf("Stopped.\n");
}

static int unit_path(char *out, size_t size) {
    const char *home = getenv("HOME");
    const char *cfg = getenv("XDG_CONFIG_HOME");
    if (cfg != NULL && cfg[0] == '/') {
        return snprintf(out, size, "%s/systemd/user/%s", cfg, UNIT_NAME) < (int)size;
    }
    if (home == NULL || home[0] == '\0') {
        return 0;
    }
    return snprintf(out, size, "%s/.config/systemd/user/%s", home, UNIT_NAME) < (int)size;
}

static int do_install(void) {
    char unit[MAX_PATH], exe[MAX_PATH], dir[MAX_PATH], cmd[MAX_PATH * 2];
    const char *data_dir = getenv("ECM_DATA_DIR");
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    FILE *f;
    if (n <= 0 || !unit_path(unit, sizeof(unit))) {
        fprintf(stderr, "Could not work out where to install the service.\n");
        return 1;
    }
    exe[n] = '\0';
    snprintf(dir, sizeof(dir), "%s", unit);
    *strrchr(dir, '/') = '\0';
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", dir);
    if (system(cmd) != 0 || (f = fopen(unit, "w")) == NULL) {
        fprintf(stderr, "Could not write %s\n", unit);
        return 1;
    }
    fprintf(f, "[Unit]\nDescription=ECM Controller Sensor Logger\n\n[Service]\nExecStart=%s\n", exe);
    if (data_dir != NULL && data_dir[0] != '\0') {
        fprintf(f, "Environment=ECM_DATA_DIR=%s\n", data_dir);
    }
    fprintf(f, "Restart=always\nRestartSec=5\n\n[Install]\nWantedBy=default.target\n");
    fclose(f);
    if (system("systemctl --user daemon-reload") != 0 ||
        system("systemctl --user enable --now " UNIT_NAME) != 0) {
        fprintf(stderr, "Wrote %s but systemctl could not start it.\n", unit);
        return 1;
    }
    printf("Installed and started (%s).\n", UNIT_NAME);
    /* user services stop at logout unless "lingering" is on - the Windows
     * service keeps running with nobody logged in, so ask for the same */
    if (system("loginctl enable-linger \"$(id -un)\" 2>/dev/null") == 0) {
        printf("It keeps running after you log out too.\n");
    } else {
        printf("Note: it stops when you log out. To keep it running: sudo loginctl enable-linger $USER\n");
    }
    return 0;
}

static int do_uninstall(void) {
    char unit[MAX_PATH];
    if (system("systemctl --user disable --now " UNIT_NAME " 2>/dev/null") != 0) {
        /* not installed or already stopped - still remove the file */
    }
    if (unit_path(unit, sizeof(unit))) {
        unlink(unit);
    }
    if (system("systemctl --user daemon-reload 2>/dev/null") != 0) {
        /* nothing more to do */
    }
    printf("Removed.\n");
    return 0;
}

int main(int argc, char **argv) {
    struct sigaction sa;
    if (argc > 1 && strcmp(argv[1], "--install") == 0) {
        return do_install();
    }
    if (argc > 1 && strcmp(argv[1], "--uninstall") == 0) {
        return do_uninstall();
    }
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    printf("ECM Controller Sensor Logger - running (Ctrl+C to stop).\n");
    fflush(stdout);
    run_sensor_loop();
    return 0;
}
