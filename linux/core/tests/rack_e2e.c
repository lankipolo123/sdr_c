/* TEST-ONLY (Linux): the app's channel code talking to a (fake) rack
 * through the real libtransit.so over a virtual serial cable. Prints the
 * frames the app sent; run_tests.sh checks the rack received exactly
 * those bytes, then switches the rack off and checks the app notices.
 * Needs lib/libtransit.so next to this program and TRANSIT_PORTS set. */
#include <stdio.h>
#include <string.h>
#include "channels.h"
#include "connection.h"
#include "platform.h"

static int g_frames;

static void on_tx(const uint8_t *data, uint8_t len, void *ctx) {
    int i;
    (void)ctx;
    for (i = 0; i < len; i++) printf("%02X ", data[i]);
    g_frames++;
}
static void on_error(const char *msg, void *ctx) {
    (void)ctx;
    fprintf(stderr, "error: %s\n", msg);
}
static void on_changed(bool connected, void *ctx) {
    (void)ctx;
    fprintf(stderr, "connected: %d\n", connected);
}
static void drain(int want_frames) {
    int i;
    for (i = 0; i < 400 && g_frames < want_frames; i++) {
        channels_poll();
        Sleep(10);
    }
}

int main(int argc, char **argv) {
    static Connection conn;
    ConnectionCallbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.on_raw_tx = on_tx;
    cb.on_error = on_error;
    cb.on_connected_changed = on_changed;
    conn_init(&conn, cb);
    if (!conn_connect(&conn, "", 0, 'N', 8)) {
        return 1;
    }
    channels_init(&conn);
    channel_set_level(0, LEVEL_HIGH);            /* output on + signal control */
    channel_set_mode(2, PROTO_MODE_LINEAR_SWEEP);
    channel_set_level(15, LEVEL_MEDIUM);
    drain(5);
    channel_set_band(0, BAND_DL);
    channel_turn_output_off(15);
    drain(7);
    printf("\n");
    fflush(stdout);
    Sleep(500);
    if (argc > 1) { /* the test script switches the rack off, then we check */
        FILE *f = fopen(argv[1], "w");
        if (f) fclose(f);
        conn_poll(&conn);
        fprintf(stderr, "after rack off: connected=%d\n", conn_is_connected(&conn));
    }
    return 0;
}
