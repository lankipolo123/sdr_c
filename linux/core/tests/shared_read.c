/* TEST-ONLY (Linux): what the app sees from the sensor service - opens
 * the shared memory the way the app does and prints each BAY unit. */
#include <stdio.h>
#include "sensor_shared.h"

int main(void) {
    static Sensor s;
    SensorShared sh;
    int i;
    sensor_init(&s);
    if (!sensor_shared_open_reader(&sh)) {
        printf("no service\n");
        return 1;
    }
    if (!sensor_shared_read_if_fresh(&sh, &s)) {
        printf("stale\n");
        return 1;
    }
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        const SensorState *u = sensor_get_state(&s, i);
        if (u->has_reading) {
            printf("BAY%d %s %.1f C %.1f %%\n", i + 1, u->online ? "online" : "offline", u->temperature_c, u->humidity_pct);
        } else {
            printf("BAY%d %s no reading\n", i + 1, u->online ? "online" : "offline");
        }
    }
    sensor_shared_close(&sh);
    return 0;
}
