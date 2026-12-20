/* TEST-ONLY: runs the shared (non-screen) code through the same steps on
 * Windows and on Linux and prints everything it sees. run_tests.sh builds
 * it both ways (Windows copy runs under Wine) and the two outputs must be
 * identical - proof the Linux layer behaves like Windows. Lines starting
 * with "platform:" are allowed to differ (OS error texts).
 *
 * Covers: INI files, string/format helpers, Modbus frames, the channel
 * command queue -> Transit byte translation (with an in-process fake
 * Transit), sensor shared memory, and the weekly sensor CSV log. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "channels.h"
#include "connection.h"
#include "modbus.h"
#include "platform.h"
#include "protocol.h"
#include "sensor.h"
#include "sensor_log.h"
#include "sensor_shared.h"

/* ------------------------------------------------------------ helpers */

static void app_file(char *out, const char *name) {
    char *slash;
    GetModuleFileNameA(NULL, out, MAX_PATH);
    slash = strrchr(out, PATH_SEP);
    if (slash) slash[1] = '\0';
    lstrcatA(out, name);
}

/* Prints a text file with \r removed; lines starting with a date have the
 * time stamp masked. */
static void print_file(const char *label, const char *path) {
    FILE *f = fopen(path, "rb");
    char line[512];
    printf("--- %s\n", label);
    if (!f) {
        printf("(missing)\n");
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        char *cr = strchr(line, '\r');
        if (cr) memmove(cr, cr + 1, strlen(cr));
        if (line[0] >= '0' && line[0] <= '9' && strlen(line) > 19 && line[4] == '-') {
            printf("<time>%s", line + 19);
        } else {
            printf("%s", line);
        }
    }
    fclose(f);
}

/* ---------------------------------------------------------------- INI */

static void test_ini(void) {
    char path[MAX_PATH + 32], buf[64];
    FILE *f;
    app_file(path, "core_check_test.ini");
    f = fopen(path, "wb");
    fputs("; a comment\r\n[Main]\r\nName = Hello World \r\nQuoted=\"  spaced  \"\r\nNum=42\r\nNeg=-7\r\n"
          "Bad=abc\r\nBig=3000000000\r\n\r\n[Other]\r\nname=second\r\n", f);
    fclose(f);

    printf("== ini\n");
#define GS(sec, key, def, size) \
    do { \
        DWORD n = GetPrivateProfileStringA(sec, key, def, buf, size, path); \
        printf("get %s/%s -> %lu [%s]\n", sec, key, (unsigned long)n, buf); \
    } while (0)
    GS("Main", "Name", "", sizeof(buf));
    GS("main", "NAME", "", sizeof(buf));
    GS("Main", "Quoted", "", sizeof(buf));
    GS("Main", "Missing", "dflt", sizeof(buf));
    GS("Nope", "Name", "x", sizeof(buf));
    GS("Other", "name", "", sizeof(buf));
    GS("Main", "Name", "", 5);
    printf("int Num %d\n", (int)GetPrivateProfileIntA("Main", "Num", -1, path));
    printf("int Neg %d\n", (int)GetPrivateProfileIntA("Main", "Neg", -1, path));
    printf("int Bad %d\n", (int)GetPrivateProfileIntA("Main", "Bad", -1, path));
    printf("int Big %u\n", (unsigned)GetPrivateProfileIntA("Main", "Big", -1, path));
    printf("int Missing %d\n", (int)GetPrivateProfileIntA("Main", "Missing", -1, path));

    WritePrivateProfileStringA("Main", "Num", "43", path);
    WritePrivateProfileStringA("Other", "Added", "yes", path);
    WritePrivateProfileStringA("Third", "k", "v", path);
    WritePrivateProfileStringA("Other", "name", NULL, path);
    WritePrivateProfileStringA("Fourth", "a", "1", path);
    WritePrivateProfileStringA("Fourth", NULL, NULL, path);
    GS("Main", "Num", "", sizeof(buf));
    GS("Other", "Added", "", sizeof(buf));
    GS("Other", "name", "gone", sizeof(buf));
    GS("Third", "k", "", sizeof(buf));
    GS("Fourth", "a", "gone", sizeof(buf));
    print_file("ini file now", path);
    /* a brand-new file */
    app_file(path, "core_check_new.ini");
    remove(path);
    WritePrivateProfileStringA("S", "k", "v", path);
    WritePrivateProfileStringA("S", "k2", "v2", path);
    GS("S", "k2", "", sizeof(buf));
    print_file("new ini file", path);
#undef GS
}

/* ------------------------------------------------------------ strings */

static void test_strings(void) {
    char buf[32];
    printf("== strings\n");
    lstrcpynA(buf, "abcdef", 4);
    printf("lstrcpynA 4 [%s]\n", buf);
    lstrcpynA(buf, "ab", 10);
    printf("lstrcpynA 10 [%s]\n", buf);
    wsprintfA(buf, "%02X|%lu|%d.%d|%s|%c", 0x7E, (unsigned long)4000000000UL, 21, 5, "x", 'Q');
    printf("wsprintfA [%s] len %d\n", buf, lstrlenA(buf));
    printf("lstrcmpiA %d %d\n", lstrcmpiA("Connected", "CONNECTED") == 0, lstrcmpiA("a", "b") < 0);
}

/* ------------------------------------------------------------- modbus */

static void test_modbus(void) {
    ModbusFrame fr;
    ModbusReading rd;
    uint16_t used = 0;
    uint8_t reply[9] = {0x01, 0x04, 0x04, 0x01, 0x07, 0x02, 0x3A, 0, 0};
    uint16_t crc;
    int i;
    printf("== modbus\n");
    modbus_build_read_input_registers(&fr, 1, SENSOR_START_REGISTER, SENSOR_REGISTER_COUNT);
    printf("request");
    for (i = 0; i < fr.len; i++) printf(" %02X", fr.data[i]);
    crc = modbus_crc16(reply, 7);
    reply[7] = (uint8_t)(crc & 0xFF);
    reply[8] = (uint8_t)(crc >> 8);
    printf("\nparse %d", (int)modbus_parse_read_input_registers_response(reply, 9, &rd, &used));
    printf(" regs %u %u used %u\n", rd.registers[0], rd.registers[1], used);
}

/* --------------------------------------------- channels via fake Transit */

static uint8_t g_wire[512];
static int g_wire_len;

static long fake_status(char *buf, long len) {
    lstrcpynA(buf, "Connected", (int)len);
    return 0;
}
static long fake_tokens(char *in, char *out, long len) {
    const char *t = "??";
    if (strcmp(in, "00") == 0) t = "X#0";
    if (strcmp(in, "01") == 0) t = "X#A";
    if (strcmp(in, "02") == 0) t = "X#B";
    if (strcmp(in, "03") == 0) t = "X#C";
    lstrcpynA(out, t, (int)len);
    return 0;
}
static long fake_send(char *cmd, long len) {
    int v = -1;
    (void)len;
    if (strcmp(cmd, "X#0") == 0) v = 0;
    else if (strcmp(cmd, "X#A") == 0) v = 1;
    else if (strcmp(cmd, "X#B") == 0) v = 2;
    else if (strcmp(cmd, "X#C") == 0) v = 3;
    else v = (int)strtoul(cmd, NULL, 16);
    if (g_wire_len < (int)sizeof(g_wire)) g_wire[g_wire_len++] = (uint8_t)v;
    return 1;
}

static void on_tx(const uint8_t *data, uint8_t len, void *ctx) {
    int i;
    (void)ctx;
    printf("  frame");
    for (i = 0; i < len; i++) printf(" %02X", data[i]);
    printf("\n");
}
static void on_error(const char *msg, void *ctx) {
    (void)ctx;
    if (strncmp(msg, "Transit", 7) == 0) {
        printf("platform: error %s\n", msg);
    } else {
        printf("  error %s\n", msg);
    }
}
static void tx_hook(int index, long code) {
    printf("  sent ch%d code %ld\n", index + 1, code);
}

/* Lets the queue send everything (it waits CHANNEL_SEND_SETTLE_MS between frames). */
static void drain(const char *what) {
    int quiet = 0, before;
    printf("-> %s\n", what);
    while (quiet < 50) {
        before = g_wire_len;
        channels_poll();
        Sleep(10);
        quiet = g_wire_len == before ? quiet + 1 : 0;
    }
}

static void show_channel(int i) {
    const ChannelState *c = channels_get(i);
    printf("  ch%d out=%d level=%d mode=%d band=%d eff(mode=%d band=%d level=%d out=%d) freq=%d bw=%d last=[%s]\n",
           i + 1, c->output_on, c->level, c->mode, c->band, channel_effective_mode(i), channel_effective_band(i),
           channel_effective_level(i), channel_effective_output_on(i),
           channel_band_freq_mhz(i, channel_effective_band(i)),
           channel_band_bandwidth_mhz(i, channel_effective_band(i)), c->last_command);
}

static void test_channels(void) {
    static Connection conn;
    ConnectionCallbacks cb;
    int i;
    printf("== channels\n");
    memset(&cb, 0, sizeof(cb));
    cb.on_raw_tx = on_tx;
    cb.on_error = on_error;
    conn_init(&conn, cb);
    printf("connect without library -> %d\n", conn_connect(&conn, "", 0, 'N', 8));

    conn.dll.handle = (HMODULE)&conn; /* "loaded": the fake Transit below */
    conn.dll.auto_connect_sdr = fake_status;
    conn.dll.check_connection = fake_status;
    conn.dll.disconnect_sdr = fake_status;
    conn.dll.command_tokens = fake_tokens;
    conn.dll.send_command_to_sdr = fake_send;
    printf("connect -> %d\n", conn_connect(&conn, "", 0, 'N', 8));
    channels_init(&conn);
    channels_set_tx_hook(tx_hook);

    channel_set_level(0, LEVEL_HIGH);
    drain("ch1 HIGH");
    channel_set_level(1, LEVEL_LOW);
    channel_set_mode(2, PROTO_MODE_LINEAR_SWEEP);
    drain("ch2 LOW, ch3 sweep");
    printf("band ch1 UL -> %d\n", channel_set_band(0, BAND_UL));
    printf("band ch6 DL -> %d\n", channel_set_band(5, BAND_DL));
    printf("band ch7 UL -> %d\n", channel_set_band(6, BAND_UL));
    printf("band ch4 UL -> %d\n", channel_set_band(3, BAND_UL));
    drain("bands");
    channel_set_mode(0, PROTO_MODE_SINGLE);
    drain("ch1 CW");
    channel_turn_output_off(1);
    channel_set_level(15, LEVEL_MEDIUM);
    channel_set_level(2, LEVEL_OFF);
    drain("ch2 off, ch16 MEDIUM, ch3 level off");
    channel_turn_output_on(1);
    drain("ch2 on");
    for (i = 0; i < MAX_CHANNELS; i++) show_channel(i);
    printf("wire (%d bytes):", g_wire_len);
    for (i = 0; i < g_wire_len; i++) printf(" %02X", g_wire[i]);
    printf("\n");
    conn_disconnect(&conn);
    printf("connected after disconnect -> %d\n", conn_is_connected(&conn));
}

/* --------------------------------------------------- sensor shared mem */

static void test_shared(void) {
    static Sensor src, dst;
    SensorShared w, r;
    int i;
    printf("== sensor shared memory\n");
    sensor_init(&src);
    sensor_init(&dst);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        sensor_set_unit_address(&src, i, (uint8_t)(10 + i));
        src.units[i].online = i != 2;
        src.units[i].has_reading = i != 2;
        src.units[i].temperature_c = 20.5f + (float)i;
        src.units[i].humidity_pct = 40.25f + (float)i;
    }
    printf("reader before writer -> %d\n", sensor_shared_open_reader(&r));
    printf("writer -> %d\n", sensor_shared_open_writer(&w));
    printf("reader -> %d\n", sensor_shared_open_reader(&r));
    printf("fresh before publish -> %d\n", sensor_shared_read_if_fresh(&r, &dst));
    sensor_shared_publish(&w, &src);
    printf("fresh after publish -> %d\n", sensor_shared_read_if_fresh(&r, &dst));
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        printf("  unit%d addr=%d online=%d reading=%d t=%.2f rh=%.2f\n", i + 1, sensor_get_unit_address(&dst, i),
               dst.units[i].online, dst.units[i].has_reading, dst.units[i].temperature_c, dst.units[i].humidity_pct);
    }
    sensor_shared_close(&r);
    sensor_shared_close(&w);
}

/* ---------------------------------------------------------- sensor log */

static void test_sensor_log(void) {
    static Sensor s;
    char csv[MAX_PATH + 32], state[MAX_PATH + 32];
    FILETIME now;
    ULARGE_INTEGER n, saved;
    int i;
    printf("== sensor log\n");
    get_sensor_log_path(csv);
    app_file(state, "sensor_log_state.ini");
    remove(csv);
    remove(state);
    sensor_init(&s);
    s.units[0].has_reading = true;
    s.units[0].temperature_c = 23.4f;
    s.units[0].humidity_pct = 55.6f;
    s.units[3].has_reading = true;
    s.units[3].temperature_c = 31.0f;
    s.units[3].humidity_pct = 47.9f;

    sensor_log_load_state();
    print_file("after first start", csv);
    for (i = 0; i < 600; i++) sensor_log_tick(&s);
    sensor_log_load_state(); /* like a restart: must not start a new week */
    for (i = 0; i < 600; i++) sensor_log_tick(&s);
    print_file("after 2 x 600 ticks", csv);

    GetSystemTimeAsFileTime(&now);
    n.LowPart = (uint32_t)now.dwLowDateTime;
    n.HighPart = (uint32_t)now.dwHighDateTime;
    saved.LowPart = GetPrivateProfileIntA("SensorLog", "WeekStartLow", 0, state);
    saved.HighPart = GetPrivateProfileIntA("SensorLog", "WeekStartHigh", 0, state);
    printf("week start saved, within 60 s of now: %d\n",
           n.QuadPart >= saved.QuadPart && n.QuadPart - saved.QuadPart < 600000000ULL);

    /* a week-old start: the next tick must clear the log */
    saved.QuadPart -= 7ULL * 24 * 3600 * 10000000ULL;
    {
        char v[24];
        wsprintfA(v, "%lu", (unsigned long)saved.LowPart);
        WritePrivateProfileStringA("SensorLog", "WeekStartLow", v, state);
        wsprintfA(v, "%lu", (unsigned long)saved.HighPart);
        WritePrivateProfileStringA("SensorLog", "WeekStartHigh", v, state);
    }
    sensor_log_load_state();
    sensor_log_tick(&s);
    print_file("after a week", csv);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    test_ini();
    test_strings();
    test_modbus();
    test_channels();
    test_shared();
    test_sensor_log();
    printf("== done\n");
    return 0;
}
