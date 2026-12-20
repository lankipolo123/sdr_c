/* ECM Controller for Linux (GTK 3) - shared declarations.
 *
 * The screen is a straight port of src/main.c (Win32): same layout numbers,
 * same colours, same behaviour, same settings file. Almost everything is
 * drawn by hand with cairo exactly where the Windows owner-draw code drew
 * it (app_draw.c); only drop-down lists and the activity log are real GTK
 * widgets. Clicks are hit-tested against the same rectangles (app_main.c).
 * The behaviour behind each button is in app_logic.c, ported function by
 * function from main.c and running the same shared core (channels.c,
 * connection.c, sensor.c, ...) through libtransit.so. */
#pragma once
#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdint.h>

#include "channels.h"
#include "connection.h"
#include "platform.h"
#include "protocol.h"
#include "sensor.h"
#include "sensor_log.h"
#include "sensor_shared.h"

/* ---------------------------------------------- layout (as in main.c) */
#define CLIENT_WIDTH 1764
#define CLIENT_HEIGHT 794
#define HEADER_H 180
#define CONTENT_TOP 194
#define CONN_X_SHIFT 256
#define AMBIENT_X_SHIFT (-428)
#define BULK_X_SHIFT 922
#define HEATMAP_LEFT 781
#define HEATMAP_RIGHT 1352
#define PANEL_CORNER_DIAMETER 24
#define CARD_CORNER_DIAMETER 16
#define BTN_CORNER_DIAMETER 16
#define PANEL_SHADOW_PX 5
#define CARD_SHADOW_PX 3
#define DOT_GRID_SPACING 8
#define DOT_GRID_SIZE 2
#define GRID_COLS 4
#define GRID_ROWS 4
#define CARD_W 272
#define CARD_H 110
#define CARD_GAP 12
#define CARD_H_MAX 160
#define CARD_W_MAX 400
#define GRID_BOTTOM_MARGIN 20
#define MODE_ICON_SIZE 220
#define MODE_ICON_MARGIN 60
#define COMMANDS_COL_W 280
#define COMMANDS_COL_GAP 40
#define SUMMARY_CMD_BTN_GAP 8
#define SUMMARY_CMD_BTN_W ((COMMANDS_COL_W - SUMMARY_CMD_BTN_GAP) / 2)
#define SUMMARY_CMD_COL2_X (12 + SUMMARY_CMD_BTN_W + SUMMARY_CMD_BTN_GAP)
#define SUMMARY_CMD_ROW_H 64
#define SUMMARY_CMD_ROW1_Y 0
#define SUMMARY_CMD_ROW2_Y 78
#define SUMMARY_CMD_ROW3_Y 156
#define SUMMARY_CMD_RESET_Y 234
#define SUMMARY_CMD_TOTAL_H (SUMMARY_CMD_RESET_Y + SUMMARY_CMD_ROW_H)
#define SUMMARY_CONTENT_Y 40
#define SUMMARY_CONTENT_BLOCK_Y 60
#define MIN_SUMMARY_H (SUMMARY_CONTENT_BLOCK_Y + \
                       (SUMMARY_CMD_TOTAL_H > MODE_ICON_SIZE ? SUMMARY_CMD_TOTAL_H : MODE_ICON_SIZE) + 20)
#define HIGHEST_TEMP_BLOCK_W 560
#define AVG_TEMP_BLOCK_W 420
#define SIDEBAR_X 10
#define SIDEBAR_W 430
#define SIDEBAR_W_MAX 600
#define SIDEBAR_CONTENT_TOP CONTENT_TOP
#define LOG_PANEL_H 260
#define WORDMARK_LEFT (SIDEBAR_X + 20)
#define WORDMARK_TOP (6 + 118)
#define WORDMARK_RIGHT (SIDEBAR_X + 250)
#define WORDMARK_BOTTOM (6 + 142)
#define KILL_SWITCH_THRESHOLD_C 40.0f
#define SESSION_HISTORY_LEN 5
#define TX_HISTORY_LEN 40

typedef struct {
    int w, h;            /* window client size */
    int sidebar_w, grid_left, card_w, card_h, log_y;
    int summary_y, summary_h, summary_w;
    int mode_x, avg_x, highest_x, highest_w;
} Layout;
extern Layout L;

int card_x(int idx);
int card_y(int idx);
/* A card child at main.c's design coordinates (dx, dy, dw, dh within a
 * CARD_W x CARD_H card), scaled to the current card size like
 * position_channel_card() does. */
GdkRectangle card_child(int idx, int dx, int dy, int dw, int dh);

/* -------------------------------------------------------------- colours */
typedef struct {
    double r, g, b;
} Rgb;
typedef struct {
    Rgb page, panel, text, muted, accent, accent_dis, header, field, connected, disconnected, dot, panel_border, shadow;
} Theme;
extern Theme T;
#define RGB8(r, g, b) ((Rgb){(r) / 255.0, (g) / 255.0, (b) / 255.0})
extern const Rgb COLOR_LEVEL_MEDIUM;
extern const Rgb COLOR_RESET_DEFAULT;
void apply_theme(void);

/* ----------------------------------------------- clickable "controls" */
enum {
    B_REFRESH, B_CONNECT, B_SENSOR_REFRESH, B_SENSOR_CONNECT, B_HIGHEST_TEMPS, B_SOUND,
    B_BULK_TOGGLE, B_BULK_SET, B_BULK_ON, B_BULK_OFF, B_BULK_CLEAR, B_BULK_SELECT_ALL,
    B_BULK_HIGH, B_BULK_MID, B_BULK_LOW, B_BULK_LEVEL_OFF,
    B_SPECTRUM_ALL, B_UPTIME_HISTORY, B_LOG_VIEW, B_LOG_CLEAR,
    B_CLOSE_ALL, B_OPEN_ALL, B_OPEN_LOG, B_ICON, B_LOAD_CONFIG, B_SAVE_CONFIG, B_RESET_DEFAULT, B_SAVE_REPORT,
    B_THEME,
    B_GLOBAL_COUNT
};
/* per unit card */
enum { P_SET, P_ON, P_OFF, P_SELECT, P_BAND_FL, P_BAND_UL, P_BAND_DL, P_GAUGE, P_STATUS, P_COUNT };
#define B_CH(idx, part) (B_GLOBAL_COUNT + (idx) * P_COUNT + (part))
#define B_TOTAL (B_GLOBAL_COUNT + MAX_CHANNELS * P_COUNT)

typedef struct {
    GdkRectangle r;
    char text[40];
    bool exists;   /* has a place on screen at all (band buttons only on split-band units) */
    bool visible;  /* ShowWindow */
    bool enabled;  /* EnableWindow */
} Ctl;
extern Ctl g_ctl[B_TOTAL];
void ctl_enable(int id, bool on);
void ctl_set_text(int id, const char *text);

/* -------------------------------------------------------- app state */
extern GtkWidget *g_window, *g_page;
extern GtkWidget *g_port_combo, *g_baud_combo, *g_databits_combo, *g_parity_combo;
extern GtkWidget *g_sensor_port_combo, *g_bulk_mode_combo, *g_bulk_row_combo, *g_spectrum_combo;
extern GtkWidget *g_mode_combo[MAX_CHANNELS];
extern GtkWidget *g_log_scroll, *g_log_tree;
extern GtkListStore *g_log_store;
extern bool g_combo_guard; /* set while code (not the user) changes a combo */

extern Connection g_conn;
extern Sensor g_sensor;
extern SensorShared g_sensor_shared;
extern bool g_light_mode, g_sound_enabled;
extern bool g_kill_switch_tripped[MAX_CHANNELS];
extern bool g_channel_selected[MAX_CHANNELS];
extern bool g_bulk_select_mode;
enum { BULK_POWER_NONE, BULK_POWER_ON, BULK_POWER_OFF };
extern int g_bulk_last_power_action;
extern bool g_spectrum_show_all;
extern int g_spectrum_unit;
extern char g_company_name[48];
extern GdkPixbuf *g_custom_logo;
extern char g_conn_status[24], g_sensor_status[24];
extern char g_ch_status[MAX_CHANNELS][24], g_ch_uptime[MAX_CHANNELS][24], g_ch_freq[MAX_CHANNELS][24];
extern bool g_highest_temp_today_valid;
extern float g_highest_temp_today_c;
extern int g_highest_temp_today_bay;
extern struct TxHist {
    long code;
    int unit;
} g_tx_history[TX_HISTORY_LEN];
extern int g_tx_count, g_tx_next;

/* ------------------------------------------------------------ shared */
extern const char *const LEVEL_LABELS[4];
extern const char *const TEMP_TIER_NAMES[5];
int temp_tier_for(float avg_c);
Rgb temp_tier_color(int tier);
Rgb vivid_thermal_color(float t);
Rgb ch_gauge_stop_color(int level);

/* app_draw.c */
gboolean page_draw(GtkWidget *w, cairo_t *cr, gpointer data);
GdkPixbuf *make_logo_pixbuf(int size);
GdkRectangle spectrum_rect(void);

/* app_logic.c */
void app_init_state(void);
void app_startup_connect(void);
void app_tick(void);
void app_command(int id);
void app_card_clicked(int idx);
void app_gauge_input(int idx, int y_in_gauge, int gauge_h);
void app_combo_changed(GtkWidget *combo);
void app_wordmark_clicked(void);
bool app_close_requested(void);
void app_shutdown(void);
void ui_dirty(void);
void log_add(const char *message);
void refresh_port_list(void);
void refresh_sensor_port_list(void);
void get_app_file(char *out, const char *name); /* data folder + name */
void get_ini_path(char *out);
