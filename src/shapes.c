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

void shape_render(cairo_t *cr, const Shape *s, double ox, double oy,
                  double alpha) {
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

    if (s->type == SHAPE_RECT) {
        double x = fmin(x0, x1), y = fmin(y0, y1);
        double w = fabs(x1 - x0), h = fabs(y1 - y0);
        cairo_rectangle(cr, x, y, w, h);
        cairo_stroke(cr);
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
