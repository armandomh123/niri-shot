#include "app.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static Shape *copy_shapes(const Shape *items, int count) {
    if (count <= 0)
        return NULL;
    Shape *copy = malloc((size_t)count * sizeof *copy);
    if (!copy)
        return NULL;
    memcpy(copy, items, (size_t)count * sizeof *copy);
    return copy;
}

static void snapshot_push(ShapeSnapshot **array, int *count, int *cap,
                          Shape *items, int item_count) {
    if (*count == *cap) {
        int new_cap = *cap ? *cap * 2 : 16;
        ShapeSnapshot *grown = realloc(*array, (size_t)new_cap * sizeof *grown);
        if (!grown) {
            free(items);
            return;
        }
        *array = grown;
        *cap = new_cap;
    }
    (*array)[*count].items = items;
    (*array)[*count].count = item_count;
    (*count)++;
}

static void snapshots_clear(ShapeSnapshot *array, int *count) {
    for (int i = 0; i < *count; i++)
        free(array[i].items);
    *count = 0;
}

void shapes_init(ShapeStore *s) {
    memset(s, 0, sizeof *s);
}

void shapes_free(ShapeStore *s) {
    free(s->items);
    snapshots_clear(s->undo, &s->undo_count);
    snapshots_clear(s->redo, &s->redo_count);
    free(s->undo);
    free(s->redo);
    memset(s, 0, sizeof *s);
}

void shapes_begin_action(ShapeStore *s) {
    Shape *copy = copy_shapes(s->items, s->count);
    if (s->count > 0 && !copy) {
        /* Sin memoria para el snapshot: mejor perder el historial que
         * dejar una entrada con items NULL y count > 0. */
        snapshots_clear(s->undo, &s->undo_count);
        snapshots_clear(s->redo, &s->redo_count);
        return;
    }
    snapshot_push(&s->undo, &s->undo_count, &s->undo_cap, copy, s->count);
    snapshots_clear(s->redo, &s->redo_count);
}

void shapes_add(ShapeStore *s, const Shape *shape) {
    if (s->count == s->cap) {
        int new_cap = s->cap ? s->cap * 2 : 16;
        Shape *grown = realloc(s->items, (size_t)new_cap * sizeof *grown);
        if (!grown)
            return;
        s->items = grown;
        s->cap = new_cap;
    }
    s->items[s->count++] = *shape;
}

bool shapes_undo(ShapeStore *s) {
    if (s->undo_count == 0)
        return false;
    ShapeSnapshot snap = s->undo[--s->undo_count];
    snapshot_push(&s->redo, &s->redo_count, &s->redo_cap, s->items, s->count);
    s->items = snap.items;
    s->count = snap.count;
    s->cap = snap.count;
    return true;
}

bool shapes_redo(ShapeStore *s) {
    if (s->redo_count == 0)
        return false;
    ShapeSnapshot snap = s->redo[--s->redo_count];
    snapshot_push(&s->undo, &s->undo_count, &s->undo_cap, s->items, s->count);
    s->items = snap.items;
    s->count = snap.count;
    s->cap = snap.count;
    return true;
}

bool shapes_delete_last(ShapeStore *s) {
    if (s->count == 0)
        return false;
    shapes_begin_action(s);
    s->count--;
    return true;
}

#define BLUR_MAX_DIM 512
#define BLUR_CACHE_SLOTS 8

/* Cache de tiles desenfocados. Las anotaciones confirmadas se redibujan en
 * cada frame, así que sin cache cada una repetía el downscale y las dos
 * pasadas del blur. La clave es la geometría efectiva de muestreo más la
 * captura de origen: undo/redo y mover la selección reutilizan el tile. */
typedef struct {
    bool used;
    cairo_surface_t *tile;
    int tw, th;
    double dx, dy, w, h;
    double scale_x, scale_y, off_x, off_y;
    const uint32_t *pixels;
    int shot_w, shot_h;
} BlurCacheEntry;

static BlurCacheEntry blur_cache[BLUR_CACHE_SLOTS];
static int blur_cache_next;

void shapes_render_cache_free(void) {
    for (int i = 0; i < BLUR_CACHE_SLOTS; i++) {
        if (blur_cache[i].tile)
            cairo_surface_destroy(blur_cache[i].tile);
    }
    memset(blur_cache, 0, sizeof blur_cache);
    blur_cache_next = 0;
}

/* Desenfoque de caja separable sobre píxeles XRGB. La división por la
 * ventana se sustituye por un recíproco entero exacto para estos rangos. */
static inline uint32_t div_win(uint32_t v, uint32_t recip) {
    return (uint32_t)(((uint64_t)v * recip) >> 32);
}

static void box_blur_h(const uint32_t *src, uint32_t *dst, int w, int h,
                       int pitch, int r) {
    int win = 2 * r + 1;
    uint32_t recip = (uint32_t)(((1ull << 32) + (uint32_t)win - 1) / (uint32_t)win);
    for (int y = 0; y < h; y++) {
        const uint32_t *row = src + (size_t)y * pitch;
        uint32_t *out = dst + (size_t)y * pitch;
        uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
        for (int k = -r; k <= r; k++) {
            int xx = k < 0 ? 0 : (k >= w ? w - 1 : k);
            uint32_t p = row[xx];
            sa += p >> 24;
            sr += (p >> 16) & 0xff;
            sg += (p >> 8) & 0xff;
            sb += p & 0xff;
        }
        for (int x = 0; x < w; x++) {
            out[x] = (div_win(sa, recip) << 24) | (div_win(sr, recip) << 16) |
                     (div_win(sg, recip) << 8) | div_win(sb, recip);
            int xo = x - r < 0 ? 0 : x - r;
            int xi = x + r + 1 >= w ? w - 1 : x + r + 1;
            uint32_t po = row[xo], pi = row[xi];
            sa = sa - (po >> 24) + (pi >> 24);
            sr = sr - ((po >> 16) & 0xff) + ((pi >> 16) & 0xff);
            sg = sg - ((po >> 8) & 0xff) + ((pi >> 8) & 0xff);
            sb = sb - (po & 0xff) + (pi & 0xff);
        }
    }
}

/* Traspone un bloque w×h. El pase vertical del blur recorre columnas y es
 * hostil a la caché; hacerlo como horizontal sobre la imagen traspuesta es
 * mucho más rápido. */
static void transpose(const uint32_t *src, int src_pitch, uint32_t *dst,
                      int dst_pitch, int w, int h) {
    enum { T = 16 };
    for (int y = 0; y < h; y += T)
        for (int x = 0; x < w; x += T)
            for (int j = y; j < y + T && j < h; j++)
                for (int i = x; i < x + T && i < w; i++)
                    dst[(size_t)i * dst_pitch + j] = src[(size_t)j * src_pitch + i];
}

static bool blur_passes(uint32_t *pix, int w, int h, int pitch, int radius) {
    uint32_t *aux = malloc((size_t)h * pitch * sizeof *aux);
    uint32_t *tmp = malloc((size_t)w * h * sizeof *tmp);
    if (!aux || !tmp) {
        free(aux);
        free(tmp);
        return false;
    }
    box_blur_h(pix, aux, w, h, pitch, radius);
    /* Trasponer: h columnas y w filas, cada fila mide h. */
    transpose(aux, pitch, tmp, h, w, h);
    box_blur_h(tmp, aux, h, w, h, radius);
    transpose(aux, h, pix, pitch, h, w);
    free(aux);
    free(tmp);
    return true;
}

/* Genera el tile reducido y desenfocado de una figura. Devuelve false si no
 * hay memoria. */
static bool blur_tile_build(BlurCacheEntry *e, double dx, double dy, double w,
                            double h, const ShapeSource *src,
                            const uint32_t *spix, int sw, int sh, int spitch) {
    double sx0 = dx * src->scale_x + src->off_x;
    double sy0 = dy * src->scale_y + src->off_y;
    double rw = fmax(1, w * src->scale_x);
    double rh = fmax(1, h * src->scale_y);

    int tw = (int)lround(rw);
    int th = (int)lround(rh);
    if (tw > BLUR_MAX_DIM) tw = BLUR_MAX_DIM;
    if (th > BLUR_MAX_DIM) th = BLUR_MAX_DIM;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;

    /* RGB24: el resultado del blur es opaco y así no arrastramos el canal
     * alpha de la captura (que en XRGB no tiene significado). */
    cairo_surface_t *tile = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
    if (cairo_surface_status(tile) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(tile);
        return false;
    }
    int tpitch = cairo_image_surface_get_stride(tile) / 4;
    uint32_t *tp = (uint32_t *)cairo_image_surface_get_data(tile);

    for (int j = 0; j < th; j++) {
        int sy = (int)(sy0 + (j + 0.5) * rh / th);
        sy = sy < 0 ? 0 : (sy >= sh ? sh - 1 : sy);
        for (int i = 0; i < tw; i++) {
            int sx = (int)(sx0 + (i + 0.5) * rw / tw);
            sx = sx < 0 ? 0 : (sx >= sw ? sw - 1 : sx);
            tp[(size_t)j * tpitch + i] = spix[(size_t)sy * spitch + sx];
        }
    }

    int radius = (int)(fmin(tw, th) / 8.0);
    if (radius < 2)
        radius = 2;
    blur_passes(tp, tw, th, tpitch, radius);
    cairo_surface_mark_dirty(tile);

    e->used = true;
    e->tile = tile;
    e->tw = tw;
    e->th = th;
    e->dx = dx;
    e->dy = dy;
    e->w = w;
    e->h = h;
    e->scale_x = src->scale_x;
    e->scale_y = src->scale_y;
    e->off_x = src->off_x;
    e->off_y = src->off_y;
    e->pixels = spix;
    e->shot_w = sw;
    e->shot_h = sh;
    return true;
}

/* Redacción: muestra la captura bajo el rectángulo en una rejilla reducida y
 * la desenfoca. Si no hay captura disponible pinta una franja opaca. */
static void render_blur(cairo_t *cr, const Shape *s, double ox, double oy,
                        const ShapeSource *src) {
    double rx = fmin(s->x0, s->x1), ry = fmin(s->y0, s->y1);
    double w = fabs(s->x1 - s->x0), h = fabs(s->y1 - s->y0);
    if (w < 1 || h < 1)
        return;
    double dx = rx + ox, dy = ry + oy;

    cairo_surface_t *shot = src ? src->surface : NULL;
    bool usable = shot &&
                  cairo_surface_get_type(shot) == CAIRO_SURFACE_TYPE_IMAGE &&
                  (cairo_image_surface_get_format(shot) == CAIRO_FORMAT_ARGB32 ||
                   cairo_image_surface_get_format(shot) == CAIRO_FORMAT_RGB24);
    if (!usable) {
        cairo_rectangle(cr, dx, dy, w, h);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.9);
        cairo_fill(cr);
        return;
    }

    cairo_surface_flush(shot);
    int sw = cairo_image_surface_get_width(shot);
    int sh = cairo_image_surface_get_height(shot);
    int spitch = cairo_image_surface_get_stride(shot) / 4;
    const uint32_t *spix = (const uint32_t *)cairo_image_surface_get_data(shot);
    if (!spix || sw <= 0 || sh <= 0)
        return;

    BlurCacheEntry *entry = NULL;
    for (int i = 0; i < BLUR_CACHE_SLOTS; i++) {
        BlurCacheEntry *e = &blur_cache[i];
        if (e->used && e->tile && e->dx == dx && e->dy == dy && e->w == w &&
            e->h == h && e->scale_x == src->scale_x &&
            e->scale_y == src->scale_y && e->off_x == src->off_x &&
            e->off_y == src->off_y && e->pixels == spix && e->shot_w == sw &&
            e->shot_h == sh) {
            entry = e;
            break;
        }
    }
    if (!entry) {
        entry = &blur_cache[blur_cache_next];
        blur_cache_next = (blur_cache_next + 1) % BLUR_CACHE_SLOTS;
        if (entry->tile)
            cairo_surface_destroy(entry->tile);
        memset(entry, 0, sizeof *entry);
        if (!blur_tile_build(entry, dx, dy, w, h, src, spix, sw, sh, spitch)) {
            memset(entry, 0, sizeof *entry);
            return;
        }
    }

    cairo_save(cr);
    cairo_rectangle(cr, dx, dy, w, h);
    cairo_clip(cr);
    cairo_translate(cr, dx, dy);
    cairo_scale(cr, w / entry->tw, h / entry->th);
    cairo_set_source_surface(cr, entry->tile, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);
}

void shape_render(cairo_t *cr, const Shape *s, double ox, double oy,
                  double alpha, const ShapeSource *src) {
    double x0 = s->x0 + ox, y0 = s->y0 + oy;
    double x1 = s->x1 + ox, y1 = s->y1 + oy;
    double a = ((s->color >> 24) & 0xff) / 255.0 * alpha;
    cairo_set_source_rgba(cr, ((s->color >> 16) & 0xff) / 255.0,
                         ((s->color >> 8) & 0xff) / 255.0,
                         (s->color & 0xff) / 255.0, a);
    cairo_set_line_width(cr, s->width);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    if (s->type == SHAPE_TEXT) {
        cairo_save(cr);
        cairo_select_font_face(cr, "Cantarell", CAIRO_FONT_SLANT_NORMAL,
                               CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, s->font_size > 0 ? s->font_size : 20);
        cairo_move_to(cr, x0 + 1, y0 + 1);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.62 * alpha);
        cairo_show_text(cr, s->text);
        cairo_move_to(cr, x0, y0);
        cairo_set_source_rgba(cr, ((s->color >> 16) & 0xff) / 255.0,
                             ((s->color >> 8) & 0xff) / 255.0,
                             (s->color & 0xff) / 255.0, a);
        cairo_show_text(cr, s->text);
        cairo_restore(cr);
        return;
    }

    if (s->type == SHAPE_RECT || s->type == SHAPE_RECT_FILL) {
        double x = fmin(x0, x1), y = fmin(y0, y1);
        double w = fabs(x1 - x0), h = fabs(y1 - y0);
        cairo_rectangle(cr, x, y, w, h);
        if (s->type == SHAPE_RECT)
            cairo_stroke(cr);
        else
            cairo_fill(cr);
        return;
    }

    if (s->type == SHAPE_HIGHLIGHT) {
        double x = fmin(x0, x1), y = fmin(y0, y1);
        double w = fabs(x1 - x0), h = fabs(y1 - y0);
        cairo_save(cr);
        cairo_rectangle(cr, x, y, w, h);
        cairo_clip(cr);
        /* Multiplicar deja visible el texto que queda debajo. */
        cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
        cairo_set_source_rgba(cr, ((s->color >> 16) & 0xff) / 255.0,
                             ((s->color >> 8) & 0xff) / 255.0,
                             (s->color & 0xff) / 255.0, 0.5 * alpha);
        cairo_paint(cr);
        cairo_restore(cr);
        return;
    }

    if (s->type == SHAPE_BLUR) {
        render_blur(cr, s, ox, oy, src);
        return;
    }

    if (s->type == SHAPE_LINE) {
        cairo_move_to(cr, x0, y0);
        cairo_line_to(cr, x1, y1);
        cairo_stroke(cr);
        return;
    }

    double dx = x1 - x0, dy = y1 - y0;
    double len = hypot(dx, dy);
    if (len < 0.5)
        return;
    double ux = dx / len, uy = dy / len;
    double head = fmin(20.0, fmax(9.0, s->width * 4.5));
    if (head > len)
        head = len;
    double bx = x1 - ux * head, by = y1 - uy * head;

    cairo_move_to(cr, x0, y0);
    cairo_line_to(cr, bx, by);
    cairo_stroke(cr);

    cairo_move_to(cr, x1, y1);
    cairo_line_to(cr, bx - uy * head * 0.48, by + ux * head * 0.48);
    cairo_line_to(cr, bx + uy * head * 0.48, by - ux * head * 0.48);
    cairo_close_path(cr);
    cairo_fill(cr);
}
