/* What every control does - ported function by function from src/main.c
 * (same names where possible, same log lines, same settings keys), with
 * GTK dialogs where Windows used dialog resources. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app.h"

Connection g_conn;
Sensor g_sensor;
SensorShared g_sensor_shared;
bool g_light_mode, g_sound_enabled = true;
bool g_kill_switch_tripped[MAX_CHANNELS];
bool g_channel_selected[MAX_CHANNELS];
bool g_bulk_select_mode;
int g_bulk_last_power_action = BULK_POWER_NONE;
bool g_spectrum_show_all = true;
int g_spectrum_unit;
char g_company_name[48] = "HELIX DEFENSE";
GdkPixbuf *g_custom_logo;
char g_conn_status[24] = "Disconnected", g_sensor_status[24] = "Disconnected";
char g_ch_status[MAX_CHANNELS][24], g_ch_uptime[MAX_CHANNELS][24], g_ch_freq[MAX_CHANNELS][24];
bool g_highest_temp_today_valid;
float g_highest_temp_today_c;
int g_highest_temp_today_bay = -1;
static int g_highest_temp_today_day, g_highest_temp_today_month, g_highest_temp_today_year;
struct TxHist g_tx_history[TX_HISTORY_LEN];
int g_tx_count, g_tx_next;

const char *const LEVEL_LABELS[4] = {"Off", "Low", "Mid", "High"};
const char *const TEMP_TIER_NAMES[5] = {"OPTIMAL", "NORMAL", "LOW ALERT", "WARNING", "CRITICAL"};
static const char *const BAND_STORE_NAMES[3] = {"FL", "UL", "DL"};

static ULONGLONG g_channel_uptime_base_seconds[MAX_CHANNELS];
static ULONGLONG g_channel_on_since_ms[MAX_CHANNELS];
static bool g_channel_on_prev[MAX_CHANNELS];
typedef struct {
    ULONGLONG seconds;
    char date[12];
} UptimeSession;
static UptimeSession g_session_history[MAX_CHANNELS][SESSION_HISTORY_LEN];
static int g_session_count[MAX_CHANNELS];
static int g_uptime_tick_counter;
static bool g_launch_power_on_done, g_was_connected, g_expected_disconnect, g_link_dropped;
static GtkWidget *g_drop_alarm, *g_log_view, *g_templog_view, *g_uptime_view;
static long g_tx_last_code[MAX_CHANNELS];
static bool g_tx_seen[MAX_CHANNELS];
static int g_band_ui_shown[MAX_CHANNELS];
static int g_temp_tier = -1;

static void save_last_state_to_ini(void);
static void on_reset_to_default_clicked(void);
static void ui_refresh_all_channels(void);
static void ui_invalidate_all_channel_cache(void);
static void set_channel_controls_enabled(bool enabled);
static void ui_update_all_select_checkbox_visibility(void);
static void save_sensor_port(void);
static void record_session(int idx, ULONGLONG seconds);

/* ------------------------------------------------------ small helpers */
void ui_dirty(void) {
    if (g_page) gtk_widget_queue_draw(g_page);
}

int temp_tier_for(float avg_c) {
    if (avg_c >= 40.0f) return 4;
    if (avg_c >= 35.0f) return 3;
    if (avg_c >= 32.0f) return 2;
    if (avg_c >= 28.0f) return 1;
    return 0;
}

Rgb temp_tier_color(int tier) {
    switch (tier) {
        case 4: return RGB8(0xEF, 0x44, 0x44);
        case 3: return RGB8(0xF9, 0x73, 0x16);
        case 2: return RGB8(0xF5, 0x9E, 0x0B);
        case 1: return RGB8(0x10, 0xB9, 0x81);
        case 0: return RGB8(0x38, 0xBD, 0xF8);
        default: return T.muted;
    }
}

Rgb vivid_thermal_color(float t) {
    static const int stops[5][3] = {{70, 170, 90}, {210, 190, 60}, {224, 146, 34}, {196, 90, 24}, {214, 64, 56}};
    float scaled, frac;
    int i;
    Rgb c;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    scaled = t * 4.0f;
    i = (int)scaled;
    if (i >= 4) i = 3;
    frac = scaled - (float)i;
    c.r = (stops[i][0] + (stops[i + 1][0] - stops[i][0]) * frac) / 255.0;
    c.g = (stops[i][1] + (stops[i + 1][1] - stops[i][1]) * frac) / 255.0;
    c.b = (stops[i][2] + (stops[i + 1][2] - stops[i][2]) * frac) / 255.0;
    return c;
}

Rgb ch_gauge_stop_color(int level) {
    switch (level) {
        case LEVEL_OFF: return T.muted;
        case LEVEL_LOW: return T.connected;
        case LEVEL_MEDIUM: return COLOR_LEVEL_MEDIUM;
        default: return T.disconnected;
    }
}

/* Settings, logs and branding live next to the program (or in
 * $ECM_DATA_DIR) - the same folder sensor_log.c and the sensor service use. */
void get_app_file(char *out, const char *name) {
    char *slash;
    GetModuleFileNameA(NULL, out, MAX_PATH);
    slash = strrchr(out, PATH_SEP);
    if (slash) slash[1] = '\0'; else out[0] = '\0';
    lstrcatA(out, name);
}

void get_ini_path(char *out) {
    get_app_file(out, "ECMController.ini");
}

static char *combo_text(GtkWidget *combo, char *out, int size) {
    gchar *t = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo));
    g_strlcpy(out, t ? t : "", (gsize)size);
    g_free(t);
    return out;
}

static void combo_set_active(GtkWidget *combo, int index) {
    g_combo_guard = true;
    gtk_combo_box_set_active(GTK_COMBO_BOX(combo), index);
    g_combo_guard = false;
}

/* ---------------------------------------------------------------- log */
void log_add(const char *message) {
    SYSTEMTIME st;
    char line[512];
    GtkTreeIter it;
    GtkTreePath *path;
    GetLocalTime(&st);
    g_snprintf(line, sizeof(line), "[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, message);
    gtk_list_store_append(g_log_store, &it);
    gtk_list_store_set(g_log_store, &it, 0, line, -1);
    path = gtk_tree_model_get_path(GTK_TREE_MODEL(g_log_store), &it);
    gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(g_log_tree), path, NULL, FALSE, 0, 0);
    gtk_tree_path_free(path);
}

static void log_add_status_change(const char *message) {
    char tagged[512];
    g_snprintf(tagged, sizeof(tagged), "[%s] %s", g_get_host_name(), message);
    log_add(tagged);
}

static void ui_show_warning(const char *message) {
    char line[512];
    g_snprintf(line, sizeof(line), "! %s", message);
    log_add(line);
}

static void ui_show_warning_with_error(const char *prefix, const char *reason) {
    char msg[512];
    if (reason && reason[0]) g_snprintf(msg, sizeof(msg), "%s (%s)", prefix, reason);
    else g_strlcpy(msg, prefix, sizeof(msg));
    ui_show_warning(msg);
}

/* all log lines, one per row (View Full, Save Report) */
static GPtrArray *log_lines(void) {
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free);
    GtkTreeIter it;
    gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(g_log_store), &it);
    while (ok) {
        gchar *s;
        gtk_tree_model_get(GTK_TREE_MODEL(g_log_store), &it, 0, &s, -1);
        g_ptr_array_add(a, s);
        ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(g_log_store), &it);
    }
    return a;
}

/* -------------------------------------------------------------- sound */
enum { SOUND_NORMAL, SOUND_HIGH, SOUND_ERROR };

static void play_sound(int which) {
    static const char *const files[3] = {"normal.wav", "high.wav", "error.wav"};
    static char *player;
    static bool looked;
    char dir[MAX_PATH], path[MAX_PATH + 32];
    gchar *argv[3];
    if (!g_sound_enabled) return;
    if (!looked) {
        player = g_find_program_in_path("paplay");
        if (!player) player = g_find_program_in_path("pw-play");
        if (!player) player = g_find_program_in_path("aplay");
        looked = true;
    }
    if (!player) return;
    shim_exe_dir(dir, sizeof(dir));
    g_snprintf(path, sizeof(path), "%ssounds/%s", dir, files[which]);
    argv[0] = player;
    argv[1] = path;
    argv[2] = NULL;
    g_spawn_async(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL);
}

/* ------------------------------------------------------ small dialogs */
static GtkWidget *g_loading;
static ULONGLONG g_loading_t0;

static void loading_show(const char *message) {
    GtkWidget *label;
    g_loading = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_decorated(GTK_WINDOW(g_loading), FALSE);
    gtk_window_set_type_hint(GTK_WINDOW(g_loading), GDK_WINDOW_TYPE_HINT_SPLASHSCREEN);
    gtk_window_set_default_size(GTK_WINDOW(g_loading), 240, 80);
    gtk_window_set_position(GTK_WINDOW(g_loading), GTK_WIN_POS_CENTER);
    gtk_window_set_transient_for(GTK_WINDOW(g_loading), GTK_WINDOW(g_window));
    gtk_style_context_add_class(gtk_widget_get_style_context(g_loading), "ecm-viewer");
    label = gtk_label_new(message);
    gtk_style_context_add_class(gtk_widget_get_style_context(label), "ecm-menu");
    gtk_container_add(GTK_CONTAINER(g_loading), label);
    gtk_widget_show_all(g_loading);
    g_loading_t0 = GetTickCount64();
    while (gtk_events_pending()) gtk_main_iteration();
}

static void loading_hide(void) {
    ULONGLONG elapsed = GetTickCount64() - g_loading_t0;
    if (!g_loading) return;
    if (elapsed < 500) Sleep((DWORD)(500 - elapsed));
    gtk_widget_destroy(g_loading);
    g_loading = NULL;
}

/* a read-only monospace text window (full log, temp log, uptime history) */
static void viewer_destroyed(GtkWidget *w, gpointer slot) {
    (void)w;
    *(GtkWidget **)slot = NULL;
}

static void viewer_close(GtkButton *b, gpointer win) {
    (void)b;
    gtk_widget_destroy(GTK_WIDGET(win));
}

static GtkWidget *text_viewer(GtkWidget **slot, const char *title, const char *text, int w, int h) {
    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL), *box, *sc, *tv, *btn, *row;
    gtk_window_set_title(GTK_WINDOW(win), title);
    gtk_window_set_default_size(GTK_WINDOW(win), w, h);
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(g_window));
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "ecm-viewer");
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);
    sc = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_vexpand(sc, TRUE);
    tv = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(tv), "ecm-text");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), text, -1);
    gtk_container_add(GTK_CONTAINER(sc), tv);
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    btn = gtk_button_new_with_label("Close");
    gtk_widget_set_size_request(btn, 80, 24);
    g_signal_connect(btn, "clicked", G_CALLBACK(viewer_close), win);
    gtk_box_pack_end(GTK_BOX(row), btn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), sc, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(win), box);
    *slot = win;
    g_signal_connect(win, "destroy", G_CALLBACK(viewer_destroyed), slot);
    gtk_widget_show_all(win);
    return win;
}

/* ----------------------------------------------------- hardware drops */
static void on_hardware_dropped(void) {
    g_link_dropped = true;
    log_add_status_change("CRITICAL ALARM: Device dropped unexpectedly!");
    play_sound(SOUND_ERROR);
    if (g_drop_alarm == NULL) {
        g_drop_alarm = gtk_message_dialog_new(GTK_WINDOW(g_window), GTK_DIALOG_DESTROY_WITH_PARENT, GTK_MESSAGE_WARNING,
                                              GTK_BUTTONS_OK,
                                              "The physical connection to the hardware has been lost. "
                                              "Auto-reconnect watchdog active.");
        gtk_window_set_title(GTK_WINDOW(g_drop_alarm), "CRITICAL ALARM - HARDWARE DROPPED");
        g_signal_connect(g_drop_alarm, "response", G_CALLBACK(gtk_widget_destroy), NULL);
        g_signal_connect(g_drop_alarm, "destroy", G_CALLBACK(viewer_destroyed), &g_drop_alarm);
    }
    gtk_widget_show_all(g_drop_alarm);
    gtk_window_present(GTK_WINDOW(g_drop_alarm));
}

static void on_hardware_recovered(void) {
    g_link_dropped = false;
    log_add_status_change("RECONNECT SUCCESS: Hardware re-established");
    if (g_drop_alarm != NULL) gtk_widget_destroy(g_drop_alarm);
}

static void conn_on_connected_changed(bool connected, void *ctx) {
    (void)ctx;
    if (!connected && g_was_connected && !g_expected_disconnect) {
        on_hardware_dropped();
    } else if (connected && g_link_dropped) {
        on_hardware_recovered();
    } else if (!connected && g_expected_disconnect) {
        g_link_dropped = false;
    }
    g_expected_disconnect = false;
    g_was_connected = connected;
    g_strlcpy(g_conn_status, connected ? "Connected" : g_link_dropped ? "Link Dropped" : "Disconnected",
              sizeof(g_conn_status));
    ctl_set_text(B_CONNECT, connected ? "Disconnect" : "Connect");
    set_channel_controls_enabled(connected);
    ui_update_all_select_checkbox_visibility();
    ui_invalidate_all_channel_cache();
    ui_refresh_all_channels();
    ui_dirty();
    if (connected && !g_launch_power_on_done) {
        g_launch_power_on_done = true;
        on_reset_to_default_clicked();
    }
}

static void conn_on_error(const char *message, void *ctx) {
    (void)ctx;
    ui_show_warning(message);
}

/* --------------------------------------------------------------- ports */
static void refresh_combo_ports(GtkWidget *combo, int (*list_fn)(char[][16], int)) {
    char names[32][16], prev[32];
    int n, i, idx = -1;
    combo_text(combo, prev, sizeof(prev));
    g_combo_guard = true;
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(combo));
    n = list_fn(names, 32);
    if (n > 32) n = 32;
    for (i = 0; i < n; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(combo), names[i]);
        if (prev[0] && strcmp(prev, names[i]) == 0) idx = i;
    }
    if (n > 0) gtk_combo_box_set_active(GTK_COMBO_BOX(combo), idx >= 0 ? idx : 0);
    g_combo_guard = false;
}

void refresh_port_list(void) {
    refresh_combo_ports(g_port_combo, conn_list_ports);
}

void refresh_sensor_port_list(void) {
    refresh_combo_ports(g_sensor_port_combo, serial_list_ports);
}

static void on_connect_clicked(void) {
    static const int bauds[] = {9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600, 2000000};
    static const char parity_codes[] = {'N', 'O', 'E', 'M', 'S'};
    char port[32];
    int b = gtk_combo_box_get_active(GTK_COMBO_BOX(g_baud_combo));
    int d = gtk_combo_box_get_active(GTK_COMBO_BOX(g_databits_combo));
    int p = gtk_combo_box_get_active(GTK_COMBO_BOX(g_parity_combo));
    if (conn_is_connected(&g_conn)) {
        g_expected_disconnect = true;
        conn_disconnect(&g_conn);
        return;
    }
    combo_text(g_port_combo, port, sizeof(port));
    conn_connect(&g_conn, port, (DWORD)bauds[b < 0 ? 4 : b], parity_codes[p < 0 ? 0 : p], (uint8_t)(5 + (d < 0 ? 3 : d)));
}

static void on_sensor_connect_clicked(void) {
    char port[32];
    if (sensor_is_connected(&g_sensor)) {
        sensor_disconnect(&g_sensor);
        return;
    }
    if (combo_text(g_sensor_port_combo, port, sizeof(port))[0] == '\0') {
        ui_show_warning("Select a port first");
        return;
    }
    if (!sensor_connect(&g_sensor, port, SENSOR_BAUD, SENSOR_PARITY, SENSOR_DATABITS)) {
        char msg[128];
        g_snprintf(msg, sizeof(msg), "Failed to open %s", port);
        ui_show_warning(msg);
    } else {
        save_sensor_port();
    }
}

static void auto_connect_sensor_on_startup(void) {
    char port[32], saved[32], path[MAX_PATH + 32];
    if (sensor_is_connected(&g_sensor) || combo_text(g_sensor_port_combo, port, sizeof(port))[0] == '\0') return;
    /* Linux: only a port the user picked before (Windows also tries the
     * first port in the list - here that may be the rack's own adapter,
     * and holding it would keep Transit from finding the rack). */
    get_ini_path(path);
    if (GetPrivateProfileStringA("Sensor", "Port", "", saved, sizeof(saved), path) == 0 || strcmp(saved, port) != 0) {
        return;
    }
    if (!sensor_connect(&g_sensor, port, SENSOR_BAUD, SENSOR_PARITY, SENSOR_DATABITS)) {
        char msg[128];
        g_snprintf(msg, sizeof(msg), "Failed to open %s", port);
        ui_show_warning(msg);
    } else {
        save_sensor_port();
    }
}

static void save_sensor_port(void) {
    char path[MAX_PATH + 32], buf[32];
    get_ini_path(path);
    WritePrivateProfileStringA("Sensor", "Port", combo_text(g_sensor_port_combo, buf, sizeof(buf)), path);
}

static void load_sensor_port(void) {
    char path[MAX_PATH + 32], buf[32];
    GtkTreeModel *m = gtk_combo_box_get_model(GTK_COMBO_BOX(g_sensor_port_combo));
    GtkTreeIter it;
    int i = 0;
    gboolean ok;
    get_ini_path(path);
    if (GetPrivateProfileStringA("Sensor", "Port", "", buf, sizeof(buf), path) == 0) return;
    for (ok = gtk_tree_model_get_iter_first(m, &it); ok; ok = gtk_tree_model_iter_next(m, &it), i++) {
        gchar *s;
        gtk_tree_model_get(m, &it, 0, &s, -1);
        if (s && strcmp(s, buf) == 0) combo_set_active(g_sensor_port_combo, i);
        g_free(s);
    }
}

/* ------------------------------------------------------- temperatures */
static void update_highest_temp_today(void) {
    SYSTEMTIME st;
    int i;
    GetLocalTime(&st);
    if (!g_highest_temp_today_valid || st.wDay != g_highest_temp_today_day || st.wMonth != g_highest_temp_today_month ||
        st.wYear != g_highest_temp_today_year) {
        g_highest_temp_today_valid = false;
        g_highest_temp_today_bay = -1;
        g_highest_temp_today_day = st.wDay;
        g_highest_temp_today_month = st.wMonth;
        g_highest_temp_today_year = st.wYear;
    }
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        const SensorState *u = sensor_get_state(&g_sensor, i);
        if (!u->has_reading) continue;
        if (!g_highest_temp_today_valid || u->temperature_c > g_highest_temp_today_c) {
            g_highest_temp_today_c = u->temperature_c;
            g_highest_temp_today_bay = i;
            g_highest_temp_today_valid = true;
        }
    }
}

static void ui_refresh_sensor(void) {
    static bool valid, was_connected, had_avg, btn_valid, btn_connected;
    static float last_avg;
    static int last_count;
    static float last_high = -1000;
    bool connected = sensor_is_connected(&g_sensor), has_avg;
    float avg = 0;
    int i, count = 0;
    update_highest_temp_today();
    if (g_highest_temp_today_valid && g_highest_temp_today_c != last_high) {
        last_high = g_highest_temp_today_c;
        ui_dirty();
    }
    if (!btn_valid || btn_connected != connected) {
        ctl_set_text(B_SENSOR_CONNECT, connected ? "Disconnect" : "Connect");
        btn_valid = true;
        btn_connected = connected;
    }
    has_avg = sensor_average_temperature(&g_sensor, &avg);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        if (sensor_get_state(&g_sensor, i)->has_reading) count++;
    }
    if (valid && was_connected == connected && had_avg == has_avg && last_avg == avg && last_count == count) return;
    g_strlcpy(g_sensor_status, !connected ? "Disconnected" : has_avg ? "Online" : "Reading...", sizeof(g_sensor_status));
    valid = true;
    was_connected = connected;
    had_avg = has_avg;
    last_avg = avg;
    last_count = count;
    ui_dirty();
}

static void check_kill_switch(void) {
    float avg;
    int i, newly = 0;
    if (!sensor_average_temperature(&g_sensor, &avg) || avg < KILL_SWITCH_THRESHOLD_C) return;
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (!g_kill_switch_tripped[i]) {
            g_kill_switch_tripped[i] = true;
            channel_turn_output_off(i);
            newly++;
        }
    }
    if (newly > 0) {
        char msg[128];
        g_snprintf(msg, sizeof(msg), "KILL SWITCH TRIPPED (avg %d.%d C >= %d C) - %d channel%s forced OFF", (int)avg,
                   (int)(avg * 10) % 10, (int)KILL_SWITCH_THRESHOLD_C, newly, newly == 1 ? "" : "s");
        log_add_status_change(msg);
    }
}

static void update_temp_status(void) {
    float avg;
    bool has_avg = sensor_average_temperature(&g_sensor, &avg);
    int tier = has_avg ? temp_tier_for(avg) : -1;
    char line[96];
    if (tier == g_temp_tier) return;
    if (has_avg) {
        int tenths = (int)(avg * 10.0f + (avg >= 0 ? 0.5f : -0.5f));
        g_snprintf(line, sizeof(line), "TEMP STATUS: %s (%s%d.%d C average)", TEMP_TIER_NAMES[tier], tenths < 0 ? "-" : "",
                   abs(tenths) / 10, abs(tenths) % 10);
    } else {
        g_strlcpy(line, "TEMP STATUS: NO DATA", sizeof(line));
    }
    log_add_status_change(line);
    if (tier >= 3 && tier > g_temp_tier) play_sound(SOUND_ERROR);
    g_temp_tier = tier;
    ui_dirty();
}

static void on_open_log_clicked(void) {
    char path[MAX_PATH + 16];
    gchar *uri;
    GError *err = NULL;
    get_sensor_log_path(path);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        ui_show_warning("No sensor log yet - it's written a few seconds after the first sensor reading");
        return;
    }
    uri = g_filename_to_uri(path, NULL, NULL);
    if (!uri || !g_app_info_launch_default_for_uri(uri, NULL, &err)) {
        ui_show_warning("Could not open sensor_log.csv - no application is associated with .csv files");
        if (err) g_error_free(err);
    }
    g_free(uri);
}

typedef struct {
    char timestamp[24];
    float peak_c;
    int bay;
} TempLogRow;

static int templog_row_cmp(const void *a, const void *b) {
    const TempLogRow *ra = a, *rb = b;
    return ra->peak_c > rb->peak_c ? -1 : ra->peak_c < rb->peak_c ? 1 : 0;
}

static void on_highest_temp_log_clicked(void) {
    char path[MAX_PATH + 16];
    gchar *raw = NULL, **lines;
    GArray *rows;
    GString *text;
    guint i;
    if (g_templog_view) {
        gtk_window_present(GTK_WINDOW(g_templog_view));
        return;
    }
    get_sensor_log_path(path);
    if (!g_file_get_contents(path, &raw, NULL, NULL)) {
        ui_show_warning("No sensor log yet - it's written a few seconds after the first sensor reading");
        return;
    }
    rows = g_array_new(FALSE, FALSE, sizeof(TempLogRow));
    lines = g_strsplit(raw, "\n", -1);
    for (i = 1; lines[i]; i++) { /* line 0 is the header */
        gchar **f;
        int fi;
        bool have = false;
        TempLogRow row;
        g_strchomp(lines[i]);
        if (lines[i][0] == '\0') continue;
        f = g_strsplit(lines[i], ",", 6);
        if (g_strv_length(f) >= 5) {
            for (fi = 1; fi < 5; fi++) {
                if (f[fi][0] != '\0') {
                    float v = (float)g_ascii_strtod(f[fi], NULL);
                    if (!have || v > row.peak_c) {
                        row.peak_c = v;
                        row.bay = fi - 1;
                        have = true;
                    }
                }
            }
            if (have) {
                g_strlcpy(row.timestamp, f[0], sizeof(row.timestamp));
                g_array_append_val(rows, row);
            }
        }
        g_strfreev(f);
    }
    g_strfreev(lines);
    g_free(raw);
    if (rows->len == 0) {
        g_array_free(rows, TRUE);
        ui_show_warning("No sensor log entries yet - it's written a few seconds after the first sensor reading");
        return;
    }
    qsort(rows->data, rows->len, sizeof(TempLogRow), templog_row_cmp);
    text = g_string_new(NULL);
    for (i = 0; i < rows->len; i++) {
        TempLogRow *r = &g_array_index(rows, TempLogRow, i);
        g_string_append_printf(text, "%s   %d.%dC   BAY%d\n", r->timestamp, (int)r->peak_c, (int)(r->peak_c * 10) % 10,
                               r->bay + 1);
    }
    g_array_free(rows, TRUE);
    text_viewer(&g_templog_view, "Highest Temp Log - This Week", text->str, 700, 550);
    g_string_free(text, TRUE);
}

/* ------------------------------------------------------------ channels */
static void ui_sync_mode_combo(int idx) {
    combo_set_active(g_mode_combo[idx], channel_effective_mode(idx));
}

static void ui_set_freq_label(int idx, int band) {
    int freq = channel_band_freq_mhz(idx, band), half = channel_band_bandwidth_mhz(idx, band) / 2;
    g_snprintf(g_ch_freq[idx], sizeof(g_ch_freq[idx]), "%d-%d MHz", freq - half, freq + half);
    ui_dirty();
}

static void ui_refresh_band_controls(int idx) {
    bool connected = conn_is_connected(&g_conn);
    uint8_t band = channel_effective_band(idx);
    bool redraw = g_band_ui_shown[idx] != band + 1;
    int b;
    ctl_enable(B_CH(idx, P_GAUGE), connected && band == BAND_FULL);
    if (!channel_has_split_bands(idx)) return;
    if (redraw) {
        g_band_ui_shown[idx] = band + 1;
        ui_set_freq_label(idx, band);
    }
    {
        bool usable = connected && !g_kill_switch_tripped[idx] && channel_effective_output_on(idx) &&
                      channel_effective_mode(idx) != PROTO_MODE_SINGLE;
        for (b = BAND_FULL; b <= BAND_DL; b++) ctl_enable(B_CH(idx, P_BAND_FL + b), usable);
    }
}

static const char *describe_send_result(long code) {
    switch (code) {
        case -1: return "Command Failed: Hardware Disconnected or Write Error (-1)";
        case -2: return "Command Failed: Parsing Error / Invalid Hex Token (-2)";
        case -3: return "Command Rejected: Invalid Command String / Channel-Frequency Mismatch (-3)";
        default: return code < 0 ? "Command Failed: unknown error" : "Command accepted";
    }
}

static void tx_on_result(int index, long code) {
    bool ok = code >= 0;
    char line[160];
    g_tx_history[g_tx_next].code = code;
    g_tx_history[g_tx_next].unit = index + 1;
    g_tx_next = (g_tx_next + 1) % TX_HISTORY_LEN;
    if (g_tx_count < TX_HISTORY_LEN) g_tx_count++;
    if (!ok && (!g_tx_seen[index] || g_tx_last_code[index] != code)) {
        if (code >= -3) g_snprintf(line, sizeof(line), "Unit %d: %s", index + 1, describe_send_result(code));
        else g_snprintf(line, sizeof(line), "Unit %d: Command Failed: unknown error (%ld)", index + 1, code);
        log_add_status_change(line);
        play_sound(SOUND_ERROR);
    } else if (ok && g_tx_seen[index] && g_tx_last_code[index] < 0) {
        g_snprintf(line, sizeof(line), "Unit %d: commands accepted again", index + 1);
        log_add_status_change(line);
    }
    g_tx_seen[index] = true;
    g_tx_last_code[index] = code;
    ui_dirty();
}

static void on_band_clicked(int idx, int band) {
    if (g_kill_switch_tripped[idx]) return;
    if (channel_set_band(idx, (uint8_t)band)) {
        ui_refresh_band_controls(idx);
        play_sound(band == BAND_FULL ? SOUND_NORMAL : SOUND_HIGH);
        ui_dirty();
    }
}

/* ------------------------------------------------- password (PRN 2/3, CW) */
static bool mode_password_is_valid(const char *password) {
    if (g_conn.dll.validate_dll_password != NULL) {
        return (g_conn.dll.validate_dll_password(password) & 0xFF) != 0;
    }
    if (g_conn.dll.get_dll_password != NULL) {
        const char *real = g_conn.dll.get_dll_password();
        return real != NULL && real[0] != '\0' && strcmp(password, real) == 0;
    }
    return false;
}

static bool password_dialog(uint8_t mode, const char *target) {
    GtkWidget *d = gtk_dialog_new_with_buttons("Security Authorization Required", GTK_WINDOW(g_window),
                                               GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "Unlock", GTK_RESPONSE_OK,
                                               "Cancel", GTK_RESPONSE_CANCEL, NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d)), *prompt, *entry, *error;
    char text[160];
    bool ok = false;
    g_snprintf(text, sizeof(text), "Enter the password to apply %s to %s:", proto_mode_label(mode), target);
    prompt = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(prompt), 0);
    entry = gtk_entry_new();
    gtk_entry_set_visibility(GTK_ENTRY(entry), FALSE);
    gtk_entry_set_max_length(GTK_ENTRY(entry), 63);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    error = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(error), 0);
    gtk_box_set_spacing(GTK_BOX(area), 6);
    gtk_container_set_border_width(GTK_CONTAINER(area), 10);
    gtk_box_pack_start(GTK_BOX(area), prompt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(area), error, FALSE, FALSE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_widget_show_all(d);
    for (;;) {
        gint resp = gtk_dialog_run(GTK_DIALOG(d));
        char *pw;
        char alert[160];
        if (resp != GTK_RESPONSE_OK) break;
        pw = g_strdup(gtk_entry_get_text(GTK_ENTRY(entry)));
        ok = mode_password_is_valid(pw);
        memset(pw, 0, strlen(pw));
        g_free(pw);
        if (ok) break;
        g_snprintf(alert, sizeof(alert), "SECURITY ALERT: Access Denied - wrong password for %s %s", target,
                   proto_mode_label(mode));
        log_add_status_change(alert);
        play_sound(SOUND_ERROR);
        gtk_label_set_markup(GTK_LABEL(error), "<span foreground=\"#c80000\">Wrong password - try again.</span>");
        gtk_entry_set_text(GTK_ENTRY(entry), "");
        gtk_widget_grab_focus(entry);
    }
    gtk_widget_destroy(d);
    return ok;
}

static bool request_mode_password(uint8_t mode, const char *target) {
    char line[160];
    if (!transit_dll_is_loaded(&g_conn.dll) ||
        (g_conn.dll.validate_dll_password == NULL && g_conn.dll.get_dll_password == NULL)) {
        g_snprintf(line, sizeof(line), "%s needs Transit.dll's password check - this Transit.dll doesn't have one.",
                   proto_mode_label(mode));
        ui_show_warning(line);
        return false;
    }
    if (!password_dialog(mode, target)) {
        g_snprintf(line, sizeof(line), "%s: %s not applied (no authorization)", target, proto_mode_label(mode));
        log_add_status_change(line);
        play_sound(SOUND_ERROR);
        return false;
    }
    g_snprintf(line, sizeof(line), "%s: %s authorized", target, proto_mode_label(mode));
    log_add_status_change(line);
    return true;
}

static void on_channel_set_mode_clicked(int idx) {
    int sel = gtk_combo_box_get_active(GTK_COMBO_BOX(g_mode_combo[idx]));
    char target[16];
    if (sel < 0 || sel >= PROTO_MODE_COUNT || g_kill_switch_tripped[idx]) {
        ui_sync_mode_combo(idx);
        if (g_kill_switch_tripped[idx]) play_sound(SOUND_ERROR);
        return;
    }
    if ((uint8_t)sel == channel_effective_mode(idx)) return;
    g_snprintf(target, sizeof(target), "Unit %d", idx + 1);
    if (proto_mode_needs_password((uint8_t)sel) && !request_mode_password((uint8_t)sel, target)) {
        ui_sync_mode_combo(idx);
        return;
    }
    channel_set_mode(idx, (uint8_t)sel);
    play_sound(SOUND_NORMAL);
}

/* ---------------------------------------------------------------- bulk */
static void ui_refresh_bulk_target_buttons_enabled(void) {
    static const int ids[] = {B_BULK_SET, B_BULK_ON, B_BULK_OFF, B_BULK_HIGH, B_BULK_MID, B_BULK_LOW, B_BULK_LEVEL_OFF};
    bool on = conn_is_connected(&g_conn) && g_bulk_select_mode;
    unsigned i;
    for (i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) ctl_enable(ids[i], on);
}

static void ui_update_all_select_checkbox_visibility(void) {
    int i;
    bool show = g_bulk_select_mode && conn_is_connected(&g_conn);
    for (i = 0; i < MAX_CHANNELS; i++) g_ctl[B_CH(i, P_SELECT)].visible = show;
    ui_dirty();
}

static void set_channel_controls_enabled(bool enabled) {
    static const int always[] = {B_BULK_CLEAR, B_BULK_SELECT_ALL, B_BULK_TOGGLE};
    int i;
    if (!enabled) {
        g_bulk_last_power_action = BULK_POWER_NONE;
        if (g_bulk_select_mode) {
            g_bulk_select_mode = false;
            ctl_set_text(B_BULK_TOGGLE, "Card Click: Off");
            ui_update_all_select_checkbox_visibility();
        }
    }
    for (i = 0; i < MAX_CHANNELS; i++) {
        ctl_enable(B_CH(i, P_SET), enabled);
        ctl_enable(B_CH(i, P_ON), enabled);
        ctl_enable(B_CH(i, P_OFF), enabled);
        ctl_enable(B_CH(i, P_GAUGE), enabled);
    }
    for (i = 0; i < 3; i++) ctl_enable(always[i], enabled);
    ui_refresh_bulk_target_buttons_enabled();
}

static void ui_refresh_bulk_selected_label(void) {
    ui_refresh_bulk_target_buttons_enabled();
    ui_dirty();
}

static void bulk_set_rowselect_combo(int index) {
    combo_set_active(g_bulk_row_combo, index);
}

static void bulk_clear_selection(void) {
    memset(g_channel_selected, 0, sizeof(g_channel_selected));
    ui_refresh_bulk_selected_label();
    bulk_set_rowselect_combo(GRID_ROWS + 1);
}

static void bulk_select_all(void) {
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) g_channel_selected[i] = true;
    ui_refresh_bulk_selected_label();
    bulk_set_rowselect_combo(GRID_ROWS);
}

static void bulk_select_row(int row) {
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) g_channel_selected[i] = (i / GRID_COLS) == row;
    ui_refresh_bulk_selected_label();
    bulk_set_rowselect_combo(row);
}

static void bulk_turn_output_on(void) {
    int i;
    play_sound(SOUND_NORMAL);
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (g_channel_selected[i] && !g_kill_switch_tripped[i]) channel_turn_output_on(i);
    }
}

static void bulk_turn_output_off(void) {
    int i;
    play_sound(SOUND_NORMAL);
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (g_channel_selected[i]) channel_turn_output_off(i);
    }
}

static void bulk_apply_mode(uint8_t mode) {
    int i, count = 0, skipped = 0;
    char line[160];
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (!g_channel_selected[i]) continue;
        if (g_kill_switch_tripped[i]) skipped++;
        else if (channel_effective_mode(i) != mode) count++;
    }
    if (count == 0) {
        g_snprintf(line, sizeof(line), "Bulk Set: selected units are already on %s", proto_mode_label(mode));
        log_add_status_change(line);
        return;
    }
    g_snprintf(line, sizeof(line), "%d selected unit%s", count, count == 1 ? "" : "s");
    if (proto_mode_needs_password(mode) && !request_mode_password(mode, line)) return;
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (g_channel_selected[i] && !g_kill_switch_tripped[i] && channel_effective_mode(i) != mode) {
            channel_set_mode(i, mode);
            ui_sync_mode_combo(i);
        }
    }
    if (skipped > 0) {
        g_snprintf(line, sizeof(line), "Bulk Set: %s to %d unit%s (%d skipped - kill switch tripped)",
                   proto_mode_label(mode), count, count == 1 ? "" : "s", skipped);
    } else {
        g_snprintf(line, sizeof(line), "Bulk Set: %s to %d unit%s", proto_mode_label(mode), count, count == 1 ? "" : "s");
    }
    log_add_status_change(line);
    play_sound(SOUND_NORMAL);
}

static void bulk_apply_level(int level) {
    int i, band_locked = 0;
    play_sound(level == LEVEL_HIGH ? SOUND_HIGH : SOUND_NORMAL);
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (!g_channel_selected[i]) continue;
        if (level == LEVEL_OFF) channel_turn_output_off(i);
        else if (channel_effective_band(i) != BAND_FULL) band_locked++;
        else if (channels_get(i)->output_on && !g_kill_switch_tripped[i]) channel_set_level(i, level);
    }
    if (band_locked > 0) {
        char msg[96];
        g_snprintf(msg, sizeof(msg), "Bulk level: %d unit%s on UL/DL left at High", band_locked, band_locked == 1 ? "" : "s");
        log_add_status_change(msg);
    }
}

/* --------------------------------------------- summary command buttons */
static void on_close_all_clicked(void) {
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) channel_turn_output_off(i);
    log_add_status_change("Emergency Shutdown: every channel commanded OFF");
}

static void on_open_all_clicked(void) {
    int i, skipped = 0;
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (!g_kill_switch_tripped[i]) channel_turn_output_on(i); else skipped++;
    }
    if (skipped > 0) {
        char msg[96];
        g_snprintf(msg, sizeof(msg), "Global Activate: channels commanded ON (%d skipped - kill switch tripped)", skipped);
        log_add_status_change(msg);
    } else {
        log_add_status_change("Global Activate: every channel commanded ON");
    }
}

static void on_reset_to_default_clicked(void) {
    int i, skipped = 0;
    for (i = 0; i < MAX_CHANNELS; i++) {
        channel_set_band(i, BAND_FULL);
        channel_set_mode(i, PROTO_MODE_WHITE_NOISE);
        ui_sync_mode_combo(i);
        if (!g_kill_switch_tripped[i]) channel_turn_output_on(i); else skipped++;
    }
    if (skipped > 0) {
        char msg[128];
        g_snprintf(msg, sizeof(msg),
                   "Reset to Default: every channel set to PRN Mode 1, Full band, ON (%d skipped - kill switch tripped)",
                   skipped);
        log_add_status_change(msg);
    } else {
        log_add_status_change("Reset to Default: every channel set to PRN Mode 1, Full band, ON");
    }
    play_sound(SOUND_HIGH);
}

static void on_unit_kill_reset(int idx) {
    char msg[48];
    if (!g_kill_switch_tripped[idx]) return;
    g_kill_switch_tripped[idx] = false;
    g_snprintf(msg, sizeof(msg), "Unit %d: kill switch reset by user", idx + 1);
    log_add_status_change(msg);
}

/* ------------------------------------------------------ uptime history */
static void format_uptime(char *out, size_t size, ULONGLONG total) {
    unsigned long long days = total / 86400;
    unsigned h = (unsigned)((total % 86400) / 3600), m = (unsigned)((total % 3600) / 60), s = (unsigned)(total % 60);
    if (days > 0) g_snprintf(out, size, "%llud %02u:%02u:%02u", days, h, m, s);
    else g_snprintf(out, size, "%02u:%02u:%02u", h, m, s);
}

static ULONGLONG channel_uptime_seconds(int idx) {
    ULONGLONG total = g_channel_uptime_base_seconds[idx];
    if (channels_get(idx)->output_on) total += (GetTickCount64() - g_channel_on_since_ms[idx]) / 1000;
    return total;
}

static void save_session_history(int idx) {
    char path[MAX_PATH + 32], section[16];
    int r;
    get_ini_path(path);
    g_snprintf(section, sizeof(section), "Unit%d", idx + 1);
    for (r = 0; r < SESSION_HISTORY_LEN; r++) {
        char key[16];
        g_snprintf(key, sizeof(key), "History%d", r + 1);
        if (r < g_session_count[idx]) {
            char value[48];
            g_snprintf(value, sizeof(value), "%lu %s", (unsigned long)g_session_history[idx][r].seconds,
                       g_session_history[idx][r].date);
            WritePrivateProfileStringA(section, key, value, path);
        } else {
            WritePrivateProfileStringA(section, key, NULL, path);
        }
    }
}

static void record_session(int idx, ULONGLONG seconds) {
    SYSTEMTIME st;
    int r;
    if (seconds < 1) return;
    for (r = SESSION_HISTORY_LEN - 1; r > 0; r--) g_session_history[idx][r] = g_session_history[idx][r - 1];
    GetLocalTime(&st);
    g_session_history[idx][0].seconds = seconds;
    g_snprintf(g_session_history[idx][0].date, sizeof(g_session_history[idx][0].date), "%02u/%02u/%04u", st.wMonth,
               st.wDay, st.wYear);
    if (g_session_count[idx] < SESSION_HISTORY_LEN) g_session_count[idx]++;
    save_session_history(idx);
}

static void load_session_history(void) {
    char path[MAX_PATH + 32];
    int idx;
    get_ini_path(path);
    for (idx = 0; idx < MAX_CHANNELS; idx++) {
        char section[16];
        int r;
        g_snprintf(section, sizeof(section), "Unit%d", idx + 1);
        g_session_count[idx] = 0;
        for (r = 0; r < SESSION_HISTORY_LEN; r++) {
            char key[16], value[48], *space;
            g_snprintf(key, sizeof(key), "History%d", r + 1);
            GetPrivateProfileStringA(section, key, "", value, sizeof(value), path);
            space = strchr(value, ' ');
            if (value[0] == '\0' || space == NULL) break;
            *space = '\0';
            g_session_history[idx][r].seconds = (ULONGLONG)strtoul(value, NULL, 10);
            g_strlcpy(g_session_history[idx][r].date, space + 1, sizeof(g_session_history[idx][r].date));
            g_session_count[idx]++;
        }
    }
}

static void on_uptime_history_clicked(void) {
    GString *t = g_string_new(NULL);
    int idx, r;
    if (g_uptime_view) gtk_widget_destroy(g_uptime_view);
    g_string_append_printf(t, "%-7s", "Unit");
    for (r = 0; r < SESSION_HISTORY_LEN; r++) {
        char head[24];
        if (r == 0) g_strlcpy(head, "Record 1 (Newest)", sizeof(head));
        else if (r == SESSION_HISTORY_LEN - 1) g_snprintf(head, sizeof(head), "Record %d (Oldest)", r + 1);
        else g_snprintf(head, sizeof(head), "Record %d", r + 1);
        g_string_append_printf(t, "%-24s", head);
    }
    g_string_append(t, "\n");
    for (idx = 0; idx < MAX_CHANNELS; idx++) {
        g_string_append_printf(t, "CH %02d  ", idx + 1);
        for (r = 0; r < SESSION_HISTORY_LEN; r++) {
            char cell[48];
            if (r < g_session_count[idx]) {
                char dur[24];
                format_uptime(dur, sizeof(dur), g_session_history[idx][r].seconds);
                g_snprintf(cell, sizeof(cell), "%s  %s", dur, g_session_history[idx][r].date);
            } else {
                g_strlcpy(cell, "--:--:--  --/--/----", sizeof(cell));
            }
            g_string_append_printf(t, "%-24s", cell);
        }
        g_string_append(t, "\n");
    }
    text_viewer(&g_uptime_view, "Channel Uptime History", t->str, 980, 440);
    g_string_free(t, TRUE);
}

static void on_log_view_clicked(void) {
    GPtrArray *lines;
    GString *t;
    guint i;
    if (g_log_view) {
        gtk_window_present(GTK_WINDOW(g_log_view));
        return;
    }
    lines = log_lines();
    t = g_string_new(NULL);
    for (i = 0; i < lines->len; i++) g_string_append_printf(t, "%s\n", (char *)g_ptr_array_index(lines, i));
    g_ptr_array_free(lines, TRUE);
    text_viewer(&g_log_view, "Activity Log - Full View", t->str, 900, 650);
    g_string_free(t, TRUE);
}

/* ---------------------------------------------- settings and branding */
static void save_last_state_to_ini(void) {
    char path[MAX_PATH + 32];
    int i;
    get_ini_path(path);
    for (i = 0; i < MAX_CHANNELS; i++) {
        const ChannelState *ch = channels_get(i);
        char section[16], buf[8];
        g_snprintf(section, sizeof(section), "Unit%d", i + 1);
        g_snprintf(buf, sizeof(buf), "%d", ch->output_on ? 1 : 0);
        WritePrivateProfileStringA(section, "Output", buf, path);
        g_snprintf(buf, sizeof(buf), "%d", ch->last_level);
        WritePrivateProfileStringA(section, "Level", buf, path);
        g_snprintf(buf, sizeof(buf), "%d", channel_effective_mode(i));
        WritePrivateProfileStringA(section, "Mode", buf, path);
        WritePrivateProfileStringA(section, "Band", BAND_STORE_NAMES[channel_effective_band(i)], path);
    }
}

static void get_company_name(char *out, int size) {
    char path[MAX_PATH + 32];
    get_ini_path(path);
    GetPrivateProfileStringA("Branding", "CompanyName", "", out, (DWORD)size, path);
    if (out[0] == '\0') g_strlcpy(out, "HELIX DEFENSE", (gsize)size);
}

void app_wordmark_clicked(void) {
    GtkWidget *d = gtk_dialog_new_with_buttons("Update Name", GTK_WINDOW(g_window),
                                               GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "OK", GTK_RESPONSE_OK,
                                               "Cancel", GTK_RESPONSE_CANCEL, NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d)), *entry;
    char before[sizeof(g_company_name)];
    gtk_container_set_border_width(GTK_CONTAINER(area), 10);
    gtk_box_set_spacing(GTK_BOX(area), 6);
    gtk_box_pack_start(GTK_BOX(area), gtk_label_new("Enter new Name:"), FALSE, FALSE, 0);
    entry = gtk_entry_new();
    gtk_entry_set_max_length(GTK_ENTRY(entry), sizeof(g_company_name) - 1);
    gtk_entry_set_text(GTK_ENTRY(entry), g_company_name);
    gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
    gtk_box_pack_start(GTK_BOX(area), entry, FALSE, FALSE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_widget_show_all(d);
    g_strlcpy(before, g_company_name, sizeof(before));
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        char name[sizeof(g_company_name)], path[MAX_PATH + 32];
        g_strlcpy(name, gtk_entry_get_text(GTK_ENTRY(entry)), sizeof(name));
        g_strstrip(name);
        get_ini_path(path);
        WritePrivateProfileStringA("Branding", "CompanyName", name[0] ? name : NULL, path);
        get_company_name(g_company_name, sizeof(g_company_name));
        if (strcmp(before, g_company_name) != 0) {
            char line[96];
            g_snprintf(line, sizeof(line), "Company name -> %s", g_company_name);
            log_add_status_change(line);
            ui_dirty();
        }
    }
    gtk_widget_destroy(d);
}

static void apply_custom_icon(void) {
    if (g_custom_logo) {
        gtk_window_set_icon(GTK_WINDOW(g_window), g_custom_logo);
    } else {
        GdkPixbuf *def = make_logo_pixbuf(64);
        gtk_window_set_icon(GTK_WINDOW(g_window), def);
        g_object_unref(def);
    }
}

static void load_custom_logo(void) {
    char path[MAX_PATH + 32];
    get_app_file(path, "branding.png");
    if (g_custom_logo) g_object_unref(g_custom_logo);
    g_custom_logo = g_file_test(path, G_FILE_TEST_EXISTS) ? gdk_pixbuf_new_from_file(path, NULL) : NULL;
}

static void browse_and_set_logo(void) {
    GtkWidget *d = gtk_file_chooser_dialog_new("Choose a logo image", GTK_WINDOW(g_window), GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, "_Open", GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *f = gtk_file_filter_new();
    gtk_file_filter_set_name(f, "Images");
    gtk_file_filter_add_pixbuf_formats(f);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        char *picked = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        char dest[MAX_PATH + 32], ini[MAX_PATH + 32];
        GError *err = NULL;
        GdkPixbuf *pb = gdk_pixbuf_new_from_file(picked, &err);
        get_app_file(dest, "branding.png");
        if (!pb || !gdk_pixbuf_save(pb, dest, "png", &err, NULL)) {
            ui_show_warning_with_error("Could not read that image file", err ? err->message : "");
        } else {
            gchar *base = g_path_get_basename(picked);
            if (g_custom_logo) g_object_unref(g_custom_logo);
            g_custom_logo = g_object_ref(pb);
            apply_custom_icon();
            get_ini_path(ini);
            WritePrivateProfileStringA("Branding", "SourceFile", base, ini);
            g_free(base);
            ui_dirty();
        }
        if (pb) g_object_unref(pb);
        if (err) g_error_free(err);
        g_free(picked);
    }
    gtk_widget_destroy(d);
}

static void reset_custom_logo(void) {
    char path[MAX_PATH + 32], ini[MAX_PATH + 32];
    get_app_file(path, "branding.png");
    unlink(path);
    if (g_custom_logo) g_object_unref(g_custom_logo);
    g_custom_logo = NULL;
    apply_custom_icon();
    get_ini_path(ini);
    WritePrivateProfileStringA("Branding", "SourceFile", NULL, ini);
    log_add("Logo reset to default");
    ui_dirty();
}

static void on_icon_menu(GtkMenuItem *item, gpointer which) {
    (void)item;
    if (GPOINTER_TO_INT(which) == 0) browse_and_set_logo(); else reset_custom_logo();
}

static void show_icon_menu(void) {
    GtkWidget *menu = gtk_menu_new(), *a = gtk_menu_item_new_with_label("Change Logo"),
              *b = gtk_menu_item_new_with_label("Reset to Default");
    GdkRectangle r = g_ctl[B_ICON].r;
    g_signal_connect(a, "activate", G_CALLBACK(on_icon_menu), GINT_TO_POINTER(0));
    g_signal_connect(b, "activate", G_CALLBACK(on_icon_menu), GINT_TO_POINTER(1));
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), a);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), b);
    gtk_widget_show_all(menu);
    gtk_menu_attach_to_widget(GTK_MENU(menu), g_page, NULL);
    gtk_menu_popup_at_rect(GTK_MENU(menu), gtk_widget_get_window(g_page), &r, GDK_GRAVITY_SOUTH_WEST,
                           GDK_GRAVITY_NORTH_WEST, NULL);
}

static void load_sound_setting(void) {
    char path[MAX_PATH + 32];
    get_ini_path(path);
    g_sound_enabled = GetPrivateProfileIntA("Sound", "Enabled", 1, path) != 0;
    ctl_set_text(B_SOUND, g_sound_enabled ? "Sound: On" : "Sound: Off");
}

static void set_sound_enabled(bool enabled) {
    char path[MAX_PATH + 32];
    g_sound_enabled = enabled;
    get_ini_path(path);
    WritePrivateProfileStringA("Sound", "Enabled", enabled ? "1" : "0", path);
    ctl_set_text(B_SOUND, enabled ? "Sound: On" : "Sound: Off");
    log_add_status_change(enabled ? "Alert sounds on" : "Alert sounds muted");
    play_sound(SOUND_NORMAL);
}

static void on_theme_toggle_clicked(void) {
    g_light_mode = !g_light_mode;
    apply_theme();
    ctl_set_text(B_THEME, g_light_mode ? "Dark Mode" : "Light Mode");
    ui_dirty();
}

/* file picker (*.ini or *.csv); returns a g_malloc'd path or NULL */
static char *pick_file(const char *title, bool save, const char *pattern, const char *pattern_name, const char *suggest) {
    GtkWidget *d = gtk_file_chooser_dialog_new(title, GTK_WINDOW(g_window),
                                               save ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
                                               "_Cancel", GTK_RESPONSE_CANCEL, save ? "_Save" : "_Open",
                                               GTK_RESPONSE_ACCEPT, NULL);
    GtkFileFilter *f = gtk_file_filter_new(), *all = gtk_file_filter_new();
    char *path = NULL;
    gtk_file_filter_set_name(f, pattern_name);
    gtk_file_filter_add_pattern(f, pattern);
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f);
    gtk_file_filter_set_name(all, "All Files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), all);
    if (save) {
        gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(d), TRUE);
        if (suggest) gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), suggest);
    }
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT) {
        path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
        if (save && path && !strchr(strrchr(path, '/') ? strrchr(path, '/') : path, '.')) { /* lpstrDefExt */
            char *with_ext = g_strconcat(path, pattern + 1, NULL);
            g_free(path);
            path = with_ext;
        }
    }
    gtk_widget_destroy(d);
    return path;
}

static int band_from_store_name(const char *name) {
    int b;
    for (b = BAND_FULL; b <= BAND_DL; b++) {
        if (g_ascii_strcasecmp(name, BAND_STORE_NAMES[b]) == 0) return b;
    }
    return -1;
}

static void on_save_config_clicked(void) {
    char *path = pick_file("Save Configuration", true, "*.ini", "Config Files (*.ini)", NULL);
    int i;
    if (!path) return;
    for (i = 0; i < MAX_CHANNELS; i++) {
        const ChannelState *ch = channels_get(i);
        char section[16], buf[8];
        g_snprintf(section, sizeof(section), "Unit%d", i + 1);
        g_snprintf(buf, sizeof(buf), "%d", ch->output_on ? 1 : 0);
        WritePrivateProfileStringA(section, "Output", buf, path);
        g_snprintf(buf, sizeof(buf), "%d", ch->last_level);
        WritePrivateProfileStringA(section, "Level", buf, path);
        g_snprintf(buf, sizeof(buf), "%d", channel_effective_mode(i));
        WritePrivateProfileStringA(section, "Mode", buf, path);
        WritePrivateProfileStringA(section, "Band", BAND_STORE_NAMES[channel_effective_band(i)], path);
    }
    g_free(path);
    log_add_status_change("Save Config: current channel state written to file");
}

static void on_load_config_clicked(void) {
    char *path = pick_file("Load Configuration", false, "*.ini", "Config Files (*.ini)", NULL);
    int i, skipped = 0;
    if (!path) return;
    {
        int wanted[MAX_CHANNELS], protected_count = 0;
        bool authorized = true;
        for (i = 0; i < MAX_CHANNELS; i++) {
            char section[16];
            g_snprintf(section, sizeof(section), "Unit%d", i + 1);
            wanted[i] = (int)GetPrivateProfileIntA(section, "Mode", -1, path);
            if (wanted[i] < 0 || wanted[i] >= PROTO_MODE_COUNT || g_kill_switch_tripped[i] ||
                (uint8_t)wanted[i] == channel_effective_mode(i)) {
                wanted[i] = -1;
            } else if (proto_mode_needs_password((uint8_t)wanted[i])) {
                protected_count++;
            }
        }
        if (protected_count > 0) {
            char target[48];
            uint8_t first = PROTO_MODE_SINGLE;
            for (i = 0; i < MAX_CHANNELS; i++) {
                if (wanted[i] >= 0 && proto_mode_needs_password((uint8_t)wanted[i])) {
                    first = (uint8_t)wanted[i];
                    break;
                }
            }
            g_snprintf(target, sizeof(target), "%d unit%s from the config", protected_count, protected_count == 1 ? "" : "s");
            authorized = request_mode_password(first, target);
        }
        for (i = 0; i < MAX_CHANNELS; i++) {
            if (wanted[i] >= 0 && (authorized || !proto_mode_needs_password((uint8_t)wanted[i]))) {
                channel_set_mode(i, (uint8_t)wanted[i]);
            }
            ui_sync_mode_combo(i);
        }
        if (protected_count > 0 && !authorized) {
            char msg[112];
            g_snprintf(msg, sizeof(msg), "Load Config: %d unit%s kept their current mode (no authorization)",
                       protected_count, protected_count == 1 ? "" : "s");
            log_add_status_change(msg);
        }
    }
    for (i = 0; i < MAX_CHANNELS; i++) {
        char section[16];
        int level;
        g_snprintf(section, sizeof(section), "Unit%d", i + 1);
        level = (int)GetPrivateProfileIntA(section, "Level", LEVEL_LOW, path);
        if (level < LEVEL_LOW || level > LEVEL_HIGH) level = LEVEL_LOW;
        if (GetPrivateProfileIntA(section, "Output", 0, path) != 0) {
            if (!g_kill_switch_tripped[i]) channel_set_level(i, level); else skipped++;
        } else {
            channel_turn_output_off(i);
        }
    }
    for (i = 0; i < MAX_CHANNELS; i++) {
        char section[16], name[8];
        int band;
        g_snprintf(section, sizeof(section), "Unit%d", i + 1);
        GetPrivateProfileStringA(section, "Band", "", name, sizeof(name), path);
        band = band_from_store_name(name);
        if (band >= 0 && !g_kill_switch_tripped[i] && channel_has_split_bands(i)) channel_set_band(i, (uint8_t)band);
        ui_refresh_band_controls(i);
    }
    g_free(path);
    if (skipped > 0) {
        char msg[128];
        g_snprintf(msg, sizeof(msg), "Load Config: channel state applied from file (%d skipped - kill switch tripped)", skipped);
        log_add_status_change(msg);
    } else {
        log_add_status_change("Load Config: channel state applied from file");
    }
}

static void csv_row(FILE *f, const char *const *fields, int count) {
    int i;
    for (i = 0; i < count; i++) {
        const char *p;
        fputc('"', f);
        for (p = fields[i]; *p; p++) {
            if (*p == '"') fputc('"', f);
            fputc(*p, f);
        }
        fputc('"', f);
        fputs(i == count - 1 ? "\r\n" : ",", f);
    }
}

static void on_save_report_clicked(void) {
    static const char *const columns[] = {"Channel", "Output", "Mode", "Band", "Frequency", "Level", "Kill switch",
                                          "Total uptime", "Last session", "Last session ended"};
    char *path = pick_file("Save System Report", true, "*.csv", "CSV Files (*.csv)", "system_report.csv");
    FILE *f;
    char company[64], line[256], buf[64];
    const char *row[10];
    SYSTEMTIME st;
    float avg;
    int i, tripped = 0;
    GPtrArray *lines;
    if (!path) return;
    f = fopen(path, "wb");
    if (!f) {
        ui_show_warning_with_error("Save Report: could not write the file", g_strerror(errno));
        g_free(path);
        return;
    }
    fputs("\xEF\xBB\xBF", f);
    get_company_name(company, sizeof(company));
    g_snprintf(line, sizeof(line), "%s - System Report", company);
    row[0] = line;
    csv_row(f, row, 1);
    GetLocalTime(&st);
    g_snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
               st.wSecond);
    row[0] = "Generated";
    row[1] = buf;
    csv_row(f, row, 2);
    if (sensor_average_temperature(&g_sensor, &avg)) {
        g_snprintf(buf, sizeof(buf), "%d.%d C", (int)avg, (int)(avg * 10) % 10);
    } else {
        g_strlcpy(buf, "no reading", sizeof(buf));
    }
    row[0] = "Average amplifier temperature";
    row[1] = buf;
    csv_row(f, row, 2);
    line[0] = '\0';
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (g_kill_switch_tripped[i]) {
            g_snprintf(line + strlen(line), sizeof(line) - strlen(line), "%sCH%02d", tripped ? ", " : "", i + 1);
            tripped++;
        }
    }
    if (tripped) g_strlcat(line, " tripped", sizeof(line)); else g_strlcpy(line, "clear", sizeof(line));
    row[0] = "Kill switch";
    row[1] = line;
    csv_row(f, row, 2);
    fputs("\r\n", f);
    csv_row(f, columns, 10);
    for (i = 0; i < MAX_CHANNELS; i++) {
        const ChannelState *ch = channels_get(i);
        char unit[8], mode[48], range[24], uptime[24], last[24], last_date[12];
        int band = ch->band, freq = channel_band_freq_mhz(i, band), half = channel_band_bandwidth_mhz(i, band) / 2;
        g_snprintf(unit, sizeof(unit), "CH %02d", i + 1);
        g_snprintf(mode, sizeof(mode), "%s (%s)", proto_mode_label(ch->mode), proto_mode_name(ch->mode));
        g_snprintf(range, sizeof(range), "%d-%d MHz", freq - half, freq + half);
        format_uptime(uptime, sizeof(uptime), channel_uptime_seconds(i));
        if (g_session_count[i] > 0) {
            format_uptime(last, sizeof(last), g_session_history[i][0].seconds);
            g_strlcpy(last_date, g_session_history[i][0].date, sizeof(last_date));
        } else {
            last[0] = last_date[0] = '\0';
        }
        row[0] = unit;
        row[1] = ch->output_on ? "ON" : "OFF";
        row[2] = mode;
        row[3] = channel_band_long_name(i, band);
        row[4] = range;
        row[5] = ch->output_on ? LEVEL_LABELS[ch->level] : "Off";
        row[6] = g_kill_switch_tripped[i] ? "TRIPPED" : "ok";
        row[7] = uptime;
        row[8] = last;
        row[9] = last_date;
        csv_row(f, row, 10);
    }
    fputs("\r\n", f);
    row[0] = "Log";
    csv_row(f, row, 1);
    lines = log_lines();
    for (i = 0; i < (int)lines->len; i++) {
        row[0] = g_ptr_array_index(lines, i);
        csv_row(f, row, 1);
    }
    g_ptr_array_free(lines, TRUE);
    fclose(f);
    g_free(path);
    log_add_status_change("Save Report: system report written");
}

/* --------------------------------------------------- per-unit refresh */
typedef struct {
    bool valid, busy, output_on, tripped;
    int level;
} ChannelUiCache;
static ChannelUiCache g_ui_cache[MAX_CHANNELS];

static void ui_invalidate_all_channel_cache(void) {
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) g_ui_cache[i].valid = false;
}

static void ui_refresh_channel(int index) {
    const ChannelState *ch = channels_get(index);
    ChannelUiCache *c = &g_ui_cache[index];
    bool tripped = g_kill_switch_tripped[index];
    if (c->valid && c->busy == ch->busy && c->output_on == ch->output_on && c->level == ch->level &&
        c->tripped == tripped) {
        return;
    }
    if (c->valid && c->busy && !ch->busy) {
        char line[96];
        g_snprintf(line, sizeof(line), "Unit %d: %s", index + 1, ch->last_command);
        log_add_status_change(line);
    }
    if (tripped) {
        g_strlcpy(g_ch_status[index], "TRIPPED - reset?", sizeof(g_ch_status[index]));
    } else if (ch->busy) {
        g_strlcpy(g_ch_status[index], "SENDING...", sizeof(g_ch_status[index]));
    } else if (ch->output_on && conn_is_connected(&g_conn)) {
        gchar *up = g_ascii_strup(LEVEL_LABELS[ch->level], -1);
        g_strlcpy(g_ch_status[index], up, sizeof(g_ch_status[index]));
        g_free(up);
    } else {
        g_strlcpy(g_ch_status[index], "STANDBY", sizeof(g_ch_status[index]));
    }
    c->valid = true;
    c->busy = ch->busy;
    c->output_on = ch->output_on;
    c->level = ch->level;
    c->tripped = tripped;
    ui_dirty();
}

static void ui_refresh_all_channels(void) {
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) {
        ui_refresh_band_controls(i);
        ui_refresh_channel(i);
    }
}

void app_gauge_input(int idx, int y, int h) {
    const ChannelState *ch = channels_get(idx);
    int band = h > 0 ? y * 4 / h : 0, level;
    if (band < 0) band = 0;
    if (band > 3) band = 3;
    level = 3 - band;
    if (level != LEVEL_OFF && !ch->output_on) return;
    if (level == LEVEL_OFF || !g_kill_switch_tripped[idx]) {
        bool changed = level != channel_effective_level(idx);
        channel_set_level(idx, level);
        if (changed) play_sound(level == LEVEL_HIGH ? SOUND_HIGH : SOUND_NORMAL);
        ui_dirty();
    }
}

void app_card_clicked(int idx) {
    g_channel_selected[idx] = !g_channel_selected[idx];
    ui_refresh_bulk_selected_label();
    bulk_set_rowselect_combo(GRID_ROWS + 1);
}

/* ------------------------------------------------------- the commands */
void app_command(int id) {
    if (id >= B_GLOBAL_COUNT) {
        int idx = (id - B_GLOBAL_COUNT) / P_COUNT, part = (id - B_GLOBAL_COUNT) % P_COUNT;
        switch (part) {
            case P_SET: on_channel_set_mode_clicked(idx); break;
            case P_BAND_FL:
            case P_BAND_UL:
            case P_BAND_DL: on_band_clicked(idx, part - P_BAND_FL); break;
            case P_ON:
                if (!g_kill_switch_tripped[idx]) {
                    channel_turn_output_on(idx);
                    play_sound(SOUND_NORMAL);
                } else {
                    play_sound(SOUND_ERROR);
                }
                break;
            case P_OFF:
                channel_turn_output_off(idx);
                play_sound(SOUND_NORMAL);
                break;
            case P_STATUS: on_unit_kill_reset(idx); break;
            case P_SELECT: app_card_clicked(idx); break;
            default: break;
        }
        ui_dirty();
        return;
    }
    switch (id) {
        case B_REFRESH: refresh_port_list(); break;
        case B_CONNECT: on_connect_clicked(); break;
        case B_SENSOR_REFRESH: refresh_sensor_port_list(); break;
        case B_SENSOR_CONNECT: on_sensor_connect_clicked(); break;
        case B_HIGHEST_TEMPS: on_highest_temp_log_clicked(); break;
        case B_SOUND: set_sound_enabled(!g_sound_enabled); break;
        case B_BULK_TOGGLE:
            g_bulk_select_mode = !g_bulk_select_mode;
            ctl_set_text(B_BULK_TOGGLE, g_bulk_select_mode ? "Card Click: On" : "Card Click: Off");
            ui_update_all_select_checkbox_visibility();
            ui_refresh_bulk_target_buttons_enabled();
            break;
        case B_BULK_SET: {
            int sel = gtk_combo_box_get_active(GTK_COMBO_BOX(g_bulk_mode_combo));
            if (sel >= 0 && sel < PROTO_MODE_COUNT) bulk_apply_mode((uint8_t)sel);
            break;
        }
        case B_BULK_ON:
            bulk_turn_output_on();
            g_bulk_last_power_action = BULK_POWER_ON;
            break;
        case B_BULK_OFF:
            bulk_turn_output_off();
            g_bulk_last_power_action = BULK_POWER_OFF;
            break;
        case B_BULK_CLEAR: bulk_clear_selection(); break;
        case B_BULK_SELECT_ALL: bulk_select_all(); break;
        case B_BULK_HIGH: bulk_apply_level(LEVEL_HIGH); break;
        case B_BULK_MID: bulk_apply_level(LEVEL_MEDIUM); break;
        case B_BULK_LOW: bulk_apply_level(LEVEL_LOW); break;
        case B_BULK_LEVEL_OFF: bulk_apply_level(LEVEL_OFF); break;
        case B_SPECTRUM_ALL: g_spectrum_show_all = true; break;
        case B_UPTIME_HISTORY: on_uptime_history_clicked(); break;
        case B_LOG_VIEW: on_log_view_clicked(); break;
        case B_LOG_CLEAR: gtk_list_store_clear(g_log_store); break;
        case B_CLOSE_ALL: on_close_all_clicked(); break;
        case B_OPEN_ALL: on_open_all_clicked(); break;
        case B_OPEN_LOG: on_open_log_clicked(); break;
        case B_ICON: show_icon_menu(); break;
        case B_LOAD_CONFIG: on_load_config_clicked(); break;
        case B_SAVE_CONFIG: on_save_config_clicked(); break;
        case B_RESET_DEFAULT: on_reset_to_default_clicked(); break;
        case B_SAVE_REPORT: on_save_report_clicked(); break;
        case B_THEME: on_theme_toggle_clicked(); break;
        default: break;
    }
    ui_dirty();
}

void app_combo_changed(GtkWidget *combo) {
    if (g_combo_guard) return;
    if (combo == g_spectrum_combo) {
        int sel = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
        if (sel >= 0) {
            g_spectrum_unit = sel;
            g_spectrum_show_all = false;
            ui_dirty();
        }
    } else if (combo == g_bulk_row_combo) {
        int sel = gtk_combo_box_get_active(GTK_COMBO_BOX(combo));
        if (sel >= 0 && sel < GRID_ROWS) bulk_select_row(sel);
        else if (sel == GRID_ROWS) bulk_select_all();
    }
}

/* ------------------------------------------------------ start / tick */
void app_init_state(void) {
    ConnectionCallbacks cb;
    int i;
    for (i = 0; i < MAX_CHANNELS; i++) {
        int freq = channel_freq_mhz(i), half = channel_bandwidth_mhz(i) / 2;
        g_snprintf(g_ch_freq[i], sizeof(g_ch_freq[i]), "%d-%d MHz", freq - half, freq + half);
        g_strlcpy(g_ch_status[i], "STANDBY", sizeof(g_ch_status[i]));
        g_strlcpy(g_ch_uptime[i], "Up 00:00:00", sizeof(g_ch_uptime[i]));
    }
    refresh_port_list();
    refresh_sensor_port_list();
    load_sensor_port();
    load_session_history();
    load_sound_setting();
    get_company_name(g_company_name, sizeof(g_company_name));
    load_custom_logo();
    apply_custom_icon();
    memset(&cb, 0, sizeof(cb));
    cb.on_connected_changed = conn_on_connected_changed;
    cb.on_error = conn_on_error;
    conn_init(&g_conn, cb);
    channels_init(&g_conn);
    channels_set_tx_hook(tx_on_result);
    sensor_init(&g_sensor);
    for (i = 0; i < SENSOR_MAX_UNITS; i++) sensor_set_unit_address(&g_sensor, i, SENSOR_UNIT_ADDR_DEFAULT[i]);
    sensor_log_load_state();
    sensor_shared_open_reader(&g_sensor_shared);
    set_channel_controls_enabled(false);
    ui_refresh_all_channels();
    ui_refresh_sensor();
}

void app_startup_connect(void) {
    loading_show("Connecting...");
    on_connect_clicked();
    auto_connect_sensor_on_startup();
    loading_hide();
}

void app_tick(void) {
    static int rs422_retry, shared_retry;
    int ci;
    conn_poll(&g_conn);
    if (!conn_is_connected(&g_conn)) {
        if (++rs422_retry >= 50) {
            rs422_retry = 0;
            on_connect_clicked();
        }
    } else {
        rs422_retry = 0;
    }
    channels_poll();
    ui_refresh_all_channels();
    if (g_sensor_shared.mapping == NULL && ++shared_retry >= 10) {
        shared_retry = 0;
        sensor_shared_open_reader(&g_sensor_shared);
    }
    if (!sensor_shared_read_if_fresh(&g_sensor_shared, &g_sensor)) {
        sensor_poll(&g_sensor);
        sensor_log_tick(&g_sensor);
    }
    ui_refresh_sensor();
    check_kill_switch();
    update_temp_status();
    for (ci = 0; ci < MAX_CHANNELS; ci++) {
        bool on = channels_get(ci)->output_on;
        if (on && !g_channel_on_prev[ci]) {
            g_channel_on_since_ms[ci] = GetTickCount64();
        } else if (!on && g_channel_on_prev[ci]) {
            ULONGLONG session = (GetTickCount64() - g_channel_on_since_ms[ci]) / 1000;
            g_channel_uptime_base_seconds[ci] += session;
            record_session(ci, session);
        }
        g_channel_on_prev[ci] = on;
    }
    if (++g_uptime_tick_counter % 10 == 0) {
        for (ci = 0; ci < MAX_CHANNELS; ci++) {
            char up[24];
            format_uptime(up, sizeof(up), channel_uptime_seconds(ci));
            g_snprintf(g_ch_uptime[ci], sizeof(g_ch_uptime[ci]), "Up %s", up);
        }
        ui_dirty();
    } else {
        GdkRectangle r = spectrum_rect();
        gtk_widget_queue_draw_area(g_page, r.x, r.y, r.width, r.height);
    }
}

/* -------------------------------------------------------------- close */
static void end_running_sessions(void) {
    int ci;
    for (ci = 0; ci < MAX_CHANNELS; ci++) {
        if (g_channel_on_prev[ci]) {
            record_session(ci, (GetTickCount64() - g_channel_on_since_ms[ci]) / 1000);
            g_channel_on_prev[ci] = false;
        }
    }
}

enum { CLOSE_OFF = 1, CLOSE_KEEP = 2 };

bool app_close_requested(void) {
    GtkWidget *d = gtk_dialog_new_with_buttons("Terminate ECM Controller", GTK_WINDOW(g_window),
                                               GTK_DIALOG_MODAL | GTK_DIALOG_DESTROY_WITH_PARENT, "Turn Off and Close",
                                               CLOSE_OFF, "Keep Running and Close", CLOSE_KEEP, "Cancel",
                                               GTK_RESPONSE_CANCEL, NULL);
    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(d)), *label;
    gint choice;
    label = gtk_label_new("Every channel's state will be saved either way. Choose what happens to them before the app closes:");
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 50);
    gtk_container_set_border_width(GTK_CONTAINER(area), 10);
    gtk_box_pack_start(GTK_BOX(area), label, FALSE, FALSE, 0);
    gtk_dialog_set_default_response(GTK_DIALOG(d), CLOSE_OFF);
    gtk_widget_show_all(d);
    choice = gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
    if (choice != CLOSE_OFF && choice != CLOSE_KEEP) return false;
    loading_show(choice == CLOSE_OFF ? "Saving state and shutting down..." : "Saving state...");
    end_running_sessions();
    save_last_state_to_ini();
    if (choice == CLOSE_OFF) {
        int i;
        for (i = 0; i < MAX_CHANNELS; i++) channel_turn_output_off(i);
        log_add_status_change("App closing: last state saved, every channel commanded OFF");
        /* The OFF commands go out one per CHANNEL_SEND_SETTLE_MS from
         * channels_poll(); keep polling until every one has really been
         * sent (all units idle), at most ~10 s. */
        for (i = 0; i < 400; i++) {
            int u;
            bool busy = false;
            channels_poll();
            for (u = 0; u < MAX_CHANNELS; u++) busy = busy || channels_get(u)->busy;
            if (!busy && i > 2) break;
            Sleep(25);
        }
    } else {
        log_add_status_change("App closing: last state saved, channels left running");
    }
    loading_hide();
    return true;
}

void app_shutdown(void) {
    if (conn_is_connected(&g_conn)) {
        g_expected_disconnect = true;
        conn_disconnect(&g_conn);
    }
    if (sensor_is_connected(&g_sensor)) sensor_disconnect(&g_sensor);
}
