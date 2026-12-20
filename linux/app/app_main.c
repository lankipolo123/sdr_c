/* ECM Controller for Linux: the window, the layout (relayout_for_size()
 * from main.c, same numbers), the few real GTK widgets (drop-down lists,
 * activity log), mouse input on the hand-drawn controls, theme colours,
 * the 100 ms tick and the single-instance lock. */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#include "app.h"

Layout L;
Theme T;
const Rgb COLOR_LEVEL_MEDIUM = {224 / 255.0, 146 / 255.0, 34 / 255.0};
const Rgb COLOR_RESET_DEFAULT = {200 / 255.0, 200 / 255.0, 200 / 255.0};
Ctl g_ctl[B_TOTAL];

GtkWidget *g_window, *g_page;
GtkWidget *g_port_combo, *g_baud_combo, *g_databits_combo, *g_parity_combo;
GtkWidget *g_sensor_port_combo, *g_bulk_mode_combo, *g_bulk_row_combo, *g_spectrum_combo;
GtkWidget *g_mode_combo[MAX_CHANNELS];
GtkWidget *g_log_scroll, *g_log_tree;
GtkListStore *g_log_store;
bool g_combo_guard;

static GtkWidget *g_scroller, *g_events;
static GtkCssProvider *g_css;
static int g_pressed = -1;     /* control under the mouse button, or -1 */
static int g_gauge_drag = -1;  /* unit whose level gauge is being dragged */

/* ------------------------------------------------------------- colours */
void apply_theme(void) {
    if (g_light_mode) {
        T.page = RGB8(242, 243, 245);
        T.panel = RGB8(255, 255, 255);
        T.text = RGB8(28, 30, 33);
        T.muted = RGB8(110, 113, 118);
        T.accent = RGB8(15, 110, 158);
        T.accent_dis = RGB8(206, 208, 212);
        T.header = RGB8(20, 120, 170);
        T.field = RGB8(236, 237, 240);
        T.connected = RGB8(46, 155, 78);
        T.disconnected = RGB8(198, 60, 60);
        T.dot = RGB8(214, 216, 220);
        T.panel_border = RGB8(219, 221, 225);
        T.shadow = RGB8(210, 211, 214);
    } else {
        T.page = RGB8(32, 33, 36);
        T.panel = RGB8(43, 45, 49);
        T.text = RGB8(232, 233, 234);
        T.muted = RGB8(154, 156, 160);
        T.accent = RGB8(26, 133, 184);
        T.accent_dis = RGB8(90, 90, 94);
        T.header = RGB8(58, 168, 221);
        T.field = RGB8(23, 24, 26);
        T.connected = RGB8(58, 181, 94);
        T.disconnected = RGB8(224, 90, 90);
        T.dot = RGB8(50, 52, 57);
        T.panel_border = RGB8(63, 66, 71);
        T.shadow = RGB8(14, 15, 17);
    }
    if (g_css) {
        char css[4096];
#define C(c) (int)((c).r * 255 + 0.5), (int)((c).g * 255 + 0.5), (int)((c).b * 255 + 0.5)
        g_snprintf(css, sizeof(css),
                   ".ecm-combo, .ecm-combo * { font: 12px Sans; }"
                   ".ecm-combo button { min-height: 0; min-width: 0; padding: 0 2px 0 4px; margin: 0;"
                   "  border: none; border-radius: 0; box-shadow: none; text-shadow: none; -gtk-icon-shadow: none;"
                   "  background-image: none; background-color: rgb(%d,%d,%d); color: rgb(%d,%d,%d); }"
                   ".ecm-combo arrow { color: rgb(%d,%d,%d); min-width: 12px; min-height: 12px; }"
                   ".ecm-combo cellview { color: rgb(%d,%d,%d); }"
                   ".ecm-log { background-color: rgb(%d,%d,%d); color: rgb(%d,%d,%d); font: 12px Sans; }"
                   ".ecm-log:selected { background-color: rgb(%d,%d,%d); color: #ffffff; }"
                   ".ecm-log-scroll { border: 1px solid rgb(%d,%d,%d); background-color: rgb(%d,%d,%d); }"
                   "menu, .menu, .ecm-menu { background-color: rgb(%d,%d,%d); color: rgb(%d,%d,%d); font: 12px Sans; }"
                   "menuitem { color: rgb(%d,%d,%d); padding: 4px 16px; }"
                   "menuitem:hover { background-color: rgb(%d,%d,%d); color: #ffffff; }"
                   ".ecm-text { background-color: rgb(%d,%d,%d); color: rgb(%d,%d,%d); font: 12px Monospace; }"
                   ".ecm-text text { background-color: rgb(%d,%d,%d); color: rgb(%d,%d,%d); }"
                   ".ecm-viewer { background-color: rgb(%d,%d,%d); }",
                   C(T.field), C(T.header), C(T.accent), C(T.header), C(T.field), C(T.text), C(T.accent),
                   C(T.panel_border), C(T.field), C(T.panel), C(T.text), C(T.text), C(T.accent), C(T.field), C(T.text),
                   C(T.field), C(T.text), C(T.panel));
#undef C
        gtk_css_provider_load_from_data(g_css, css, -1, NULL);
    }
}

/* -------------------------------------------------------------- layout */
static int channel_card_height(int client_h) {
    int avail = client_h - CONTENT_TOP - GRID_BOTTOM_MARGIN - (GRID_ROWS - 1) * CARD_GAP - MIN_SUMMARY_H - CARD_GAP;
    int h = avail / GRID_ROWS;
    return h < CARD_H ? CARD_H : h > CARD_H_MAX ? CARD_H_MAX : h;
}

static int channel_card_width(int client_w, int grid_left) {
    int w = (client_w - SIDEBAR_X - grid_left - (GRID_COLS - 1) * CARD_GAP) / GRID_COLS;
    return w < CARD_W ? CARD_W : w > CARD_W_MAX ? CARD_W_MAX : w;
}

static int sidebar_width_for(int client_w) {
    int extra = client_w - CLIENT_WIDTH, w = SIDEBAR_W;
    if (extra > 0) w += extra * 25 / 100;
    return w > SIDEBAR_W_MAX ? SIDEBAR_W_MAX : w;
}

int card_x(int idx) {
    return L.grid_left + (idx % GRID_COLS) * (L.card_w + CARD_GAP);
}

int card_y(int idx) {
    return CONTENT_TOP + (idx / GRID_COLS) * (L.card_h + CARD_GAP);
}

GdkRectangle card_child(int idx, int dx, int dy, int dw, int dh) {
    double sx = (double)L.card_w / CARD_W, sy = (double)L.card_h / CARD_H;
    GdkRectangle r;
    r.x = card_x(idx) + (int)(dx * sx + 0.5);
    r.y = card_y(idx) + (int)(dy * sy + 0.5);
    r.width = (int)(dw * sx + 0.5);
    r.height = (int)(dh * sy + 0.5);
    return r;
}

static void place(int id, int x, int y, int w, int h) {
    g_ctl[id].r.x = x;
    g_ctl[id].r.y = y;
    g_ctl[id].r.width = w;
    g_ctl[id].r.height = h;
}

static void place_card(int id, GdkRectangle r) {
    g_ctl[id].r = r;
}

static void move_widget(GtkWidget *w, int x, int y, int width, int height) {
    gtk_fixed_move(GTK_FIXED(g_page), w, x, y);
    gtk_widget_set_size_request(w, width, height);
}

static void relayout(int client_w, int client_h) {
    int i, sy;
    if (client_w < CLIENT_WIDTH) client_w = CLIENT_WIDTH;
    if (client_h < CLIENT_HEIGHT) client_h = CLIENT_HEIGHT;
    L.w = client_w;
    L.h = client_h;
    L.sidebar_w = sidebar_width_for(client_w);
    L.grid_left = SIDEBAR_X + L.sidebar_w + 10;
    L.card_h = channel_card_height(client_h);
    L.card_w = channel_card_width(client_w, L.grid_left);
    L.log_y = client_h - GRID_BOTTOM_MARGIN - LOG_PANEL_H;
    {
        int grid_bottom = CONTENT_TOP + GRID_ROWS * L.card_h + (GRID_ROWS - 1) * CARD_GAP;
        L.summary_y = grid_bottom + CARD_GAP;
        L.summary_h = client_h - GRID_BOTTOM_MARGIN - L.summary_y;
        if (L.summary_h < MIN_SUMMARY_H) L.summary_h = MIN_SUMMARY_H;
        L.summary_w = client_w - SIDEBAR_X - L.grid_left;
        L.mode_x = client_w - SIDEBAR_X - MODE_ICON_MARGIN - MODE_ICON_SIZE;
        L.avg_x = L.grid_left + 12 + COMMANDS_COL_W + COMMANDS_COL_GAP;
        L.highest_x = (L.avg_x + AVG_TEMP_BLOCK_W + L.mode_x) / 2 - HIGHEST_TEMP_BLOCK_W / 2;
        if (L.highest_x + HIGHEST_TEMP_BLOCK_W > L.mode_x) L.highest_x = L.mode_x - HIGHEST_TEMP_BLOCK_W;
        L.highest_w = HIGHEST_TEMP_BLOCK_W;
        /* Windows lets this block overlap AVG TEMP at ~1920 px (CLAUDE.md
         * "Known, not fixed"); here it takes the free space between them
         * instead and its text shrinks to fit. */
        if (L.highest_x < L.avg_x + AVG_TEMP_BLOCK_W + 10) {
            L.highest_x = L.avg_x + AVG_TEMP_BLOCK_W + 10;
            L.highest_w = L.mode_x - 10 - L.highest_x;
            if (L.highest_w < 200) L.highest_w = 200;
        }
    }
    gtk_widget_set_size_request(g_page, client_w, L.summary_y + L.summary_h + GRID_BOTTOM_MARGIN);

    /* header (fixed places) */
    place(B_REFRESH, 105 + CONN_X_SHIFT, 63, 64, 18);
    place(B_CONNECT, 177 + CONN_X_SHIFT, 63, 72, 18);
    place(B_SENSOR_REFRESH, 1025 + AMBIENT_X_SHIFT, 58, 64, 18);
    place(B_SENSOR_CONNECT, 1097 + AMBIENT_X_SHIFT, 58, 72, 18);
    place(B_HIGHEST_TEMPS, 1025 + AMBIENT_X_SHIFT, 110, 140, 24);
    place(B_SOUND, 1025 + AMBIENT_X_SHIFT, 140, 140, 24);
    place(B_BULK_TOGGLE, 740 + BULK_X_SHIFT, 22, 138, 22);
    place(B_BULK_SET, 710 + BULK_X_SHIFT, 54, 60, 20);
    place(B_BULK_ON, 470 + BULK_X_SHIFT, 84, 110, 22);
    place(B_BULK_OFF, 590 + BULK_X_SHIFT, 84, 110, 22);
    place(B_BULK_CLEAR, 470 + BULK_X_SHIFT, 116, 90, 20);
    place(B_BULK_SELECT_ALL, 568 + BULK_X_SHIFT, 116, 90, 20);
    place(B_BULK_HIGH, 790 + BULK_X_SHIFT, 54, 84, 18);
    place(B_BULK_MID, 790 + BULK_X_SHIFT, 76, 84, 18);
    place(B_BULK_LOW, 790 + BULK_X_SHIFT, 98, 84, 18);
    place(B_BULK_LEVEL_OFF, 790 + BULK_X_SHIFT, 120, 84, 18);
    move_widget(g_port_combo, 99 + CONN_X_SHIFT, 34, 90, 22);
    move_widget(g_baud_combo, 151 + CONN_X_SHIFT, 89, 90, 22);
    move_widget(g_databits_combo, 121 + CONN_X_SHIFT, 118, 45, 22);
    move_widget(g_parity_combo, 226 + CONN_X_SHIFT, 118, 70, 22);
    move_widget(g_sensor_port_combo, 1059 + AMBIENT_X_SHIFT, 34, 90, 22);
    move_widget(g_bulk_mode_combo, 470 + BULK_X_SHIFT, 54, 230, 22);
    move_widget(g_bulk_row_combo, 470 + BULK_X_SHIFT, 140, 188, 22);

    /* sidebar */
    place(B_SPECTRUM_ALL, SIDEBAR_X + L.sidebar_w - 12 - 60, SIDEBAR_CONTENT_TOP + 8, 60, 20);
    move_widget(g_spectrum_combo, 236, SIDEBAR_CONTENT_TOP + 8, 56, 22);
    place(B_LOG_CLEAR, SIDEBAR_X + L.sidebar_w - 12 - 60, L.log_y + 8, 60, 20);
    place(B_LOG_VIEW, SIDEBAR_X + L.sidebar_w - 12 - 60 - 8 - 76, L.log_y + 8, 76, 20);
    place(B_UPTIME_HISTORY, SIDEBAR_X + L.sidebar_w - 12 - 60 - 8 - 76 - 8 - 110, L.log_y + 8, 110, 20);
    move_widget(g_log_scroll, 22, L.log_y + 84, L.sidebar_w + SIDEBAR_X - 34, LOG_PANEL_H - 96);

    /* summary */
    sy = L.summary_y + SUMMARY_CONTENT_BLOCK_Y;
    place(B_CLOSE_ALL, L.grid_left + 12, sy + SUMMARY_CMD_ROW1_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_OPEN_ALL, L.grid_left + SUMMARY_CMD_COL2_X, sy + SUMMARY_CMD_ROW1_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_OPEN_LOG, L.grid_left + 12, sy + SUMMARY_CMD_ROW2_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_ICON, L.grid_left + SUMMARY_CMD_COL2_X, sy + SUMMARY_CMD_ROW2_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_LOAD_CONFIG, L.grid_left + 12, sy + SUMMARY_CMD_ROW3_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_SAVE_CONFIG, L.grid_left + SUMMARY_CMD_COL2_X, sy + SUMMARY_CMD_ROW3_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_RESET_DEFAULT, L.grid_left + 12, sy + SUMMARY_CMD_RESET_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_SAVE_REPORT, L.grid_left + SUMMARY_CMD_COL2_X, sy + SUMMARY_CMD_RESET_Y, SUMMARY_CMD_BTN_W, SUMMARY_CMD_ROW_H);
    place(B_THEME, L.mode_x, sy, MODE_ICON_SIZE, MODE_ICON_SIZE);

    /* cards (position_channel_card) */
    for (i = 0; i < MAX_CHANNELS; i++) {
        double sx = (double)L.card_w / CARD_W, syf = (double)L.card_h / CARD_H;
        int b;
        place(B_CH(i, P_SELECT), card_x(i) + L.card_w - (int)(24 * sx + 0.5), card_y(i) + (int)(6 * syf + 0.5), 16, 16);
        place_card(B_CH(i, P_SET), card_child(i, 110, 24, 32, 21));
        place_card(B_CH(i, P_ON), card_child(i, 8, 47, 60, 21));
        place_card(B_CH(i, P_OFF), card_child(i, 72, 47, 60, 21));
        place_card(B_CH(i, P_STATUS), card_child(i, 8, 70, 130, 14));
        place_card(B_CH(i, P_GAUGE), card_child(i, 148, 24, 40, 72));
        for (b = 0; b < 3; b++) place_card(B_CH(i, P_BAND_FL + b), card_child(i, 242, 28 + b * 22, 24, 18));
        {
            GdkRectangle r = card_child(i, 8, 24, 98, 21);
            move_widget(g_mode_combo[i], r.x, r.y, r.width, 22);
        }
    }
    gtk_widget_queue_draw(g_page);
}

static int g_last_alloc_w = -1, g_last_alloc_h = -1;

static gboolean relayout_idle(gpointer data) {
    (void)data;
    relayout(g_last_alloc_w, g_last_alloc_h);
    return G_SOURCE_REMOVE;
}

static void on_scroller_size(GtkWidget *w, GdkRectangle *alloc, gpointer data) {
    (void)w;
    (void)data;
    if (alloc->width != g_last_alloc_w || alloc->height != g_last_alloc_h) {
        g_last_alloc_w = alloc->width;
        g_last_alloc_h = alloc->height;
        g_idle_add(relayout_idle, NULL);
    }
}

/* ------------------------------------------------------------ controls */
void ctl_enable(int id, bool on) {
    if (g_ctl[id].enabled != on) {
        g_ctl[id].enabled = on;
        gtk_widget_queue_draw(g_page);
    }
}

void ctl_set_text(int id, const char *text) {
    if (strcmp(g_ctl[id].text, text) != 0) {
        g_strlcpy(g_ctl[id].text, text, sizeof(g_ctl[id].text));
        gtk_widget_queue_draw(g_page);
    }
}

static void ctl_init(int id, const char *text) {
    g_ctl[id].exists = true;
    g_ctl[id].visible = true;
    g_ctl[id].enabled = true;
    g_strlcpy(g_ctl[id].text, text, sizeof(g_ctl[id].text));
}

static void init_controls(void) {
    static const char *const names[B_GLOBAL_COUNT] = {
        "Refresh", "Connect", "Refresh", "Connect", "Highest Temps", "Sound: On",
        "Card Click: Off", "Set", "ON", "OFF", "Clear", "Select All", "High", "Mid", "Low", "Off",
        "All", "Uptime History", "View Full", "Clear",
        "Emergency Shutdown", "Global Activate", "Open Csv Logs", "Icon", "Load Config", "Save Config",
        "Reset to Default", "Save Report", "Light Mode"};
    int i, b;
    for (i = 0; i < B_GLOBAL_COUNT; i++) ctl_init(i, names[i]);
    for (i = 0; i < MAX_CHANNELS; i++) {
        ctl_init(B_CH(i, P_SET), "Set");
        ctl_init(B_CH(i, P_ON), "ON");
        ctl_init(B_CH(i, P_OFF), "OFF");
        ctl_init(B_CH(i, P_SELECT), "");
        g_ctl[B_CH(i, P_SELECT)].visible = false;
        ctl_init(B_CH(i, P_GAUGE), "");
        ctl_init(B_CH(i, P_STATUS), "");
        for (b = 0; b < 3; b++) {
            if (channel_has_split_bands(i)) {
                ctl_init(B_CH(i, P_BAND_FL + b), channel_band_label(i, b));
            }
        }
    }
}

/* --------------------------------------------------------------- input */
static int ctl_at(double x, double y) {
    int i;
    for (i = B_TOTAL - 1; i >= 0; i--) {
        const Ctl *c = &g_ctl[i];
        if (c->exists && c->visible && x >= c->r.x && x < c->r.x + c->r.width && y >= c->r.y &&
            y < c->r.y + c->r.height) {
            return i;
        }
    }
    return -1;
}

static bool in_wordmark(double x, double y) {
    return x >= WORDMARK_LEFT && x < WORDMARK_RIGHT && y >= WORDMARK_TOP && y < WORDMARK_BOTTOM;
}

static void gauge_input(int idx, double y) {
    const GdkRectangle *r = &g_ctl[B_CH(idx, P_GAUGE)].r;
    app_gauge_input(idx, (int)(y - r->y), r->height);
}

static gboolean on_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    int id;
    (void)w;
    (void)data;
    if (ev->button != 1 || ev->type != GDK_BUTTON_PRESS) return FALSE;
    id = ctl_at(ev->x, ev->y);
    if (id >= 0 && !g_ctl[id].enabled) return TRUE; /* disabled controls swallow the click, like Windows */
    if (id >= B_GLOBAL_COUNT && (id - B_GLOBAL_COUNT) % P_COUNT == P_GAUGE) {
        g_gauge_drag = (id - B_GLOBAL_COUNT) / P_COUNT;
        gauge_input(g_gauge_drag, ev->y);
        return TRUE;
    }
    if (id >= 0) {
        g_pressed = id;
        return TRUE;
    }
    if (in_wordmark(ev->x, ev->y)) {
        app_wordmark_clicked();
        return TRUE;
    }
    if (g_bulk_select_mode) {
        int i;
        for (i = 0; i < MAX_CHANNELS; i++) {
            if (ev->x >= card_x(i) && ev->x < card_x(i) + L.card_w && ev->y >= card_y(i) && ev->y < card_y(i) + L.card_h) {
                app_card_clicked(i);
                break;
            }
        }
    }
    return TRUE;
}

static gboolean on_release(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    int id, pressed = g_pressed;
    (void)w;
    (void)data;
    if (ev->button != 1) return FALSE;
    g_gauge_drag = -1;
    g_pressed = -1;
    id = ctl_at(ev->x, ev->y);
    if (pressed >= 0 && id == pressed && g_ctl[id].enabled) app_command(id); /* BN_CLICKED fires on release */
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    static bool hand;
    bool want;
    (void)data;
    if (g_gauge_drag >= 0 && (ev->state & GDK_BUTTON1_MASK)) gauge_input(g_gauge_drag, ev->y);
    want = in_wordmark(ev->x, ev->y);
    if (want != hand && gtk_widget_get_window(w)) {
        GdkCursor *cur = want ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer") : NULL;
        gdk_window_set_cursor(gtk_widget_get_window(w), cur);
        if (cur) g_object_unref(cur);
        hand = want;
    }
    return FALSE;
}

/* ------------------------------------------------------------ widgets */
static GtkWidget *add_combo(const char *const *items, int count, int active) {
    GtkWidget *c = gtk_combo_box_text_new();
    int i;
    for (i = 0; i < count; i++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(c), items[i]);
    if (active >= 0) gtk_combo_box_set_active(GTK_COMBO_BOX(c), active);
    gtk_style_context_add_class(gtk_widget_get_style_context(c), "ecm-combo");
    gtk_widget_set_can_focus(c, FALSE);
    g_signal_connect(c, "changed", G_CALLBACK(app_combo_changed), NULL);
    gtk_fixed_put(GTK_FIXED(g_page), c, 0, 0);
    return c;
}

static void build_widgets(void) {
    static const char *const bauds[] = {"9600", "19200", "38400", "57600", "115200", "230400", "460800", "921600", "2000000"};
    static const char *const bits[] = {"5", "6", "7", "8"};
    static const char *const parity[] = {"None", "Odd", "Even", "Mark", "Space"};
    static const char *const rows[] = {"1st Row", "2nd Row", "3rd Row", "4th Row", "Select All", "Custom"};
    const char *modes[PROTO_MODE_COUNT], *units[MAX_CHANNELS];
    char unit_names[MAX_CHANNELS][4];
    int i;
    for (i = 0; i < PROTO_MODE_COUNT; i++) modes[i] = proto_mode_label((uint8_t)i);
    for (i = 0; i < MAX_CHANNELS; i++) {
        g_snprintf(unit_names[i], sizeof(unit_names[i]), "%d", i + 1);
        units[i] = unit_names[i];
    }
    g_combo_guard = true;
    g_port_combo = add_combo(NULL, 0, -1);
    g_baud_combo = add_combo(bauds, 9, 4);
    g_databits_combo = add_combo(bits, 4, 3);
    g_parity_combo = add_combo(parity, 5, 0);
    g_sensor_port_combo = add_combo(NULL, 0, -1);
    g_bulk_mode_combo = add_combo(modes, PROTO_MODE_COUNT, PROTO_MODE_WHITE_NOISE);
    g_bulk_row_combo = add_combo(rows, 6, 5);
    g_spectrum_combo = add_combo(units, MAX_CHANNELS, 0);
    for (i = 0; i < MAX_CHANNELS; i++) g_mode_combo[i] = add_combo(modes, PROTO_MODE_COUNT, PROTO_MODE_WHITE_NOISE);
    g_combo_guard = false;

    g_log_store = gtk_list_store_new(1, G_TYPE_STRING);
    g_log_tree = gtk_tree_view_new_with_model(GTK_TREE_MODEL(g_log_store));
    gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(g_log_tree), FALSE);
    {
        GtkCellRenderer *cell = gtk_cell_renderer_text_new();
        PangoAttrList *attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_font_features_new("liga 0, calt 0")); /* "->" stays "->" */
        g_object_set(cell, "attributes", attrs, NULL);
        pango_attr_list_unref(attrs);
        gtk_tree_view_insert_column_with_attributes(GTK_TREE_VIEW(g_log_tree), -1, "", cell, "text", 0, NULL);
    }
    gtk_style_context_add_class(gtk_widget_get_style_context(g_log_tree), "ecm-log");
    g_log_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_log_scroll), GTK_POLICY_ALWAYS, GTK_POLICY_ALWAYS);
    gtk_style_context_add_class(gtk_widget_get_style_context(g_log_scroll), "ecm-log-scroll");
    gtk_container_add(GTK_CONTAINER(g_log_scroll), g_log_tree);
    gtk_fixed_put(GTK_FIXED(g_page), g_log_scroll, 0, 0);
}

/* --------------------------------------------------------------- tick */
static gboolean on_tick(gpointer data) {
    (void)data;
    app_tick();
    return G_SOURCE_CONTINUE;
}

static gboolean on_startup(gpointer data) {
    (void)data;
    app_startup_connect();
    return G_SOURCE_REMOVE;
}

static gboolean on_delete(GtkWidget *w, GdkEvent *ev, gpointer data) {
    (void)w;
    (void)ev;
    (void)data;
    if (app_close_requested()) {
        app_shutdown();
        gtk_main_quit();
    }
    return TRUE;
}

/* ------------------------------------------------------ single instance */
static bool another_instance_running(void) {
    char path[512];
    const char *dir = g_get_user_runtime_dir();
    int fd;
    g_snprintf(path, sizeof(path), "%s/ECMController.lock", dir ? dir : "/tmp");
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return true;
    }
    return false; /* fd stays open (and locked) until the app exits */
}

int main(int argc, char **argv) {
    GdkPixbuf *icon;
    gtk_init(&argc, &argv);
    if (another_instance_running()) {
        GtkWidget *d = gtk_message_dialog_new(NULL, GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_OK,
                                              "ECM Controller is already running.");
        gtk_window_set_title(GTK_WINDOW(d), "Instance Running");
        gtk_dialog_run(GTK_DIALOG(d));
        return 0;
    }
    g_css = gtk_css_provider_new();
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(g_css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    apply_theme();

    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_window), "ECM Controller");
    gtk_window_set_default_size(GTK_WINDOW(g_window), CLIENT_WIDTH, CLIENT_HEIGHT);
    icon = make_logo_pixbuf(64);
    gtk_window_set_default_icon(icon);
    g_object_unref(icon);
    g_signal_connect(g_window, "delete-event", G_CALLBACK(on_delete), NULL);

    g_scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(g_scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    g_signal_connect(g_scroller, "size-allocate", G_CALLBACK(on_scroller_size), NULL);
    g_events = gtk_event_box_new();
    gtk_widget_add_events(g_events, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(g_events, "button-press-event", G_CALLBACK(on_press), NULL);
    g_signal_connect(g_events, "button-release-event", G_CALLBACK(on_release), NULL);
    g_signal_connect(g_events, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_page = gtk_fixed_new();
    g_signal_connect(g_page, "draw", G_CALLBACK(page_draw), NULL);
    gtk_container_add(GTK_CONTAINER(g_events), g_page);
    gtk_container_add(GTK_CONTAINER(g_scroller), g_events);
    gtk_container_add(GTK_CONTAINER(g_window), g_scroller);

    build_widgets();
    init_controls();
    relayout(CLIENT_WIDTH, CLIENT_HEIGHT);
    app_init_state();

    gtk_window_maximize(GTK_WINDOW(g_window));
    gtk_widget_show_all(g_window);
    g_idle_add(on_startup, NULL);
    g_timeout_add(100, on_tick, NULL);
    gtk_main();
    return 0;
}
