#include "app.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ACCENT 0xff7fc8ffu
#define WHITE 0xffffffffu
#define TEXT_COLOR 0xffe9e9eeu
#define MUTED_COLOR 0x99a0a0a8u

static const uint32_t PALETTE[NS_PALETTE_COUNT] = {
    0xffff5f5fu,
    0xffffb454u,
    0xffffd75fu,
    0xff5fd68au,
    0xff5fb8ffu,
    0xffffffffu,
};

uint32_t palette_color(int index) {
    if (index < 0)
        index = 0;
    return PALETTE[index % NS_PALETTE_COUNT];
}

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void set_argb(cairo_t *cr, uint32_t color, double alpha) {
    double a = ((color >> 24) & 0xff) / 255.0 * alpha;
    cairo_set_source_rgba(cr, ((color >> 16) & 0xff) / 255.0,
                         ((color >> 8) & 0xff) / 255.0,
                         (color & 0xff) / 255.0, a);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
                         double radius) {
    double r = fmin(radius, fmin(w, h) / 2.0);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
    cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
    cairo_close_path(cr);
}

static void set_font(cairo_t *cr, double size, bool bold) {
    cairo_select_font_face(cr, "Cantarell", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
}

static void text_center(cairo_t *cr, double cx, double cy, const char *text) {
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    cairo_move_to(cr, cx - ext.width / 2 - ext.x_bearing,
                  cy - ext.y_bearing - ext.height / 2);
    cairo_show_text(cr, text);
}

static RectD pill_at(cairo_t *cr, double x, double y, const char *text,
                     double pad_x, double pad_y, uint32_t bg, uint32_t border,
                     uint32_t fg, double font_size, bool bold) {
    set_font(cr, font_size, bold);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);
    RectD r = {x, y, ext.width + pad_x * 2, ext.height + pad_y * 2};
    rounded_rect(cr, r.x, r.y, r.w, r.h, r.h / 2);
    set_argb(cr, bg, 1);
    cairo_fill_preserve(cr);
    if ((border >> 24) != 0) {
        set_argb(cr, border, 1);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    } else {
        cairo_new_path(cr);
    }
    set_argb(cr, fg, 1);
    text_center(cr, r.x + r.w / 2, r.y + r.h / 2, text);
    return r;
}

const char *tool_name(Tool t) {
    switch (t) {
    case TOOL_SELECT: return "Move";
    case TOOL_RECT: return "Rectangle";
    case TOOL_LINE: return "Line";
    case TOOL_ARROW: return "Arrow";
    case TOOL_TEXT: return "Text";
    case TOOL_RECT_FILL: return "Filled rectangle";
    case TOOL_HIGHLIGHT: return "Highlighter";
    case TOOL_BLUR: return "Blur / redact";
    default: return "";
    }
}

/* ------------------------------------------------------------------ */
/* Iconos                                                              */
/* ------------------------------------------------------------------ */

static void arrow_head(cairo_t *cr, double x, double y, double dx, double dy,
                       double size) {
    double len = hypot(dx, dy);
    if (len < 0.001)
        return;
    dx /= len;
    dy /= len;
    double px = -dy, py = dx;
    cairo_move_to(cr, x, y);
    cairo_line_to(cr, x - dx * size + px * size * 0.55,
                  y - dy * size + py * size * 0.55);
    cairo_line_to(cr, x - dx * size - px * size * 0.55,
                  y - dy * size - py * size * 0.55);
    cairo_close_path(cr);
    cairo_fill(cr);
}

static void draw_tool_icon(cairo_t *cr, Tool tool, double cx, double cy,
                           double size, uint32_t color) {
    double h = size / 2;
    set_argb(cr, color, 1);
    cairo_set_line_width(cr, 1.8);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    switch (tool) {
    case TOOL_SELECT: {
        double dash[] = {2.6, 2.4};
        cairo_set_dash(cr, dash, 2, 0);
        cairo_rectangle(cr, cx - h + 1, cy - h + 1, size - 2, size - 2);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
        break;
    }
    case TOOL_RECT:
        cairo_rectangle(cr, cx - h + 1, cy - h + 1, size - 2, size - 2);
        cairo_stroke(cr);
        break;
    case TOOL_LINE:
        cairo_move_to(cr, cx - h, cy + h);
        cairo_line_to(cr, cx + h, cy - h);
        cairo_stroke(cr);
        break;
    case TOOL_ARROW:
        cairo_move_to(cr, cx - h, cy + h);
        cairo_line_to(cr, cx + h - 2, cy - h + 2);
        cairo_stroke(cr);
        arrow_head(cr, cx + h - 1, cy - h + 1, 1, -1, 5.5);
        break;
    case TOOL_TEXT:
        cairo_move_to(cr, cx - h + 1, cy - h + 2);
        cairo_line_to(cr, cx + h - 1, cy - h + 2);
        cairo_move_to(cr, cx, cy - h + 2);
        cairo_line_to(cr, cx, cy + h - 1);
        cairo_stroke(cr);
        break;
    case TOOL_RECT_FILL:
        cairo_rectangle(cr, cx - h + 1, cy - h + 1, size - 2, size - 2);
        cairo_fill(cr);
        break;
    case TOOL_HIGHLIGHT: {
        const double s = size / 24.0; /* diseño en una rejilla de 24×24 */
        cairo_save(cr);
        cairo_translate(cr, cx - 12 * s, cy - 12 * s);
        cairo_scale(cr, s, s);

        /* Trazo resaltado bajo el rotulador */
        cairo_set_line_width(cr, 4.2);
        cairo_move_to(cr, 3.5, 19.5);
        cairo_line_to(cr, 20.5, 19.5);
        cairo_stroke(cr);

        /* Rotulador en diagonal con la punta hacia el trazo */
        cairo_translate(cr, 12, 12);
        cairo_rotate(cr, M_PI / 4);
        cairo_set_line_width(cr, 2.6);
        rounded_rect(cr, -3.2, -9, 6.4, 11, 1.6);
        cairo_stroke(cr);
        /* Punta */
        cairo_move_to(cr, -2.6, 2);
        cairo_line_to(cr, 0, 6.5);
        cairo_line_to(cr, 2.6, 2);
        cairo_close_path(cr);
        cairo_fill(cr);

        cairo_restore(cr);
        break;
    }
    case TOOL_BLUR: {
        const double s = size / 24.0; /* diseño en una rejilla de 24×24 */
        cairo_save(cr);
        cairo_translate(cr, cx - 12 * s, cy - 12 * s);
        cairo_scale(cr, s, s);

        /* Mosaico de píxeles que se difumina hacia los bordes */
        const double cell = 4.2;
        for (int gy = -2; gy <= 2; gy++)
            for (int gx = -2; gx <= 2; gx++) {
                double d = sqrt((double)(gx * gx + gy * gy));
                if (d > 2.5)
                    continue;
                double a = d < 1.2 ? 1.0 : (d < 2.0 ? 0.62 : 0.32);
                set_argb(cr, color, a);
                cairo_rectangle(cr, 12 + gx * cell - cell / 2 + 0.4,
                                12 + gy * cell - cell / 2 + 0.4,
                                cell - 0.8, cell - 0.8);
                cairo_fill(cr);
            }

        cairo_restore(cr);
        break;
    }
    default:
        break;
    }
}

static void draw_undo_icon(cairo_t *cr, double cx, double cy, bool redo,
                           uint32_t color) {
    const double s = 0.70; /* diseño en una rejilla de 24×24 */
    cairo_save(cr);
    cairo_translate(cr, cx - 12 * s, cy - 12 * s);
    cairo_scale(cr, s, s);
    if (redo) {
        cairo_translate(cr, 24, 0);
        cairo_scale(cr, -1, 1);
    }
    set_argb(cr, color, 1);
    cairo_set_line_width(cr, 2.1);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    /* Punta de la flecha: 9,4 → 4,9 → 9,14 */
    cairo_move_to(cr, 9, 4);
    cairo_line_to(cr, 4, 9);
    cairo_line_to(cr, 9, 14);
    cairo_stroke(cr);

    /* Gancho: tramo recto, curva de 180° y salida inferior */
    cairo_move_to(cr, 4, 9);
    cairo_line_to(cr, 14.5, 9);
    cairo_arc(cr, 14.5, 14.5, 5.5, -M_PI / 2, M_PI / 2);
    cairo_line_to(cr, 11, 20);
    cairo_stroke(cr);
    cairo_restore(cr);
}

static void draw_copy_icon(cairo_t *cr, double cx, double cy, uint32_t color) {
    set_argb(cr, color, 1);
    cairo_set_line_width(cr, 1.6);
    rounded_rect(cr, cx - 7.5, cy - 7.5, 10, 10, 2.2);
    cairo_stroke(cr);
    rounded_rect(cr, cx - 2.5, cy - 2.5, 10, 10, 2.2);
    set_argb(cr, 0xff141416u, 1);
    cairo_fill_preserve(cr);
    set_argb(cr, color, 1);
    cairo_stroke(cr);
}

static void draw_save_icon(cairo_t *cr, double cx, double cy, uint32_t color) {
    set_argb(cr, color, 1);
    cairo_set_line_width(cr, 1.8);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, cx, cy - 8);
    cairo_line_to(cr, cx, cy + 2.5);
    cairo_stroke(cr);
    arrow_head(cr, cx, cy + 5.0, 0, 1, 6.0);
    cairo_move_to(cr, cx - 7.5, cy + 5.0);
    cairo_line_to(cr, cx - 7.5, cy + 8.0);
    cairo_line_to(cr, cx + 7.5, cy + 8.0);
    cairo_line_to(cr, cx + 7.5, cy + 5.0);
    cairo_stroke(cr);
}

/* ------------------------------------------------------------------ */
/* Barra de herramientas                                               */
/* ------------------------------------------------------------------ */

typedef enum {
    TBI_TOOL,
    TBI_COLOR,
    TBI_UNDO,
    TBI_REDO,
    TBI_COPY,
    TBI_SAVE,
    TBI_SEPARATOR
} TbKind;

typedef struct {
    TbKind kind;
    RectD rect;
    Tool tool;
    int color;
    bool enabled;
    bool active;
} TbItem;

typedef struct {
    TbItem items[32];
    int count;
    RectD bar;
} TbLayout;

static void tb_add(TbLayout *l, TbKind kind, double x, double w, double h) {
    TbItem *it = &l->items[l->count++];
    memset(it, 0, sizeof *it);
    it->kind = kind;
    it->rect = (RectD){x, 0, w, h};
    it->enabled = true;
}

static TbLayout toolbar_layout(const App *app) {
    TbLayout l;
    memset(&l, 0, sizeof l);
    const double h = 46, gap = 6, btn = 34, sw = 22, pad = 9, sep = 1;
    double x = pad;

    for (int t = TOOL_SELECT + 1; t < TOOL_COUNT; t++) {
        tb_add(&l, TBI_TOOL, x, btn, h);
        l.items[l.count - 1].tool = (Tool)t;
        l.items[l.count - 1].active = app->tool == (Tool)t;
        x += btn + gap;
    }

    tb_add(&l, TBI_SEPARATOR, x, sep, h - 18);
    x += sep + gap * 2;

    for (int i = 0; i < NS_PALETTE_COUNT; i++) {
        tb_add(&l, TBI_COLOR, x, sw, h);
        l.items[l.count - 1].color = i;
        l.items[l.count - 1].active = app->color_index == i;
        x += sw + gap;
    }

    tb_add(&l, TBI_SEPARATOR, x, sep, h - 18);
    x += sep + gap * 2;

    tb_add(&l, TBI_UNDO, x, btn, h);
    l.items[l.count - 1].enabled = app->shapes.undo_count > 0;
    x += btn + gap;

    tb_add(&l, TBI_REDO, x, btn, h);
    l.items[l.count - 1].enabled = app->shapes.redo_count > 0;
    x += btn + gap;

    tb_add(&l, TBI_SEPARATOR, x, sep, h - 18);
    x += sep + gap * 2;

    tb_add(&l, TBI_COPY, x, btn, h);
    x += btn + gap;
    tb_add(&l, TBI_SAVE, x, btn, h);
    x += btn;

    double width = x + pad;
    double left = floor((app->overlay.width - width) / 2.0);
    if (left < 8)
        left = 8;
    double top = 13;
    l.bar = (RectD){left, top, width, h};
    for (int i = 0; i < l.count; i++) {
        l.items[i].rect.x += left;
        l.items[i].rect.y = top;
        l.items[i].rect.h = h;
    }
    return l;
}

int toolbar_hit(App *app, double x, double y) {
    if (!app->overlay.configured)
        return -1;
    TbLayout l = toolbar_layout(app);
    for (int i = 0; i < l.count; i++) {
        if (l.items[i].kind == TBI_SEPARATOR)
            continue;
        RectD r = l.items[i].rect;
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h)
            return i;
    }
    return -1;
}

bool toolbar_click(App *app, double x, double y) {
    int index = toolbar_hit(app, x, y);
    if (index < 0)
        return false;
    TbLayout l = toolbar_layout(app);
    TbItem *it = &l.items[index];
    switch (it->kind) {
    case TBI_TOOL:
        /* Pulsar la herramienta activa la deselecciona y vuelve al estado
         * por defecto: mover/redimensionar el área de captura. */
        app->tool = app->tool == it->tool ? TOOL_SELECT : it->tool;
        app->drawing_shape = false;
        app->drag = DRAG_NONE;
        break;
    case TBI_COLOR:
        app->color_index = it->color;
        break;
    case TBI_UNDO:
        shapes_undo(&app->shapes);
        break;
    case TBI_REDO:
        shapes_redo(&app->shapes);
        break;
    case TBI_COPY:
        finish_with_export(app, true);
        return true;
    case TBI_SAVE:
        finish_with_export(app, false);
        return true;
    default:
        break;
    }
    request_redraw(app);
    update_cursor(app);
    return true;
}

/* Región que ocupa la barra (con margen): la usa el daño parcial cuando
 * solo cambia el hover o el estado de un botón. */
RectD toolbar_bounds(App *app) {
    if (!app->overlay.configured)
        return (RectD){0, 0, 0, 0};
    TbLayout l = toolbar_layout(app);
    return (RectD){l.bar.x - 6, l.bar.y - 6, l.bar.w + 12, l.bar.h + 12};
}

static void draw_toolbar(App *app, cairo_t *cr) {
    TbLayout l = toolbar_layout(app);
    rounded_rect(cr, l.bar.x, l.bar.y, l.bar.w, l.bar.h, 13);
    cairo_set_source_rgba(cr, 0.055, 0.055, 0.065, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.13);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    for (int i = 0; i < l.count; i++) {
        TbItem *it = &l.items[i];
        RectD r = it->rect;
        bool hover = app->hover_item == i;

        if (it->kind == TBI_SEPARATOR) {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.13);
            cairo_set_line_width(cr, 1);
            cairo_move_to(cr, r.x + 0.5, r.y + 14);
            cairo_line_to(cr, r.x + 0.5, r.y + r.h - 14);
            cairo_stroke(cr);
            continue;
        }

        if (it->kind == TBI_COLOR) {
            double cx = r.x + r.w / 2, cy = r.y + r.h / 2;
            if (hover) {
                cairo_arc(cr, cx, cy, 13, 0, 2 * M_PI);
                cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
                cairo_fill(cr);
            }
            cairo_arc(cr, cx, cy, 9, 0, 2 * M_PI);
            set_argb(cr, PALETTE[it->color], 1);
            cairo_fill(cr);
            cairo_arc(cr, cx, cy, 10.5, 0, 2 * M_PI);
            if (it->active)
                set_argb(cr, ACCENT, 1);
            else
                cairo_set_source_rgba(cr, 1, 1, 1, 0.28);
            cairo_set_line_width(cr, it->active ? 2.0 : 1.0);
            cairo_stroke(cr);
            continue;
        }

        if (it->active) {
            rounded_rect(cr, r.x + 3, r.y + 6, r.w - 6, r.h - 12, 8);
            set_argb(cr, ACCENT, 1);
            cairo_fill(cr);
        } else if (hover) {
            rounded_rect(cr, r.x + 3, r.y + 6, r.w - 6, r.h - 12, 8);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
            cairo_fill(cr);
        }

        uint32_t fg = it->active ? 0xff0c0c0eu : (it->enabled ? TEXT_COLOR : 0x55606068u);
        double cx = r.x + r.w / 2, cy = r.y + r.h / 2;
        switch (it->kind) {
        case TBI_TOOL:
            draw_tool_icon(cr, it->tool, cx, cy, 16, fg);
            break;
        case TBI_UNDO:
            draw_undo_icon(cr, cx, cy, false, fg);
            break;
        case TBI_REDO:
            draw_undo_icon(cr, cx, cy, true, fg);
            break;
        case TBI_COPY:
            draw_copy_icon(cr, cx, cy, fg);
            break;
        case TBI_SAVE:
            draw_save_icon(cr, cx, cy, fg);
            break;
        default:
            break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Escena                                                              */
/* ------------------------------------------------------------------ */

static void draw_shot_fill(App *app, cairo_t *cr) {
    Overlay *o = &app->overlay;
    if (!o->shot || o->shot_width <= 0 || o->shot_height <= 0)
        return;
    double sx = (double)o->width / o->shot_width;
    double sy = (double)o->height / o->shot_height;
    cairo_save(cr);
    cairo_scale(cr, sx, sy);
    cairo_set_source_surface(cr, o->shot, 0, 0);
    /* Con escala neta 1:1 no hay nada que interpolar. */
    double net = o->buffer_scale * sx;
    cairo_pattern_set_filter(cairo_get_source(cr),
                             fabs(net - 1.0) < 0.01 ? CAIRO_FILTER_NEAREST
                                                   : CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}

static bool selection_valid(const App *app) {
    return app->has_selection && app->selection.w >= 1 && app->selection.h >= 1;
}

static const int HANDLE_POS[8][2] = {
    {0, 0}, {1, 0}, {2, 0}, {2, 1}, {2, 2}, {1, 2}, {0, 2}, {0, 1},
};

static void handle_center(const RectD *r, int index, double *x, double *y) {
    *x = r->x + r->w * HANDLE_POS[index][0] / 2.0;
    *y = r->y + r->h * HANDLE_POS[index][1] / 2.0;
}

/* Geometría de la píldora con el tamaño de la selección. Se comparte entre
 * el dibujo y el cálculo de la región dañada: la píldora se ancla al borde de
 * la pantalla y puede quedar fuera del rectángulo de la selección. */
static RectD pill_rect_for(App *app, RectD s, char *label, size_t label_size) {
    snprintf(label, label_size, "%d × %d px", (int)llround(s.w),
             (int)llround(s.h));
    cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_A1, 1, 1);
    cairo_t *cr = cairo_create(tmp);
    set_font(cr, 12, true);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, label, &ext);
    cairo_destroy(cr);
    cairo_surface_destroy(tmp);
    double pill_w = ext.width + 20;
    double pill_h = ext.height + 12;
    double lx = clampd(s.x, 8, app->overlay.width - pill_w - 8);
    double ly = s.y > pill_h + 14 ? s.y - pill_h - 8 : s.y + 8;
    return (RectD){lx, ly, pill_w, pill_h};
}

RectD selection_pill_bounds(App *app, RectD selection) {
    char label[64];
    return pill_rect_for(app, selection, label, sizeof label);
}

static void draw_selection_chrome(App *app, cairo_t *cr) {
    RectD s = app->selection;
    cairo_set_line_width(cr, 3.0);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_rectangle(cr, s.x, s.y, s.w, s.h);
    cairo_stroke(cr);

    set_argb(cr, ACCENT, 1);
    cairo_set_line_width(cr, 1.5);
    cairo_rectangle(cr, s.x + 0.75, s.y + 0.75, s.w - 1.5, s.h - 1.5);
    cairo_stroke(cr);

    if (app->tool == TOOL_SELECT) {
        for (int i = 0; i < 8; i++) {
            double x, y;
            handle_center(&s, i, &x, &y);
            rounded_rect(cr, x - 3.5, y - 3.5, 7, 7, 1.5);
            set_argb(cr, WHITE, 1);
            cairo_fill_preserve(cr);
            set_argb(cr, ACCENT, 1);
            cairo_set_line_width(cr, 1.2);
            cairo_stroke(cr);
        }
    }

    char label[64];
    RectD pill = pill_rect_for(app, s, label, sizeof label);
    pill_at(cr, pill.x, pill.y, label, 10, 6, 0xe6101012u, ACCENT, WHITE, 12, true);
}

static void draw_hints(App *app, cairo_t *cr) {
    const char *hint;
    if (app->editing_text)
        hint = "Type the text  ·  Enter confirm  ·  Esc cancel  ·  Backspace delete  ·  [ ] size";
    else if (!app->has_selection)
        hint = "Drag to select an area  ·  1-8 tool  ·  C color  ·  ? help  ·  Esc exit";
    else if (app->tool == TOOL_SELECT)
        hint = "Move the area from inside  ·  edges/corners to resize  ·  Enter save  ·  Ctrl+C copy";
    else if (app->tool == TOOL_TEXT)
        hint = "Click inside the area to type  ·  C color  ·  [ ] size  ·  Enter save";
    else if (app->tool == TOOL_BLUR)
        hint = "Drag over what you want to hide  ·  Ctrl+Z undo  ·  Enter save";
    else if (app->tool == TOOL_HIGHLIGHT)
        hint = "Drag to highlight  ·  C color  ·  Ctrl+Z undo  ·  Enter save";
    else
        hint = "Draw inside the area  ·  C changes color  ·  [ ] width  ·  Ctrl+Z undo  ·  Enter save";
    set_font(cr, 11.5, false);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, hint, &ext);
    double w = ext.width + 28, h = ext.height + 14;
    double x = (app->overlay.width - w) / 2;
    double y = app->overlay.height - h - 16;
    if (x < 8)
        x = 8;
    pill_at(cr, x, y, hint, 14, 7, 0xb0000000u, 0, 0xddffffffu, 11.5, false);
}

static void draw_text_editor(App *app, cairo_t *cr) {
    RectD s = app->selection;
    double x = s.x + app->text_x;
    double y = s.y + app->text_y;
    set_font(cr, app->font_size, false);
    cairo_font_extents_t fe;
    cairo_font_extents(cr, &fe);
    cairo_text_extents_t te;
    cairo_text_extents(cr, app->text_buffer, &te);
    double advance = app->text_len ? te.x_advance : 0;

    double box_w = fmax(advance, 70) + 12;
    rounded_rect(cr, x - 5, y - fe.ascent - 5, box_w,
                 fe.ascent + fe.descent + 10, 4);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.48);
    cairo_fill(cr);

    uint32_t color = palette_color(app->color_index);
    if (app->text_len == 0) {
        cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
        cairo_move_to(cr, x, y);
        cairo_show_text(cr, "Type…");
    } else {
        cairo_move_to(cr, x + 1, y + 1);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.65);
        cairo_show_text(cr, app->text_buffer);
        cairo_move_to(cr, x, y);
        set_argb(cr, color, 1);
        cairo_show_text(cr, app->text_buffer);
    }

    set_argb(cr, color, 1);
    cairo_set_line_width(cr, 1.6);
    cairo_move_to(cr, x + advance + 1, y - fe.ascent);
    cairo_line_to(cr, x + advance + 1, y + fe.descent);
    cairo_stroke(cr);
}

/* ------------------------------------------------------------------ */
/* Ayuda de atajos                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
    int col;
    const char *section; /* solo en la primera entrada de cada sección */
    const char *key;
    const char *desc;
} HelpEntry;

static const HelpEntry HELP_ENTRIES[] = {
    {0, "Tools", "1 / V", "Move / select area"},
    {0, NULL, "2 / R", "Rectangle"},
    {0, NULL, "3 / L", "Line"},
    {0, NULL, "4 / A", "Arrow"},
    {0, NULL, "5 / T", "Text"},
    {0, NULL, "6 / F", "Filled rectangle"},
    {0, NULL, "7 / H", "Highlighter"},
    {0, NULL, "8 / B", "Blur / redact"},
    {0, NULL, "Tab / Shift+Tab", "Switch tool"},

    {0, "Selection", "Drag", "Create area"},
    {0, NULL, "Drag inside", "Move area"},
    {0, NULL, "Edges / corners", "Resize area"},
    {0, NULL, "Arrows / Shift+Arrows", "Move 1 px / 10 px"},
    {0, NULL, "Ctrl+A", "Select whole screen"},

    {1, "Annotations", "C / Shift+C", "Next / previous color"},
    {1, NULL, "Wheel / [ ]", "Width or text size"},
    {1, NULL, "Ctrl+Z", "Undo"},
    {1, NULL, "Ctrl+Shift+Z / Ctrl+Y", "Redo"},
    {1, NULL, "Backspace / Delete / E", "Delete last annotation"},

    {1, "Actions", "Enter / Ctrl+C", "Save and copy"},
    {1, NULL, "Ctrl+S", "Save without copying"},
    {1, NULL, "Esc / Right click", "Cancel or exit"},
    {1, NULL, "? / F1", "Show or hide this help"},

    {1, "Text", "Enter", "Confirm text"},
    {1, NULL, "Esc", "Cancel text"},
    {1, NULL, "Backspace", "Delete last character"},
    {1, NULL, "[ ]", "Font size"},
};

#define HELP_ROW_H 21.0
#define HELP_SECTION_H 28.0
#define HELP_KEY_W 158.0

static double help_column_height(int col) {
    double h = 0;
    for (size_t i = 0; i < sizeof HELP_ENTRIES / sizeof HELP_ENTRIES[0]; i++) {
        if (HELP_ENTRIES[i].col != col)
            continue;
        if (HELP_ENTRIES[i].section)
            h += HELP_SECTION_H;
        h += HELP_ROW_H;
    }
    return h;
}

static void help_column(cairo_t *cr, int col, double x, double y) {
    double yy = y;
    for (size_t i = 0; i < sizeof HELP_ENTRIES / sizeof HELP_ENTRIES[0]; i++) {
        const HelpEntry *e = &HELP_ENTRIES[i];
        if (e->col != col)
            continue;
        if (e->section) {
            set_font(cr, 10.5, true);
            set_argb(cr, MUTED_COLOR, 1);
            cairo_move_to(cr, x, yy + 12);
            cairo_show_text(cr, e->section);
            yy += HELP_SECTION_H;
        }
        cairo_text_extents_t ext;
        set_font(cr, 12, true);
        cairo_text_extents(cr, e->key, &ext);
        set_argb(cr, ACCENT, 1);
        cairo_move_to(cr, x + HELP_KEY_W - ext.width - ext.x_bearing, yy + 13);
        cairo_show_text(cr, e->key);

        set_font(cr, 12, false);
        set_argb(cr, TEXT_COLOR, 1);
        cairo_move_to(cr, x + HELP_KEY_W + 12, yy + 13);
        cairo_show_text(cr, e->desc);
        yy += HELP_ROW_H;
    }
}

static void draw_help(App *app, cairo_t *cr) {
    double w = app->overlay.width, h = app->overlay.height;
    cairo_set_source_rgba(cr, 0, 0, 0, 0.66);
    cairo_paint(cr);

    const double pad = 24, gap = 36, title_h = 42;
    double panel_w = fmin(720, w - 32);
    double col_w = (panel_w - pad * 2 - gap) / 2;
    double content_h = fmax(help_column_height(0), help_column_height(1));
    double panel_h = title_h + content_h + pad * 2;
    if (panel_h > h - 24)
        panel_h = h - 24;
    double px = (w - panel_w) / 2, py = (h - panel_h) / 2;

    rounded_rect(cr, px, py, panel_w, panel_h, 16);
    cairo_set_source_rgba(cr, 0.055, 0.055, 0.065, 0.97);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    set_font(cr, 16, true);
    set_argb(cr, TEXT_COLOR, 1);
    cairo_move_to(cr, px + pad, py + pad + 14);
    cairo_show_text(cr, "Keyboard shortcuts");

    const char *close = "? or Esc to close";
    cairo_text_extents_t ce;
    set_font(cr, 11, false);
    cairo_text_extents(cr, close, &ce);
    set_argb(cr, MUTED_COLOR, 1);
    cairo_move_to(cr, px + panel_w - pad - ce.width - ce.x_bearing,
                  py + pad + 13);
    cairo_show_text(cr, close);

    double top = py + pad + title_h;
    help_column(cr, 0, px + pad, top);
    help_column(cr, 1, px + pad + col_w + gap, top);
}

static void draw_scene(App *app, cairo_t *cr) {
    Overlay *o = &app->overlay;
    draw_shot_fill(app, cr);

    if (selection_valid(app)) {
        RectD s = app->selection;

        /* Oscurecer solo el exterior de la selección: antes se velaba toda
         * la pantalla y se volvía a pintar la captura dentro, duplicando el
         * trabajo por frame. */
        cairo_save(cr);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_rectangle(cr, 0, 0, o->width, o->height);
        cairo_rectangle(cr, s.x, s.y, s.w, s.h);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.48);
        cairo_fill(cr);
        cairo_restore(cr);

        cairo_save(cr);
        cairo_rectangle(cr, s.x, s.y, s.w, s.h);
        cairo_clip(cr);
        ShapeSource src = {
            .surface = o->shot,
            .scale_x = o->shot_width > 0 ? (double)o->shot_width / o->width : 1,
            .scale_y = o->shot_height > 0 ? (double)o->shot_height / o->height : 1,
        };
        for (int i = 0; i < app->shapes.count; i++)
            shape_render(cr, &app->shapes.items[i], 0, 0, 1.0, &src);
        if (app->drawing_shape)
            shape_render(cr, &app->preview_shape, s.x, s.y, 0.9, &src);
        if (app->editing_text)
            draw_text_editor(app, cr);
        cairo_restore(cr);

        draw_selection_chrome(app, cr);
    } else {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.48);
        cairo_paint(cr);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.55);
        set_font(cr, 15, false);
        text_center(cr, o->width / 2, o->height / 2,
                    "Drag to select the area you want to capture");
    }

    draw_toolbar(app, cr);
    draw_hints(app, cr);
    if (app->show_help)
        draw_help(app, cr);

    if (app->smoke_test) {
        cairo_set_source_rgb(cr, 1, 0, 1);
        cairo_set_line_width(cr, 6);
        cairo_rectangle(cr, 3, 3, o->width - 6, o->height - 6);
        cairo_stroke(cr);
    }
}

void render_overlay(App *app) {
    Overlay *o = &app->overlay;
    if (!o->configured || o->buffer_count == 0 || o->width == 0 || o->height == 0)
        return;

    ShmBuffer *buf = NULL;
    for (int i = 0; i < o->buffer_count; i++) {
        if (!o->buffers[i].busy) {
            buf = &o->buffers[i];
            break;
        }
    }
    if (!buf) {
        app->pending_frame = true;
        return;
    }

    bool full = app->damage_full || !buf->valid;
    RectD d = app->damage;
    if (!full) {
        if (d.w <= 0 || d.h <= 0) {
            app->dirty = false;
            return;
        }
        /* Margen para cubrir antialiasing en los bordes del daño. */
        double x0 = fmax(0, d.x - 2);
        double y0 = fmax(0, d.y - 2);
        double x1 = fmin(o->width, d.x + d.w + 2);
        double y1 = fmin(o->height, d.y + d.h + 2);
        d = (RectD){x0, y0, x1 - x0, y1 - y0};
        if (d.w <= 0 || d.h <= 0) {
            app->dirty = false;
            return;
        }
        if (d.x <= 0 && d.y <= 0 && d.x + d.w >= o->width &&
            d.y + d.h >= o->height)
            full = true;
    }
    if (full) {
        d = (RectD){0, 0, (double)o->width, (double)o->height};
    } else if (o->last_buffer && o->last_buffer != buf &&
               o->last_buffer->size == buf->size) {
        /* El compositor puede mostrar el buffer entero (p. ej. scanout) y no
         * solo la región dañada: se parte del último frame vigente antes de
         * pintar el daño para que cada buffer commiteado esté completo. */
        cairo_surface_flush(buf->surface);
        memcpy(buf->data, o->last_buffer->data, buf->size);
        cairo_surface_mark_dirty(buf->surface);
    }

    cairo_t *cr = cairo_create(buf->surface);
    cairo_scale(cr, o->buffer_scale, o->buffer_scale);
    /* Clip alineado a píxel: dentro del daño el resultado debe ser idéntico
     * a un repintado completo. */
    double cx = floor(d.x), cy = floor(d.y);
    double cw = ceil(d.x + d.w) - cx, ch = ceil(d.y + d.h) - cy;
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
    cairo_rectangle(cr, cx, cy, cw, ch);
    cairo_clip(cr);
    cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
    if (!o->shot) {
        /* La captura cubre todo el overlay: solo hace falta limpiar cuando
         * no la hay. */
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 1);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    }
    draw_scene(app, cr);
    cairo_destroy(cr);

    int bx0 = (int)floor(d.x * o->buffer_scale);
    int by0 = (int)floor(d.y * o->buffer_scale);
    int bx1 = (int)ceil((d.x + d.w) * o->buffer_scale);
    int by1 = (int)ceil((d.y + d.h) * o->buffer_scale);
    if (bx0 < 0) bx0 = 0;
    if (by0 < 0) by0 = 0;
    if (bx1 > buf->width) bx1 = buf->width;
    if (by1 > buf->height) by1 = buf->height;

    wl_surface_attach(o->surface, buf->wl_buffer, 0, 0);
    wl_surface_damage_buffer(o->surface, bx0, by0, bx1 - bx0, by1 - by0);
    wl_surface_commit(o->surface);
    buf->busy = true;
    buf->valid = true;
    o->last_buffer = buf;
    app->dirty = false;
    app->pending_frame = false;
    app->damage_full = false;
    app->damage = (RectD){0, 0, 0, 0};
}
