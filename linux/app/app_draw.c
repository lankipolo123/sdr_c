/* Everything the Windows build draws by hand (src/main.c owner-draw and
 * WM_PAINT code), redrawn with cairo at the same places and in the same
 * colours: page dots, panels, cards, logo, heat map, spectrum, level
 * gauges, TX link, temperature blocks and every button. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"

/* --------------------------------------------------------------- fonts */
enum { F_UI, F_HEADER, F_LOGO, F_MONO, F_SMALL, F_BIG, F_HUGE, F_HEAT_LABEL, F_HEAT_NUM, F_LEGEND, F_COUNT };
static PangoFontDescription *g_fonts[F_COUNT];

static PangoFontDescription *mkfont(const char *family, int px, PangoWeight weight) {
    PangoFontDescription *d = pango_font_description_new();
    pango_font_description_set_family(d, family);
    pango_font_description_set_absolute_size(d, px * PANGO_SCALE);
    pango_font_description_set_weight(d, weight);
    return d;
}

static void fonts_init(void) {
    if (g_fonts[0]) return;
    g_fonts[F_UI] = mkfont("Sans", 12, PANGO_WEIGHT_NORMAL);
    g_fonts[F_HEADER] = mkfont("Sans", 13, PANGO_WEIGHT_BOLD);
    g_fonts[F_LOGO] = mkfont("Sans", 16, PANGO_WEIGHT_HEAVY);
    g_fonts[F_MONO] = mkfont("Monospace", 12, PANGO_WEIGHT_NORMAL);
    g_fonts[F_SMALL] = mkfont("Sans", 9, PANGO_WEIGHT_NORMAL);
    g_fonts[F_BIG] = mkfont("Monospace", 72, PANGO_WEIGHT_BOLD);
    g_fonts[F_HUGE] = mkfont("Monospace", 100, PANGO_WEIGHT_BOLD);
    g_fonts[F_HEAT_LABEL] = mkfont("Monospace", 11, PANGO_WEIGHT_SEMIBOLD);
    g_fonts[F_HEAT_NUM] = mkfont("Monospace", 16, PANGO_WEIGHT_BOLD);
    g_fonts[F_LEGEND] = mkfont("Monospace", 9, PANGO_WEIGHT_SEMIBOLD);
}

/* ------------------------------------------------------------- helpers */
static void set_rgb(cairo_t *cr, Rgb c) {
    cairo_set_source_rgb(cr, c.r, c.g, c.b);
}

static void set_rgba(cairo_t *cr, Rgb c, double a) {
    cairo_set_source_rgba(cr, c.r, c.g, c.b, a);
}

static Rgb rgb_mix(Rgb a, Rgb b, double t) {
    Rgb r;
    r.r = a.r + (b.r - a.r) * t;
    r.g = a.g + (b.g - a.g) * t;
    r.b = a.b + (b.b - a.b) * t;
    return r;
}

static bool visible_area(cairo_t *cr, double x, double y, double w, double h) {
    double x1, y1, x2, y2;
    cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
    return !(x + w < x1 || y + h < y1 || x > x2 || y > y2);
}

/* RoundRect(left, top, right, bottom, d, d) */
static void round_rect_path(cairo_t *cr, double x, double y, double w, double h, double d) {
    double r = d / 2.0;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

/* filled + optional 1 px outline, like a GDI RoundRect with brush and pen */
static void round_rect(cairo_t *cr, double x, double y, double w, double h, double d, const Rgb *fill,
                       const Rgb *pen, double pen_w) {
    round_rect_path(cr, x + 0.5, y + 0.5, w - 1, h - 1, d);
    if (fill) {
        set_rgb(cr, *fill);
        if (pen) cairo_fill_preserve(cr); else cairo_fill(cr);
    }
    if (pen) {
        set_rgb(cr, *pen);
        cairo_set_line_width(cr, pen_w);
        cairo_stroke(cr);
    }
}

enum { AL_LEFT, AL_CENTER, AL_RIGHT };
enum { VA_TOP, VA_CENTER, VA_BOTTOM };

static PangoLayout *mk_layout_desc(cairo_t *cr, const char *s, const PangoFontDescription *desc) {
    PangoLayout *pl = pango_cairo_create_layout(cr);
    PangoAttrList *attrs = pango_attr_list_new();
    pango_attr_list_insert(attrs, pango_attr_font_features_new("liga 0, calt 0")); /* "->" stays "->" */
    pango_layout_set_attributes(pl, attrs);
    pango_attr_list_unref(attrs);
    pango_layout_set_font_description(pl, desc);
    pango_layout_set_text(pl, s, -1);
    return pl;
}

static PangoLayout *mk_layout(cairo_t *cr, const char *s, int font) {
    return mk_layout_desc(cr, s, g_fonts[font]);
}

/* the layout of s in font, shrunk until it is at most max_w wide */
static PangoLayout *mk_layout_fit(cairo_t *cr, const char *s, int font, int max_w) {
    PangoLayout *pl = mk_layout(cr, s, font);
    int w, h, px = pango_font_description_get_size(g_fonts[font]) / PANGO_SCALE;
    pango_layout_get_pixel_size(pl, &w, &h);
    while (w > max_w && px > 12) {
        PangoFontDescription *d = pango_font_description_copy(g_fonts[font]);
        px = px * 9 / 10;
        pango_font_description_set_absolute_size(d, px * PANGO_SCALE);
        g_object_unref(pl);
        pl = mk_layout_desc(cr, s, d);
        pango_font_description_free(d);
        pango_layout_get_pixel_size(pl, &w, &h);
    }
    return pl;
}

static void text_size(cairo_t *cr, const char *s, int font, int *w, int *h) {
    PangoLayout *pl = mk_layout(cr, s, font);
    pango_layout_get_pixel_size(pl, w, h);
    g_object_unref(pl);
}

static void text_in(cairo_t *cr, const char *s, int font, double x, double y, double w, double h, int halign,
                    int valign, Rgb c) {
    PangoLayout *pl = mk_layout(cr, s, font);
    int tw, th;
    double tx, ty;
    pango_layout_get_pixel_size(pl, &tw, &th);
    tx = halign == AL_CENTER ? x + (w - tw) / 2 : halign == AL_RIGHT ? x + w - tw : x;
    ty = valign == VA_CENTER ? y + (h - th) / 2 : valign == VA_BOTTOM ? y + h - th : y;
    set_rgb(cr, c);
    cairo_move_to(cr, floor(tx), floor(ty));
    pango_cairo_show_layout(cr, pl);
    g_object_unref(pl);
}

/* DT_CENTER | DT_WORDBREAK, vertically centred (the owner-draw buttons) */
static void text_wrapped(cairo_t *cr, const char *s, int font, double x, double y, double w, double h, Rgb c) {
    PangoLayout *pl = mk_layout(cr, s, font);
    int tw, th;
    pango_layout_set_width(pl, (int)(w * PANGO_SCALE));
    pango_layout_set_wrap(pl, PANGO_WRAP_WORD);
    pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER);
    pango_layout_get_pixel_size(pl, &tw, &th);
    set_rgb(cr, c);
    cairo_move_to(cr, x, floor(y + (h - th) / 2));
    pango_cairo_show_layout(cr, pl);
    g_object_unref(pl);
}

/* text filled with the thermal gradient (avg / highest temp blocks) */
static void gradient_layout(cairo_t *cr, PangoLayout *pl, double tx, double ty, double gx, double gw) {
    cairo_pattern_t *g = cairo_pattern_create_linear(gx, 0, gx + gw, 0);
    Rgb a = vivid_thermal_color(0.0f), b = vivid_thermal_color(1.0f);
    cairo_pattern_add_color_stop_rgb(g, 0, a.r, a.g, a.b);
    cairo_pattern_add_color_stop_rgb(g, 1, b.r, b.g, b.b);
    cairo_move_to(cr, tx, ty);
    pango_cairo_layout_path(cr, pl);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

static void vgradient_rect(cairo_t *cr, double x, double y, double w, double h, Rgb c0, Rgb c1, bool vertical) {
    cairo_pattern_t *g = vertical ? cairo_pattern_create_linear(0, y, 0, y + h) : cairo_pattern_create_linear(x, 0, x + w, 0);
    cairo_pattern_add_color_stop_rgb(g, 0, c0.r, c0.g, c0.b);
    cairo_pattern_add_color_stop_rgb(g, 1, c1.r, c1.g, c1.b);
    cairo_rectangle(cr, x, y, w, h);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
}

/* ----------------------------------------------------------- the logo */
static const int LOGO_LEFT_BASE[4][2] = {{-16, -32}, {-32, 0}, {-16, 32}, {0, 0}};
static const int LOGO_BEAM_BASE[3][2] = {{0, 0}, {-16, 32}, {16, 32}};

static void logo_poly(cairo_t *cr, double cx, double cy, int scale, int which) {
    int i;
    if (which == 2) {
        for (i = 0; i < 3; i++) {
            double x = cx + LOGO_BEAM_BASE[i][0] * scale / 100, y = cy + LOGO_BEAM_BASE[i][1] * scale / 100;
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
    } else {
        int sign = which == 0 ? 1 : -1;
        for (i = 0; i < 4; i++) {
            double x = cx + sign * LOGO_LEFT_BASE[i][0] * scale / 100, y = cy + LOGO_LEFT_BASE[i][1] * scale / 100;
            if (i == 0) cairo_move_to(cr, x, y); else cairo_line_to(cr, x, y);
        }
    }
    cairo_close_path(cr);
}

static void draw_logo(cairo_t *cr, double cx, double cy, int scale) {
    int i;
    cairo_set_source_rgb(cr, 1, 1, 1); /* silhouette, slightly bigger */
    for (i = 0; i < 3; i++) logo_poly(cr, cx, cy, scale * 106 / 100, i);
    cairo_fill(cr);
    set_rgb(cr, RGB8(66, 66, 66));
    logo_poly(cr, cx, cy, scale, 0);
    logo_poly(cr, cx, cy, scale, 1);
    cairo_fill(cr);
    set_rgb(cr, T.accent);
    logo_poly(cr, cx, cy, scale, 2);
    cairo_fill(cr);
}

GdkPixbuf *make_logo_pixbuf(int size) {
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
    cairo_t *cr = cairo_create(s);
    GdkPixbuf *pb;
    draw_logo(cr, size / 2.0, size / 2.0, size * 100 / 72);
    cairo_destroy(cr);
    pb = gdk_pixbuf_get_from_surface(s, 0, 0, size, size);
    cairo_surface_destroy(s);
    return pb;
}

/* ------------------------------------------------------- header icons */
enum { ICON_PLUG, ICON_WAVE, ICON_LIST };

static void header_icon(cairo_t *cr, int x, int y, int type) {
    set_rgb(cr, T.header);
    cairo_set_line_width(cr, 1);
    switch (type) {
        case ICON_PLUG:
            cairo_rectangle(cr, x + 3.5, y + 6.5, 7, 6);
            cairo_move_to(cr, x + 5.5, y + 6.5); cairo_line_to(cr, x + 5.5, y + 2);
            cairo_move_to(cr, x + 9.5, y + 6.5); cairo_line_to(cr, x + 9.5, y + 2);
            break;
        case ICON_WAVE:
            cairo_move_to(cr, x + 1.5, y + 7.5);
            cairo_line_to(cr, x + 4.5, y + 2.5);
            cairo_line_to(cr, x + 7.5, y + 12.5);
            cairo_line_to(cr, x + 10.5, y + 2.5);
            cairo_line_to(cr, x + 13.5, y + 12.5);
            break;
        default:
            cairo_move_to(cr, x + 2, y + 3.5); cairo_line_to(cr, x + 12, y + 3.5);
            cairo_move_to(cr, x + 2, y + 7.5); cairo_line_to(cr, x + 12, y + 7.5);
            cairo_move_to(cr, x + 2, y + 11.5); cairo_line_to(cr, x + 12, y + 11.5);
            break;
    }
    cairo_stroke(cr);
}

static void header_text(cairo_t *cr, const char *s, int x, int y) {
    text_in(cr, s, F_HEADER, x, y, 400, 18, AL_LEFT, VA_TOP, T.header);
}

static void muted_text(cairo_t *cr, const char *s, int x, int y) {
    text_in(cr, s, F_UI, x, y, 200, 16, AL_LEFT, VA_TOP, T.muted);
}

/* -------------------------------------------------------------- panels */
static void draw_panel(cairo_t *cr, int x, int y, int w, int h) {
    round_rect(cr, x, y, w, h, PANEL_CORNER_DIAMETER, &T.shadow, &T.shadow, 1);
    round_rect(cr, x, y, w - PANEL_SHADOW_PX, h - PANEL_SHADOW_PX, PANEL_CORNER_DIAMETER, &T.panel, &T.panel_border, 1);
}

static void draw_header_panel(cairo_t *cr) {
    int px = SIDEBAR_X, py = 6, pw = L.w - 2 * SIDEBAR_X, ph = HEADER_H;
    int ci;
    draw_panel(cr, px, py, pw, ph);
    { /* the four screws */
        const int r = 6, inset = PANEL_CORNER_DIAMETER / 2;
        int cx[4] = {px + inset, px + pw - PANEL_SHADOW_PX - inset, px + inset, px + pw - PANEL_SHADOW_PX - inset};
        int cy[4] = {py + inset, py + inset, py + ph - PANEL_SHADOW_PX - inset, py + ph - PANEL_SHADOW_PX - inset};
        for (ci = 0; ci < 4; ci++) {
            cairo_arc(cr, cx[ci], cy[ci], r, 0, 2 * M_PI);
            set_rgb(cr, RGB8(196, 199, 204));
            cairo_fill_preserve(cr);
            set_rgb(cr, RGB8(120, 123, 129));
            cairo_set_line_width(cr, 1);
            cairo_stroke(cr);
        }
    }
    { /* Bulk Actions box */
        int bx = px + 444 + BULK_X_SHIFT, by = py + 8, bw = 440, bh = 156;
        round_rect(cr, bx, by, bw, bh, CARD_CORNER_DIAMETER, &T.shadow, &T.shadow, 1);
        round_rect(cr, bx, by, bw - CARD_SHADOW_PX, bh - CARD_SHADOW_PX, CARD_CORNER_DIAMETER, &T.panel, &T.panel_border, 1);
    }
    /* logo + company name */
    if (g_custom_logo) {
        int bw = gdk_pixbuf_get_width(g_custom_logo), bh = gdk_pixbuf_get_height(g_custom_logo);
        double s = fmin(96.0 / bw, 96.0 / bh);
        int dw = (int)(bw * s + 0.5), dh = (int)(bh * s + 0.5);
        cairo_save(cr);
        cairo_translate(cr, px + 135 - dw / 2, py + 68 - dh / 2);
        cairo_scale(cr, s, s);
        gdk_cairo_set_source_pixbuf(cr, g_custom_logo, 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
    } else {
        draw_logo(cr, px + 135, py + 68, 100);
    }
    {
        PangoLayout *pl = mk_layout(cr, g_company_name, F_LOGO);
        PangoAttrList *attrs = pango_attr_list_new();
        int tw, th, width = 230 - 4;
        pango_attr_list_insert(attrs, pango_attr_letter_spacing_new(3 * PANGO_SCALE));
        pango_attr_list_insert(attrs, pango_attr_font_features_new("liga 0, calt 0"));
        pango_layout_set_attributes(pl, attrs);
        pango_layout_get_pixel_size(pl, &tw, &th);
        if (tw > width) { /* too wide: no letter spacing, then smaller font */
            int fpx;
            pango_layout_set_attributes(pl, NULL);
            pango_layout_get_pixel_size(pl, &tw, &th);
            for (fpx = 15; fpx >= 8 && tw > width; fpx--) {
                PangoFontDescription *f = mkfont("Sans", fpx, PANGO_WEIGHT_HEAVY);
                pango_layout_set_font_description(pl, f);
                pango_font_description_free(f);
                pango_layout_get_pixel_size(pl, &tw, &th);
            }
            pango_layout_set_width(pl, width * PANGO_SCALE);
            pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
            pango_layout_get_pixel_size(pl, &tw, &th);
        }
        set_rgb(cr, T.text);
        cairo_move_to(cr, px + 20 + (230 - tw) / 2, py + 118 + (24 - th) / 2);
        pango_cairo_show_layout(cr, pl);
        pango_attr_list_unref(attrs);
        g_object_unref(pl);
    }
}

static bool card_is_on(int idx) {
    return channels_get(idx)->output_on && conn_is_connected(&g_conn);
}

static void draw_card_panel(cairo_t *cr, int idx) {
    int x = card_x(idx), y = card_y(idx);
    bool selected = g_channel_selected[idx];
    bool on = card_is_on(idx);
    round_rect(cr, x, y, L.card_w, L.card_h, CARD_CORNER_DIAMETER, &T.shadow, &T.shadow, 1);
    if (selected || on) {
        round_rect(cr, x, y, L.card_w - CARD_SHADOW_PX, L.card_h - CARD_SHADOW_PX, CARD_CORNER_DIAMETER, &T.panel,
                   selected ? &T.header : &T.connected, 2);
    } else {
        round_rect(cr, x, y, L.card_w - CARD_SHADOW_PX, L.card_h - CARD_SHADOW_PX, CARD_CORNER_DIAMETER, &T.panel, NULL, 0);
    }
}

/* ----------------------------------------------------------- heat map */
static void draw_heatmap(cairo_t *cr) {
    const int x0 = HEATMAP_LEFT, y0 = 14, w = HEATMAP_RIGHT - HEATMAP_LEFT, h = 150;
    const int panel_radius = 14, legend_h = 22, dot_r = 6;
    Rgb corner[SENSOR_MAX_UNITS];
    int dot_x[SENSOR_MAX_UNITS], dot_y[SENSOR_MAX_UNITS];
    float lo = 0, hi = 0;
    bool any = false;
    int i, bx0 = x0, by0 = y0, bw = w, bh = h - legend_h;
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        const SensorState *st = sensor_get_state(&g_sensor, i);
        if (!st->has_reading) continue;
        if (!any || st->temperature_c < lo) lo = st->temperature_c;
        if (!any || st->temperature_c > hi) hi = st->temperature_c;
        any = true;
    }
    if (hi - lo < 2.0f) {
        float mid = (hi + lo) / 2.0f;
        lo = mid - 1.0f;
        hi = mid + 1.0f;
    }
    for (i = 0; i < SENSOR_MAX_UNITS; i++) {
        const SensorState *st = sensor_get_state(&g_sensor, i);
        corner[i] = st->has_reading ? vivid_thermal_color((st->temperature_c - lo) / (hi - lo))
                                    : (g_light_mode ? RGB8(205, 207, 211) : T.muted);
    }
    {
        int inset_x = bw * 34 / 100, inset_y = 28;
        dot_x[0] = bx0 + inset_x;      dot_y[0] = by0 + inset_y;
        dot_x[1] = bx0 + bw - inset_x; dot_y[1] = by0 + inset_y;
        dot_x[2] = bx0 + inset_x;      dot_y[2] = by0 + bh - inset_y;
        dot_x[3] = bx0 + bw - inset_x; dot_y[3] = by0 + bh - inset_y;
    }
    set_rgb(cr, T.panel);
    cairo_rectangle(cr, x0, y0, w, h);
    cairo_fill(cr);
    cairo_save(cr);
    round_rect_path(cr, x0, y0, w, h, panel_radius);
    cairo_clip(cr);
    { /* faint 4-corner colour wash */
        cairo_pattern_t *m = cairo_pattern_create_mesh();
        Rgb wash[4];
        for (i = 0; i < 4; i++) wash[i] = rgb_mix(T.field, corner[i], 0.09);
        cairo_mesh_pattern_begin_patch(m);
        cairo_mesh_pattern_move_to(m, x0, y0);
        cairo_mesh_pattern_line_to(m, x0 + w, y0);
        cairo_mesh_pattern_line_to(m, x0 + w, y0 + bh);
        cairo_mesh_pattern_line_to(m, x0, y0 + bh);
        cairo_mesh_pattern_set_corner_color_rgb(m, 0, wash[0].r, wash[0].g, wash[0].b);
        cairo_mesh_pattern_set_corner_color_rgb(m, 1, wash[1].r, wash[1].g, wash[1].b);
        cairo_mesh_pattern_set_corner_color_rgb(m, 2, wash[3].r, wash[3].g, wash[3].b);
        cairo_mesh_pattern_set_corner_color_rgb(m, 3, wash[2].r, wash[2].g, wash[2].b);
        cairo_mesh_pattern_end_patch(m);
        cairo_rectangle(cr, x0, y0, w, bh);
        cairo_set_source(cr, m);
        cairo_fill(cr);
        cairo_pattern_destroy(m);
    }
    { /* glow rings round each sensor */
        static const struct { int pct; int alpha; } rings[] = {{100, 28}, {78, 34}, {58, 42}, {40, 55}, {24, 72}, {12, 92}};
        int blob = (bw < bh ? bw : bh) * 7 / 10, c, ri;
        cairo_save(cr);
        cairo_rectangle(cr, x0, y0, w, bh);
        cairo_clip(cr);
        for (c = 0; c < SENSOR_MAX_UNITS; c++) {
            for (ri = 0; ri < 6; ri++) {
                cairo_arc(cr, dot_x[c], dot_y[c], blob * rings[ri].pct / 100, 0, 2 * M_PI);
                set_rgba(cr, corner[c], rings[ri].alpha / 255.0);
                cairo_fill(cr);
            }
        }
        cairo_restore(cr);
    }
    { /* faded logo in the middle */
        cairo_push_group(cr);
        draw_logo(cr, bx0 + bw / 2, by0 + bh / 2, 70);
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, 90 / 255.0);
    }
    for (i = 0; i < SENSOR_MAX_UNITS; i++) { /* sensor dots */
        cairo_arc(cr, dot_x[i], dot_y[i], 13, 0, 2 * M_PI);
        set_rgba(cr, T.accent, 110 / 255.0);
        cairo_fill(cr);
        cairo_arc(cr, dot_x[i], dot_y[i], dot_r, 0, 2 * M_PI);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_fill_preserve(cr);
        set_rgb(cr, T.accent);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
    { /* legend */
        static const Rgb stops[5] = {{70 / 255.0, 170 / 255.0, 90 / 255.0}, {210 / 255.0, 190 / 255.0, 60 / 255.0},
                                     {224 / 255.0, 146 / 255.0, 34 / 255.0}, {196 / 255.0, 90 / 255.0, 24 / 255.0},
                                     {214 / 255.0, 64 / 255.0, 56 / 255.0}};
        int ly = y0 + bh, bar_l = x0 + 40, bar_r = x0 + w - 40, seg, seg_w = (bar_r - bar_l) / 4;
        char lo_s[16], hi_s[16];
        for (seg = 0; seg < 4; seg++) {
            int sl = bar_l + seg * seg_w, sr = seg == 3 ? bar_r : sl + seg_w;
            vgradient_rect(cr, sl, ly + 8, sr - sl, 5, stops[seg], stops[seg + 1], false);
        }
        g_snprintf(lo_s, sizeof(lo_s), "%d.%dC", (int)lo, abs((int)(lo * 10) % 10));
        g_snprintf(hi_s, sizeof(hi_s), "%d.%dC", (int)hi, abs((int)(hi * 10) % 10));
        text_in(cr, lo_s, F_LEGEND, x0 + 6, ly, bar_l - 4 - (x0 + 6), legend_h, AL_LEFT, VA_CENTER, T.muted);
        text_in(cr, hi_s, F_LEGEND, bar_r + 4, ly, x0 + w - 6 - bar_r - 4, legend_h, AL_RIGHT, VA_CENTER, T.muted);
    }
    cairo_restore(cr);
    {
        Rgb border = any ? (g_light_mode ? T.accent : RGB8(200, 203, 209)) : T.panel_border;
        round_rect(cr, x0, y0, w, h, panel_radius, NULL, &border, 1);
    }
    for (i = 0; i < SENSOR_MAX_UNITS; i++) { /* BAY labels + readings */
        const SensorState *st = sensor_get_state(&g_sensor, i);
        bool left = (i == 0 || i == 2), top = (i == 0 || i == 1);
        const int margin = 12, block_w = 64, num_h = 18, label_h = 14, gap = 2;
        char label[12], num[16];
        int lx = left ? bx0 + margin : bx0 + bw - margin - block_w, ly, ny;
        Rgb shadow = g_light_mode ? RGB8(255, 255, 255) : RGB8(10, 10, 12);
        Rgb fg = g_light_mode ? T.text : RGB8(255, 255, 255);
        int al = left ? AL_LEFT : AL_RIGHT;
        g_snprintf(label, sizeof(label), "BAY %d", sensor_get_unit_address(&g_sensor, i));
        if (st->has_reading) {
            g_snprintf(num, sizeof(num), "%d.%dC", (int)st->temperature_c, abs((int)(st->temperature_c * 10) % 10));
        } else {
            g_strlcpy(num, "-", sizeof(num));
        }
        if (top) {
            ly = by0 + margin;
            ny = ly + label_h + gap;
        } else {
            ly = by0 + bh - margin - label_h;
            ny = ly - gap - num_h;
        }
        text_in(cr, label, F_HEAT_LABEL, lx + 1, ly + 1, block_w, label_h, al, VA_TOP, shadow);
        text_in(cr, label, F_HEAT_LABEL, lx, ly, block_w, label_h, al, VA_TOP, T.header);
        text_in(cr, num, F_HEAT_NUM, lx + 1, ny + 1, block_w, num_h, al, VA_TOP, shadow);
        text_in(cr, num, F_HEAT_NUM, lx, ny, block_w, num_h, al, VA_TOP, fg);
    }
}

/* ------------------------------------------------------------ spectrum */
static int spectrum_peak_pct(int level) {
    switch (level) {
        case LEVEL_LOW: return 40;
        case LEVEL_MEDIUM: return 70;
        case LEVEL_HIGH: return 100;
        default: return 0;
    }
}

static int spectrum_jitter(int amplitude) {
    if (amplitude <= 0) return 0;
    return (rand() % (2 * amplitude + 1)) - amplitude;
}

static int spectrum_height_pct(uint8_t mode, int px, int w, int peak_pct) {
    int fund_lo = w * 28 / 100, fund_hi = w * 46 / 100;
    int harm_lo = w * 66 / 100, harm_hi = w * 80 / 100;
    int harm_mid = (harm_lo + harm_hi) / 2;
    int val = 1 + spectrum_jitter(2);
    switch (mode) {
        case PROTO_MODE_WHITE_NOISE:
            if (px >= fund_lo && px <= fund_hi) {
                val = peak_pct - 6 + spectrum_jitter(9);
            } else if (px >= harm_lo && px <= harm_hi) {
                val = peak_pct * 28 / 100 + spectrum_jitter(6);
            }
            break;
        case PROTO_MODE_LINEAR_SWEEP: {
            const int tooth_w = 6;
            if (px >= fund_lo && px <= fund_hi && (px - fund_lo) % tooth_w <= 1) {
                int h = peak_pct - ((px - fund_lo) / tooth_w % 3) * 18;
                if (h < 20) h = 20;
                val = h + spectrum_jitter(6);
            } else if (px >= harm_mid - 1 && px <= harm_mid + 1) {
                val = peak_pct * 16 / 100 + spectrum_jitter(4);
            }
            break;
        }
        case PROTO_MODE_COMB_SPECTRUM: {
            int band_lo = fund_lo - w * 4 / 100, band_hi = fund_hi + w * 4 / 100;
            const int tooth_w = 4;
            if (px >= band_lo && px <= band_hi && (px - band_lo) % tooth_w <= 1) {
                int h = peak_pct - ((px - band_lo) / tooth_w % 4) * 14;
                if (h < 15) h = 15;
                val = h + spectrum_jitter(6);
            } else if (px >= harm_lo && px <= harm_hi) {
                val = peak_pct * 42 / 100 + spectrum_jitter(8);
            }
            break;
        }
        default: {
            int fund_mid = (fund_lo + fund_hi) / 2;
            if (px >= fund_mid - 1 && px <= fund_mid + 1) {
                val = peak_pct + spectrum_jitter(3);
            } else if (px >= harm_mid - 1 && px <= harm_mid + 1) {
                val = peak_pct * 20 / 100 + spectrum_jitter(4);
            }
            break;
        }
    }
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    return val;
}

static void draw_channel_spectrum(cairo_t *cr, int ax, int ay, int w, int h, const ChannelState *ch, const char *label,
                                  const char *caption) {
    int floor_y = ay + h - 2;
    set_rgb(cr, T.panel_border);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, ax, floor_y + 0.5);
    cairo_line_to(cr, ax + w, floor_y + 0.5);
    cairo_stroke(cr);
    if (label) text_in(cr, label, F_UI, ax, ay, w, 12, AL_LEFT, VA_TOP, ch->output_on ? T.text : T.muted);
    if (caption) text_in(cr, caption, F_UI, ax, ay, w, 14, AL_LEFT, VA_TOP, T.muted);
    if (!ch->output_on || !conn_is_connected(&g_conn) || w < 12 || h < 10) return;
    {
        int peak = spectrum_peak_pct(ch->level), n = w > 360 ? 360 : w, px;
        set_rgb(cr, ch_gauge_stop_color(ch->level));
        cairo_move_to(cr, ax, floor_y + 0.5);
        for (px = 0; px < n; px++) {
            int sample = px * w / n;
            int pct = spectrum_height_pct(ch->mode, sample, w, peak);
            cairo_line_to(cr, ax + sample + 0.5, floor_y - h * pct / 100 + 0.5);
        }
        cairo_line_to(cr, ax + w, floor_y + 0.5);
        cairo_stroke(cr);
    }
}

GdkRectangle spectrum_rect(void) {
    GdkRectangle r;
    r.x = 22;
    r.y = SIDEBAR_CONTENT_TOP + 34;
    r.width = L.sidebar_w + SIDEBAR_X - 34;
    r.height = L.log_y - 12 - (SIDEBAR_CONTENT_TOP + 34);
    return r;
}

static void draw_spectrum(cairo_t *cr) {
    GdkRectangle r = spectrum_rect();
    int gx = r.x, gy = r.y, gw = r.width, gh = r.height, i;
    set_rgb(cr, T.field);
    cairo_rectangle(cr, r.x, r.y, r.width, r.height);
    cairo_fill(cr);
    if (!g_spectrum_show_all) gh -= 14;
    set_rgb(cr, T.muted);
    cairo_set_line_width(cr, 1);
    for (i = 1; i < 4; i++) {
        cairo_move_to(cr, gx, gy + gh * i / 4 + 0.5);
        cairo_line_to(cr, gx + gw, gy + gh * i / 4 + 0.5);
        cairo_move_to(cr, gx + gw * i / 4 + 0.5, gy);
        cairo_line_to(cr, gx + gw * i / 4 + 0.5, gy + gh);
    }
    cairo_stroke(cr);
    if (g_spectrum_show_all) {
        for (i = 0; i < MAX_CHANNELS; i++) {
            int col = i % 4, row = i / 4;
            int cl = r.x + col * r.width / 4 + 3, cr_ = r.x + (col + 1) * r.width / 4 - 3;
            int ct = r.y + row * r.height / 4 + 2, cb = r.y + (row + 1) * r.height / 4 - 2;
            char label[4];
            g_snprintf(label, sizeof(label), "%d", i + 1);
            draw_channel_spectrum(cr, cl, ct, cr_ - cl, cb - ct, channels_get(i), label, NULL);
        }
    } else {
        const ChannelState *ch = channels_get(g_spectrum_unit);
        char caption[64], lo_s[16], hi_s[16];
        int band = ch->band;
        int freq = channel_band_freq_mhz(g_spectrum_unit, band);
        int half = channel_band_bandwidth_mhz(g_spectrum_unit, band) / 2;
        if (ch->band != BAND_FULL) {
            g_snprintf(caption, sizeof(caption), ch->output_on ? "%s - %s" : "%s - %s - STANDBY",
                       proto_mode_name(ch->mode), channel_band_long_name(g_spectrum_unit, ch->band));
        } else {
            g_snprintf(caption, sizeof(caption), ch->output_on ? "%s" : "%s - STANDBY", proto_mode_name(ch->mode));
        }
        draw_channel_spectrum(cr, gx, gy, gw, gh, ch, NULL, caption);
        g_snprintf(lo_s, sizeof(lo_s), "%d", freq - half);
        g_snprintf(hi_s, sizeof(hi_s), "%d", freq + half);
        text_in(cr, lo_s, F_UI, gx, gy + gh, 60, 14, AL_LEFT, VA_CENTER, T.muted);
        text_in(cr, hi_s, F_UI, gx + gw - 60, gy + gh, 60, 14, AL_RIGHT, VA_CENTER, T.muted);
    }
}

/* ------------------------------------------------------------ TX link */
static void draw_tx_link(cairo_t *cr, int x, int y, int w, int h) {
    int left = 8, right = w - 9, high_y = 22, low_y = h - 8, i, prev_x = 0, prev_y = 0;
    round_rect(cr, x, y, w, h, 10, &T.field, &T.panel_border, 1);
    text_in(cr, "TX LINK (GREEN: ACK | RED: ERR / -1)", F_SMALL, x + 8, y + 4, w - 16, 14, AL_LEFT, VA_TOP, T.muted);
    {
        static const double dash[] = {1, 2};
        cairo_set_dash(cr, dash, 2, 0);
        set_rgb(cr, T.panel_border);
        cairo_move_to(cr, x + left, y + low_y + 0.5);
        cairo_line_to(cr, x + right, y + low_y + 0.5);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
    }
    set_rgb(cr, T.muted);
    for (i = 0; i < g_tx_count; i++) {
        int slot = (g_tx_next - g_tx_count + i + TX_HISTORY_LEN) % TX_HISTORY_LEN;
        int px = right - (g_tx_count - 1 - i) * (right - left) / (TX_HISTORY_LEN - 1);
        int py = g_tx_history[slot].code >= 0 ? high_y : low_y;
        if (i > 0) {
            cairo_move_to(cr, x + prev_x + 0.5, y + prev_y + 0.5);
            cairo_line_to(cr, x + px + 0.5, y + prev_y + 0.5);
            cairo_line_to(cr, x + px + 0.5, y + py + 0.5);
        }
        prev_x = px;
        prev_y = py;
    }
    cairo_stroke(cr);
    for (i = 0; i < g_tx_count; i++) {
        int slot = (g_tx_next - g_tx_count + i + TX_HISTORY_LEN) % TX_HISTORY_LEN;
        int px = right - (g_tx_count - 1 - i) * (right - left) / (TX_HISTORY_LEN - 1);
        bool ok = g_tx_history[slot].code >= 0;
        cairo_arc(cr, x + px + 0.5, y + (ok ? high_y : low_y) + 0.5, 3.5, 0, 2 * M_PI);
        set_rgb(cr, ok ? T.connected : T.disconnected);
        cairo_fill(cr);
    }
}

/* -------------------------------------------------------- level gauge */
static void draw_gauge(cairo_t *cr, int idx, GdkRectangle r, bool enabled) {
    int w = r.width, h = r.height;
    int track_w = w / 4 < 6 ? 6 : w / 4;
    int cx = r.x + w / 2, tl = cx - track_w / 2, i;
    if (!enabled) {
        round_rect(cr, tl, r.y, track_w, h, track_w, &T.muted, &T.panel_border, 1);
        return;
    }
    cairo_save(cr);
    round_rect_path(cr, tl, r.y, track_w, h, track_w);
    cairo_clip(cr);
    for (i = 0; i < 3; i++) {
        int st = r.y + h * i / 3, sb = r.y + h * (i + 1) / 3;
        vgradient_rect(cr, tl, st, track_w, sb - st, ch_gauge_stop_color(3 - i), ch_gauge_stop_color(2 - i), true);
    }
    cairo_restore(cr);
    round_rect(cr, tl, r.y, track_w, h, track_w, NULL, &T.panel_border, 1);
    {
        int band = 3 - channels_get(idx)->level;
        double center_y = r.y + (2 * band + 1) * h / 8.0, hr = (track_w + 10) / 2.0;
        cairo_arc(cr, cx, center_y + 1, hr, 0, 2 * M_PI);
        set_rgb(cr, T.dot);
        cairo_fill(cr);
        cairo_arc(cr, cx, center_y, hr, 0, 2 * M_PI);
        set_rgb(cr, T.text);
        cairo_fill(cr);
    }
}

/* -------------------------------------------------------------- cards */
static void draw_card(cairo_t *cr, int idx) {
    const ChannelState *ch = channels_get(idx);
    GdkRectangle r;
    char hdr[16];
    Rgb status_c;
    int lv;
    static const char *const lbl[4] = {"High", "Mid", "Low", "Off"};
    draw_card_panel(cr, idx);
    r = card_child(idx, 8, 6, 14, 14);
    header_icon(cr, r.x, r.y, ICON_WAVE);
    r = card_child(idx, 26, 6, 58, 16);
    g_snprintf(hdr, sizeof(hdr), "Unit %d", idx + 1);
    text_in(cr, hdr, F_HEADER, r.x, r.y, 200, r.height, AL_LEFT, VA_TOP, T.header);
    r = card_child(idx, 88, 8, 110, 14);
    text_in(cr, g_ch_freq[idx], F_SMALL, r.x, r.y, r.width, r.height, AL_LEFT, VA_TOP, T.text);
    status_c = g_kill_switch_tripped[idx] ? T.disconnected : ch->busy ? T.accent : (ch->output_on ? T.connected : T.muted);
    r = card_child(idx, 8, 70, 130, 14);
    text_in(cr, g_ch_status[idx], F_UI, r.x, r.y, r.width, 16, AL_LEFT, VA_TOP, status_c);
    r = card_child(idx, 8, 86, 130, 12);
    text_in(cr, g_ch_uptime[idx], F_MONO, r.x, r.y, r.width, 14, AL_LEFT, VA_TOP, T.muted);
    for (lv = 0; lv < 4; lv++) {
        int level = 3 - lv;
        r = card_child(idx, 194, 24 + lv * 18, 44, 14);
        text_in(cr, lbl[lv], F_UI, r.x, r.y, r.width, 16, AL_LEFT, VA_TOP, ch->level == level ? T.header : T.muted);
    }
    draw_gauge(cr, idx, g_ctl[B_CH(idx, P_GAUGE)].r, g_ctl[B_CH(idx, P_GAUGE)].enabled);
}

/* ------------------------------------------------------------ buttons */
static void icon_circle(cairo_t *cr, double cx, double cy, bool filled) {
    cairo_arc(cr, cx, cy, 5, 0, 2 * M_PI);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 1);
    if (filled) cairo_fill(cr); else cairo_stroke(cr);
}

static void draw_button(cairo_t *cr, int id) {
    Ctl *c = &g_ctl[id];
    GdkRectangle r = c->r;
    bool disabled = !c->enabled;
    int rel = id - B_GLOBAL_COUNT, idx = rel >= 0 ? rel / P_COUNT : -1, part = rel >= 0 ? rel % P_COUNT : -1;
    Rgb fill = T.accent;
    double tl = r.x;

    if (part == P_SELECT) {
        bool sel = g_channel_selected[idx];
        set_rgb(cr, sel ? T.accent : T.panel);
        cairo_rectangle(cr, r.x, r.y, r.width, r.height);
        cairo_fill(cr);
        set_rgb(cr, T.header);
        cairo_set_line_width(cr, 1);
        cairo_rectangle(cr, r.x + 0.5, r.y + 0.5, r.width - 1, r.height - 1);
        cairo_stroke(cr);
        if (sel) {
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_set_line_width(cr, 2);
            cairo_move_to(cr, r.x + 3, r.y + 8);
            cairo_line_to(cr, r.x + 6, r.y + r.height - 4);
            cairo_line_to(cr, r.x + r.width - 3, r.y + 3);
            cairo_stroke(cr);
        }
        return;
    }
    if (id == B_THEME) {
        double icx = r.x + r.width / 2.0, icy = r.y + r.height / 2.0;
        set_rgb(cr, T.panel);
        cairo_rectangle(cr, r.x, r.y, r.width, r.height);
        cairo_fill(cr);
        if (!g_light_mode) { /* moon: a disc with a bite taken out */
            set_rgb(cr, T.header);
            cairo_arc(cr, icx + 20, icy - 20, 64, 0, 2 * M_PI);
            cairo_fill(cr);
            set_rgb(cr, T.panel);
            cairo_arc(cr, icx + 44, icy - 44, 82, 0, 2 * M_PI);
            cairo_fill(cr);
        } else {
            static const int rdx[8] = {0, 1, 1, 1, 0, -1, -1, -1}, rdy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
            int ri;
            set_rgb(cr, RGB8(255, 196, 0));
            cairo_arc(cr, icx, icy, 36, 0, 2 * M_PI);
            cairo_fill(cr);
            cairo_set_line_width(cr, 10);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            for (ri = 0; ri < 8; ri++) {
                cairo_move_to(cr, icx + rdx[ri] * 46, icy + rdy[ri] * 46);
                cairo_line_to(cr, icx + rdx[ri] * 66, icy + rdy[ri] * 66);
            }
            cairo_stroke(cr);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        }
        return;
    }
    if (part >= P_BAND_FL && part <= P_BAND_DL) {
        bool sel = channel_effective_band(idx) == (uint8_t)(part - P_BAND_FL);
        Rgb f = !sel ? T.panel : disabled ? T.muted : T.accent;
        round_rect(cr, r.x, r.y, r.width, r.height, BTN_CORNER_DIAMETER, &f, &T.panel_border, 1);
        text_in(cr, c->text, F_SMALL, r.x, r.y, r.width, r.height, AL_CENTER, VA_CENTER,
                sel ? RGB8(255, 255, 255) : T.muted);
        return;
    }
    if (part == P_ON || part == P_OFF) {
        const ChannelState *ch = channels_get(idx);
        bool active = part == P_ON ? ch->output_on : !ch->output_on;
        Rgb f = (!active || disabled) ? T.panel : (part == P_ON ? T.connected : T.muted);
        round_rect(cr, r.x, r.y, r.width, r.height, BTN_CORNER_DIAMETER, &f, &T.panel_border, 1);
        text_in(cr, c->text, F_UI, r.x, r.y, r.width, r.height, AL_CENTER, VA_CENTER,
                (active && !disabled) ? RGB8(255, 255, 255) : T.muted);
        return;
    }
    switch (id) {
        case B_CONNECT:
        case B_SENSOR_CONNECT: fill = strcmp(c->text, "Disconnect") == 0 ? T.disconnected : T.connected; break;
        case B_BULK_ON: fill = T.connected; break;
        case B_BULK_OFF: fill = T.disconnected; break;
        case B_BULK_HIGH: fill = T.disconnected; break;
        case B_BULK_MID: fill = COLOR_LEVEL_MEDIUM; break;
        case B_BULK_LOW: fill = T.connected; break;
        case B_BULK_LEVEL_OFF: fill = T.muted; break;
        case B_BULK_TOGGLE: fill = g_bulk_select_mode ? T.connected : T.accent; break;
        case B_CLOSE_ALL: fill = T.disconnected; break;
        case B_OPEN_ALL: fill = T.connected; break;
        case B_ICON: fill = COLOR_LEVEL_MEDIUM; break;
        case B_SOUND: fill = g_sound_enabled ? T.accent : T.muted; break;
        case B_RESET_DEFAULT: fill = COLOR_RESET_DEFAULT; break;
        default: break;
    }
    round_rect_path(cr, r.x, r.y, r.width, r.height, BTN_CORNER_DIAMETER);
    set_rgb(cr, disabled ? T.accent_dis : fill);
    cairo_fill(cr);
    if (!disabled && ((id == B_BULK_ON && g_bulk_last_power_action == BULK_POWER_ON) ||
                      (id == B_BULK_OFF && g_bulk_last_power_action == BULK_POWER_OFF))) {
        round_rect_path(cr, r.x + 1.5, r.y + 1.5, r.width - 3, r.height - 3, BTN_CORNER_DIAMETER);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
    }
    {
        double icx = r.x + 13, icy = r.y + r.height / 2.0;
        cairo_set_line_width(cr, 1);
        cairo_set_source_rgb(cr, 1, 1, 1);
        switch (id) {
            case B_CLOSE_ALL:
            case B_OPEN_ALL:
                icon_circle(cr, icx, icy, id == B_OPEN_ALL);
                tl += 22;
                break;
            case B_OPEN_LOG:
            case B_SAVE_REPORT:
                cairo_rectangle(cr, icx - 4.5, icy - 5.5, 9, 11);
                cairo_move_to(cr, icx - 3, icy - 1.5); cairo_line_to(cr, icx + 3, icy - 1.5);
                cairo_move_to(cr, icx - 3, icy + 2.5); cairo_line_to(cr, icx + 3, icy + 2.5);
                cairo_stroke(cr);
                tl += 22;
                break;
            case B_ICON:
                cairo_rectangle(cr, icx - 5.5, icy - 4.5, 11, 10);
                cairo_stroke(cr);
                cairo_arc(cr, icx - 1.5, icy - 1.5, 1.5, 0, 2 * M_PI);
                cairo_fill(cr);
                cairo_move_to(cr, icx - 5, icy + 4); cairo_line_to(cr, icx, icy - 1); cairo_line_to(cr, icx + 5, icy + 4);
                cairo_stroke(cr);
                tl += 22;
                break;
            case B_LOAD_CONFIG:
                cairo_move_to(cr, icx + 0.5, icy - 6); cairo_line_to(cr, icx + 0.5, icy + 2);
                cairo_move_to(cr, icx - 4, icy - 2); cairo_line_to(cr, icx, icy + 2); cairo_line_to(cr, icx + 4, icy - 2);
                cairo_move_to(cr, icx - 6, icy + 6.5); cairo_line_to(cr, icx + 6, icy + 6.5);
                cairo_stroke(cr);
                tl += 22;
                break;
            case B_SAVE_CONFIG:
                cairo_rectangle(cr, icx - 5.5, icy - 5.5, 11, 11);
                cairo_rectangle(cr, icx - 2.5, icy - 5.5, 5, 3);
                cairo_move_to(cr, icx - 4, icy + 1.5); cairo_line_to(cr, icx + 4, icy + 1.5);
                cairo_stroke(cr);
                tl += 22;
                break;
            case B_RESET_DEFAULT:
                cairo_set_source_rgb(cr, 0, 0, 0);
                cairo_arc(cr, icx, icy, 6, -M_PI / 2 + 0.3, 3 * M_PI / 2 - 0.05);
                cairo_stroke(cr);
                cairo_move_to(cr, icx - 3, icy - 9); cairo_line_to(cr, icx + 2, icy - 6); cairo_line_to(cr, icx - 2, icy - 3);
                cairo_stroke(cr);
                tl += 22;
                break;
            default:
                break;
        }
    }
    text_wrapped(cr, c->text, F_UI, tl, r.y, r.x + r.width - tl, r.height,
                 disabled ? T.muted : id == B_RESET_DEFAULT ? RGB8(0, 0, 0) : RGB8(255, 255, 255));
}

/* -------------------------------------------------- temperature blocks */
static void draw_avg_temp(cairo_t *cr, int x, int y, int w, int h) {
    float avg;
    set_rgb(cr, T.panel);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    if (sensor_average_temperature(&g_sensor, &avg)) {
        char text[16];
        int cap_w, cap_h, tier = temp_tier_for(avg);
        PangoLayout *pl;
        PangoRectangle ink, logical;
        g_snprintf(text, sizeof(text), "%d.%dC", (int)avg, abs((int)(avg * 10) % 10));
        pl = mk_layout_fit(cr, text, F_HUGE, w - 10);
        pango_layout_get_pixel_extents(pl, &ink, &logical);
        text_size(cr, "CRITICAL", F_HEADER, &cap_w, &cap_h);
        {
            /* "digits + gap + tier word" centred as one block, by the digits' ink */
            int block_h = ink.height + 10 + cap_h;
            int text_x = x + (w - logical.width) / 2;
            int ink_top = y + (h - block_h) / 2;
            gradient_layout(cr, pl, text_x, ink_top - ink.y, x, w);
            text_in(cr, TEMP_TIER_NAMES[tier], F_HEADER, text_x + 4, ink_top + ink.height + 10, w, cap_h, AL_LEFT,
                    VA_TOP, temp_tier_color(tier));
        }
        g_object_unref(pl);
    } else {
        int tw, th;
        text_size(cr, "--.-C", F_HEADER, &tw, &th);
        text_in(cr, "--.-C", F_HEADER, x, y + (h - th) / 2, w, th, AL_CENTER, VA_TOP, T.muted);
        text_in(cr, "NO DATA", F_HEADER, x, y + (h - th) / 2 + th + 6, w, th, AL_CENTER, VA_TOP, T.muted);
    }
}

static void draw_highest_temp(cairo_t *cr, int x, int y, int w, int h) {
    set_rgb(cr, T.panel);
    cairo_rectangle(cr, x, y, w, h);
    cairo_fill(cr);
    if (g_highest_temp_today_valid) {
        char text[32];
        int tw, th;
        PangoLayout *pl;
        g_snprintf(text, sizeof(text), "%d.%dC - BAY%d", (int)g_highest_temp_today_c,
                   abs((int)(g_highest_temp_today_c * 10) % 10), g_highest_temp_today_bay + 1);
        pl = mk_layout_fit(cr, text, F_BIG, w - 10);
        pango_layout_get_pixel_size(pl, &tw, &th);
        gradient_layout(cr, pl, x + (w - tw) / 2, y + (h - th) / 2, x, w);
        g_object_unref(pl);
    } else {
        text_in(cr, "No Data", F_HEADER, x, y, w, h, AL_CENTER, VA_CENTER, T.muted);
    }
}

/* ------------------------------------------------------------ the page */
static void draw_page_background(cairo_t *cr) {
    cairo_surface_t *tile = cairo_image_surface_create(CAIRO_FORMAT_RGB24, DOT_GRID_SPACING, DOT_GRID_SPACING);
    cairo_t *tc = cairo_create(tile);
    cairo_pattern_t *p;
    set_rgb(tc, T.page);
    cairo_paint(tc);
    set_rgb(tc, T.dot);
    cairo_rectangle(tc, DOT_GRID_SPACING / 2, DOT_GRID_SPACING / 2, DOT_GRID_SIZE, DOT_GRID_SIZE);
    cairo_fill(tc);
    cairo_destroy(tc);
    p = cairo_pattern_create_for_surface(tile);
    cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
    cairo_set_source(cr, p);
    cairo_paint(cr);
    cairo_pattern_destroy(p);
    cairo_surface_destroy(tile);
}

gboolean page_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    int i;
    (void)w;
    (void)data;
    fonts_init();
    draw_page_background(cr);

    /* header */
    if (visible_area(cr, 0, 0, L.w, HEADER_H + 10)) {
        draw_header_panel(cr);
        header_icon(cr, 36 + CONN_X_SHIFT, 14, ICON_PLUG);
        header_text(cr, "Connection & Settings", 54 + CONN_X_SHIFT, 14);
        muted_text(cr, "Port:", 63 + CONN_X_SHIFT, 36);
        text_in(cr, g_conn_status, F_UI, 201 + CONN_X_SHIFT, 36, 100, 16, AL_LEFT, VA_TOP,
                conn_is_connected(&g_conn) ? T.connected : T.disconnected);
        muted_text(cr, "Baud:", 113 + CONN_X_SHIFT, 91);
        muted_text(cr, "Data Bits:", 57 + CONN_X_SHIFT, 120);
        muted_text(cr, "Parity:", 182 + CONN_X_SHIFT, 120);
        header_icon(cr, 1033 + AMBIENT_X_SHIFT, 14, ICON_WAVE);
        header_text(cr, "Ambient Temperature", 1051 + AMBIENT_X_SHIFT, 14);
        muted_text(cr, "Port:", 1025 + AMBIENT_X_SHIFT, 36);
        {
            float avg;
            bool has_avg = sensor_average_temperature(&g_sensor, &avg);
            Rgb c = !sensor_is_connected(&g_sensor) ? T.disconnected : has_avg ? T.connected : T.accent;
            text_in(cr, g_sensor_status, F_UI, 1025 + AMBIENT_X_SHIFT, 82, 130, 16, AL_LEFT, VA_TOP, c);
        }
        header_icon(cr, 470 + BULK_X_SHIFT, 24, ICON_LIST);
        header_text(cr, "Bulk Actions", 488 + BULK_X_SHIFT, 24);
        {
            int n = 0;
            char sel[24];
            bool busy = false;
            for (i = 0; i < MAX_CHANNELS; i++) {
                if (g_channel_selected[i]) {
                    n++;
                    busy = busy || channels_get(i)->busy;
                }
            }
            if (busy) g_strlcpy(sel, "Sending...", sizeof(sel)); else g_snprintf(sel, sizeof(sel), "%d selected", n);
            muted_text(cr, sel, 648 + BULK_X_SHIFT, 26);
        }
        draw_heatmap(cr);
    }

    /* sidebar */
    draw_panel(cr, SIDEBAR_X, SIDEBAR_CONTENT_TOP, L.sidebar_w, L.log_y + LOG_PANEL_H - SIDEBAR_CONTENT_TOP);
    header_icon(cr, 22, SIDEBAR_CONTENT_TOP + 10, ICON_WAVE);
    header_text(cr, "Spectrum", 40, SIDEBAR_CONTENT_TOP + 10);
    draw_spectrum(cr);
    header_icon(cr, 22, L.log_y + 10, ICON_LIST);
    header_text(cr, "Activity Log", 40, L.log_y + 10);
    draw_tx_link(cr, 22, L.log_y + 34, L.sidebar_w + SIDEBAR_X - 34, 44);

    /* cards */
    for (i = 0; i < MAX_CHANNELS; i++) {
        if (visible_area(cr, card_x(i), card_y(i), L.card_w, L.card_h)) draw_card(cr, i);
    }

    /* summary */
    if (visible_area(cr, L.grid_left, L.summary_y, L.summary_w, L.summary_h)) {
        draw_panel(cr, L.grid_left, L.summary_y, L.summary_w, L.summary_h);
        header_icon(cr, L.grid_left + 12, L.summary_y + 10, ICON_WAVE);
        header_text(cr, "Summary", L.grid_left + 30, L.summary_y + 10);
        text_in(cr, "Commands", F_HEADER, L.grid_left + 12, L.summary_y + SUMMARY_CONTENT_Y, COMMANDS_COL_W, 16, AL_CENTER,
                VA_TOP, T.header);
        text_in(cr, "AVG TEMP", F_HEADER, L.avg_x, L.summary_y + SUMMARY_CONTENT_Y, AVG_TEMP_BLOCK_W, 16, AL_CENTER, VA_TOP,
                T.header);
        text_in(cr, "Highest Temp Today", F_HEADER, L.highest_x, L.summary_y + SUMMARY_CONTENT_Y, L.highest_w, 16,
                AL_CENTER, VA_TOP, T.header);
        text_in(cr, "Mode", F_HEADER, L.mode_x, L.summary_y + SUMMARY_CONTENT_Y, MODE_ICON_SIZE, 16, AL_CENTER, VA_TOP,
                T.header);
        draw_avg_temp(cr, L.avg_x, L.summary_y + SUMMARY_CONTENT_BLOCK_Y, AVG_TEMP_BLOCK_W, MODE_ICON_SIZE);
        draw_highest_temp(cr, L.highest_x, L.summary_y + SUMMARY_CONTENT_BLOCK_Y, L.highest_w, MODE_ICON_SIZE);
    }

    /* every button, last, on top */
    for (i = 0; i < B_TOTAL; i++) {
        int part = i >= B_GLOBAL_COUNT ? (i - B_GLOBAL_COUNT) % P_COUNT : -1;
        if (!g_ctl[i].exists || !g_ctl[i].visible || part == P_GAUGE || part == P_STATUS) continue;
        if (visible_area(cr, g_ctl[i].r.x, g_ctl[i].r.y, g_ctl[i].r.width, g_ctl[i].r.height)) {
            cairo_save(cr);
            cairo_rectangle(cr, g_ctl[i].r.x, g_ctl[i].r.y, g_ctl[i].r.width, g_ctl[i].r.height);
            cairo_clip(cr);
            draw_button(cr, i);
            cairo_restore(cr);
        }
    }
    return FALSE; /* let GTK draw the real widgets (lists, log) on top */
}
