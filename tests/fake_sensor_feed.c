/* TEST-ONLY fake for the background sensor service - NEVER shipped.
 *
 * Publishes made-up BAY 1-4 temperatures into the same shared memory
 * block ECMControllerSensorService.exe uses (sensor_shared.c), so the GUI
 * shows them exactly as it would real readings - no change to the app,
 * no real sensors or COM port needed. Lets the AVG TEMP tiers, the
 * temperature alarm sound and the kill switch be tested under Wine.
 *
 * Reads fake_temps.ini in the current directory twice a second:
 *   [temps]
 *   bay1=26.5   (C; give all four the same value to set the average)
 *   bay2=26.5
 *   bay3=26.5
 *   bay4=26.5
 *   run=1       (0 = exit)
 *
 * Build (console, x64):
 *   x86_64-w64-mingw32-gcc -std=c99 -O2 -Isrc -o fake_sensor_feed.exe \
 *     tests/fake_sensor_feed.c src/sensor_shared.c src/sensor.c src/modbus.c src/serial_port.c -ladvapi32 -lsetupapi
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "sensor_shared.h"

static float read_temp(const char *path, const char *key) {
    char buf[32];
    GetPrivateProfileStringA("temps", key, "26.5", buf, sizeof(buf), path);
    return (float)atof(buf);
}

int main(void) {
    SensorShared sh;
    char path[MAX_PATH];
    int i;

    GetCurrentDirectoryA(sizeof(path) - 20, path);
    lstrcatA(path, "\\fake_temps.ini");
    ZeroMemory(&sh, sizeof(sh));
    if (!sensor_shared_open_writer(&sh)) {
        printf("could not create the shared memory block\n");
        return 1;
    }
    printf("publishing fake temps from %s\n", path);
    fflush(stdout);
    while (GetPrivateProfileIntA("temps", "run", 1, path) != 0) {
        for (i = 0; i < SENSOR_MAX_UNITS; i++) {
            char key[8];
            wsprintfA(key, "bay%d", i + 1);
            sh.view->unit_addr[i] = (uint8_t)(i + 1);
            sh.view->online[i] = TRUE;
            sh.view->has_reading[i] = TRUE;
            sh.view->temperature_c[i] = read_temp(path, key);
            sh.view->humidity_pct[i] = 45.0f;
        }
        sh.view->heartbeat_tick = GetTickCount();
        Sleep(500);
    }
    sensor_shared_close(&sh);
    return 0;
}
