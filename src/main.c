#include "app.h"

#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <linux/input-event-codes.h>

#include <xkbcommon/xkbcommon-keysyms.h>

static App g_app;

static void on_signal(int sig) {
    (void)sig;
    g_app.running = false;
}

static void install_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* sin SA_RESTART: interrumpe wl_display_dispatch */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGALRM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

static void log_msg(App *app, const char *fmt, ...) {
    if (!app->verbose)
        return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "niri-shot: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
}

static double clampd(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void text_edit_begin(App *app, double x, double y);
static void text_edit_cancel(App *app);
static void text_edit_commit(App *app);
static void text_edit_key(App *app, xkb_keysym_t sym, bool ctrl, bool shift);
static void ensure_compose(App *app);

static bool rect_contains(RectD r, double x, double y) {
    return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h;
}

/* ------------------------------------------------------------------ */
/* Outputs                                                             */
/* ------------------------------------------------------------------ */

static void output_geometry(void *data, struct wl_output *output, int32_t x,
                            int32_t y, int32_t phys_w, int32_t phys_h,
                            int32_t subpixel, const char *make,
                            const char *model, int32_t transform) {
    (void)output;
    (void)subpixel;
    (void)make;
    (void)model;
    OutputInfo *info = data;
    info->x = x;
    info->y = y;
    info->phys_w = phys_w;
    info->phys_h = phys_h;
    info->transform = transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
                        int32_t width, int32_t height, int32_t refresh) {
    (void)output;
    (void)refresh;
    OutputInfo *info = data;
    if (flags & WL_OUTPUT_MODE_CURRENT) {
        info->mode_w = width;
        info->mode_h = height;
    }
}

static void output_done(void *data, struct wl_output *output) {
    (void)output;
    OutputInfo *info = data;
    if (!info->name[0])
        snprintf(info->name, sizeof info->name, "output-%u", info->global_name);
    info->done = true;
}

static void output_scale(void *data, struct wl_output *output, int32_t factor) {
    (void)output;
    OutputInfo *info = data;
    info->scale = factor > 0 ? factor : 1;
}

static void output_name(void *data, struct wl_output *output, const char *name) {
    (void)output;
    OutputInfo *info = data;
    snprintf(info->name, sizeof info->name, "%s", name);
}

static void output_description(void *data, struct wl_output *output,
                               const char *description) {
    (void)output;
    OutputInfo *info = data;
    snprintf(info->description, sizeof info->description, "%s", description);
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name,
    .description = output_description,
};

/* ------------------------------------------------------------------ */
/* Registro de globals                                                 */
/* ------------------------------------------------------------------ */

static void add_output(App *app, struct wl_registry *registry, uint32_t name,
                       uint32_t version) {
    if (app->output_count == app->output_cap) {
        int cap = app->output_cap ? app->output_cap * 2 : 4;
        OutputInfo *grown = realloc(app->outputs, (size_t)cap * sizeof *grown);
        if (!grown)
            return;
        app->outputs = grown;
        app->output_cap = cap;
    }
    OutputInfo *info = &app->outputs[app->output_count++];
    memset(info, 0, sizeof *info);
    info->global_name = name;
    info->version = version;
    info->scale = 1;
    info->transform = WL_OUTPUT_TRANSFORM_NORMAL;
    uint32_t bind_version = version < 4 ? version : 4;
    info->wl_output = wl_registry_bind(registry, name, &wl_output_interface,
                                      bind_version);
    if (info->wl_output)
        wl_output_add_listener(info->wl_output, &output_listener, info);
}

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface,
                            uint32_t version) {
    App *app = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4 ? version : 4;
        app->compositor = wl_registry_bind(registry, name,
                                          &wl_compositor_interface, v);
    } else if (strcmp(interface, wl_shm_interface.name) == 0) {
        app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface, wl_seat_interface.name) == 0) {
        uint32_t v = version < 5 ? version : 5;
        app->seat = wl_registry_bind(registry, name, &wl_seat_interface, v);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        add_output(app, registry, name, version);
    } else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        app->layer_shell = wl_registry_bind(registry, name,
                                           &zwlr_layer_shell_v1_interface, 1);
    } else if (strcmp(interface, zwlr_screencopy_manager_v1_interface.name) == 0) {
        app->screencopy = wl_registry_bind(
            registry, name, &zwlr_screencopy_manager_v1_interface, 1);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry,
                                   uint32_t name) {
    (void)registry;
    App *app = data;
    for (int i = 0; i < app->output_count; i++) {
        if (app->outputs[i].global_name == name) {
            app->outputs[i].removed = true;
            if (app->output == &app->outputs[i])
                app->running = false;
        }
    }
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static OutputInfo *output_by_name(App *app, const char *name) {
    if (!name || !*name)
        return NULL;
    for (int i = 0; i < app->output_count; i++) {
        if (!app->outputs[i].removed && strcmp(app->outputs[i].name, name) == 0)
            return &app->outputs[i];
    }
    return NULL;
}

/* Ejecuta `niri msg --json focused-output` sin pasar por /bin/sh: ahorra el
 * arranque del shell en cada lanzamiento. */
static bool read_focused_output(char *buf, size_t size) {
    int fds[2];
    if (pipe(fds) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0)
            _exit(127);
        close(fds[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp("niri", "niri", "msg", "--json", "focused-output", (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    size_t len = 0;
    while (len + 1 < size) {
        ssize_t n = read(fds[0], buf + len, size - 1 - len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        len += (size_t)n;
    }
    buf[len] = '\0';
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static OutputInfo *choose_output(App *app) {
    OutputInfo *found = output_by_name(app, app->output_name);
    if (found)
        return found;
    found = output_by_name(app, getenv("NIRI_SHOT_OUTPUT"));
    if (found)
        return found;

    char buf[8192];
    if (read_focused_output(buf, sizeof buf)) {
        char *p = strstr(buf, "\"name\":\"");
        if (p) {
            p += 8;
            char *q = strchr(p, '"');
            if (q) {
                *q = '\0';
                found = output_by_name(app, p);
                if (found)
                    return found;
            }
        }
    }
    for (int i = 0; i < app->output_count; i++) {
        if (!app->outputs[i].removed)
            return &app->outputs[i];
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Cursor                                                              */
/* ------------------------------------------------------------------ */

static const char *cursor_for_handle(int handle) {
    switch (handle) {
    case 0:
    case 4: return "nwse-resize";
    case 2:
    case 6: return "nesw-resize";
    case 1:
    case 5: return "ns-resize";
    case 3:
    case 7: return "ew-resize";
    default: return "crosshair";
    }
}

static void set_cursor(App *app, const char *name) {
    if (!app->pointer || !app->cursor_surface || !app->cursor_theme ||
        app->pointer_enter_serial == 0)
        return;
    if (app->cursor_name && strcmp(app->cursor_name, name) == 0)
        return;
    struct wl_cursor *cursor = wl_cursor_theme_get_cursor(app->cursor_theme, name);
    if (!cursor)
        cursor = wl_cursor_theme_get_cursor(app->cursor_theme, "left_ptr");
    if (!cursor || cursor->image_count == 0)
        return;
    struct wl_cursor_image *image = cursor->images[0];
    wl_pointer_set_cursor(app->pointer, app->pointer_enter_serial,
                          app->cursor_surface, image->hotspot_x,
                          image->hotspot_y);
    wl_surface_attach(app->cursor_surface, wl_cursor_image_get_buffer(image), 0, 0);
    wl_surface_damage_buffer(app->cursor_surface, 0, 0, (int)image->width,
                            (int)image->height);
    wl_surface_commit(app->cursor_surface);
    app->cursor_name = name;
}

/* ------------------------------------------------------------------ */
/* Selección                                                           */
/* ------------------------------------------------------------------ */

static void selection_clamp(App *app) {
    RectD *s = &app->selection;
    if (s->w < 0) {
        s->x += s->w;
        s->w = -s->w;
    }
    if (s->h < 0) {
        s->y += s->h;
        s->h = -s->h;
    }
    if (s->w > app->overlay.width)
        s->w = app->overlay.width;
    if (s->h > app->overlay.height)
        s->h = app->overlay.height;
    s->x = clampd(s->x, 0, app->overlay.width - s->w);
    s->y = clampd(s->y, 0, app->overlay.height - s->h);
}

static int selection_handle_at(App *app, double x, double y) {
    if (!app->has_selection)
        return -1;
    RectD s = app->selection;
    const double tol = 7;
    bool in_x = x >= s.x - tol && x <= s.x + s.w + tol;
    bool in_y = y >= s.y - tol && y <= s.y + s.h + tol;
    if (!in_x || !in_y)
        return -1;
    bool left = fabs(x - s.x) <= tol;
    bool right = fabs(x - (s.x + s.w)) <= tol;
    bool top = fabs(y - s.y) <= tol;
    bool bottom = fabs(y - (s.y + s.h)) <= tol;
    if (left && top) return 0;
    if (right && top) return 2;
    if (right && bottom) return 4;
    if (left && bottom) return 6;
    if (top) return 1;
    if (right) return 3;
    if (bottom) return 5;
    if (left) return 7;
    return -1;
}

void update_cursor(App *app) {
    const char *name = "crosshair";
    if (app->drag == DRAG_MOVE) {
        name = "grabbing";
    } else if (app->drag == DRAG_RESIZE) {
        name = cursor_for_handle(app->resize_handle);
    } else if (app->drag == DRAG_SHAPE) {
        name = "crosshair";
    } else if (app->hover_item >= 0) {
        name = "pointer";
    } else if (app->editing_text ||
               (app->has_selection && app->tool == TOOL_TEXT &&
                rect_contains(app->selection, app->pointer_x, app->pointer_y))) {
        name = "text";
    } else if (app->has_selection && app->tool == TOOL_SELECT) {
        int handle = selection_handle_at(app, app->pointer_x, app->pointer_y);
        if (handle >= 0)
            name = cursor_for_handle(handle);
        else if (rect_contains(app->selection, app->pointer_x, app->pointer_y))
            name = "fleur";
    }
    set_cursor(app, name);
}

void request_redraw(App *app) {
    app->damage_full = true;
    app->dirty = true;
}

/* Marca una región lógica para repintar. Si el daño acumulado ya es total
 * no hay nada que hacer. */
void request_damage(App *app, RectD rect) {
    if (!isfinite(rect.x) || !isfinite(rect.y) || !isfinite(rect.w) ||
        !isfinite(rect.h) || rect.w <= 0 || rect.h <= 0) {
        request_redraw(app);
        return;
    }
    app->dirty = true;
    if (app->damage_full)
        return;
    RectD *d = &app->damage;
    if (d->w <= 0 || d->h <= 0) {
        *d = rect;
        return;
    }
    double x0 = fmin(d->x, rect.x);
    double y0 = fmin(d->y, rect.y);
    double x1 = fmax(d->x + d->w, rect.x + rect.w);
    double y1 = fmax(d->y + d->h, rect.y + rect.h);
    *d = (RectD){x0, y0, x1 - x0, y1 - y0};
}

/* Caja del chrome de la selección: tiradores, borde y píldora con el tamaño. */
static RectD selection_damage_rect(App *app, RectD s) {
    RectD r = {s.x - 12, s.y - 52, s.w + 24, s.h + 64};
    /* La píldora se ancla al borde de la pantalla cuando la selección está
     * cerca de él, así que puede quedar fuera de la caja. */
    RectD pill = selection_pill_bounds(app, s);
    double x0 = fmin(r.x, pill.x), y0 = fmin(r.y, pill.y);
    double x1 = fmax(r.x + r.w, pill.x + pill.w);
    double y1 = fmax(r.y + r.h, pill.y + pill.h);
    return (RectD){x0, y0, x1 - x0, y1 - y0};
}

/* Franja del editor de texto (el texto va recortado por la selección). */
static RectD text_editor_damage_for(App *app, double font_size) {
    RectD s = app->selection;
    double top = s.y + app->text_y - font_size * 2 - 16;
    return (RectD){s.x, top, s.w, font_size * 4 + 32};
}

/* Caja de una figura de previsualización en coordenadas de pantalla. */
static RectD shape_damage_rect(App *app, const Shape *s) {
    RectD sel = app->selection;
    double x0 = sel.x + fmin(s->x0, s->x1);
    double y0 = sel.y + fmin(s->y0, s->y1);
    double x1 = sel.x + fmax(s->x0, s->x1);
    double y1 = sel.y + fmax(s->y0, s->y1);
    double m = fmax(24, s->width * 3 + 10);
    return (RectD){x0 - m, y0 - m, x1 - x0 + 2 * m, y1 - y0 + 2 * m};
}

static void select_all(App *app) {
    if (!app->overlay.configured)
        return;
    app->has_selection = true;
    app->selection = (RectD){0, 0, app->overlay.width, app->overlay.height};
    request_redraw(app);
}

static void nudge_selection(App *app, double dx, double dy) {
    if (!app->has_selection)
        return;
    RectD before = app->selection;
    app->selection.x = clampd(app->selection.x + dx, 0,
                              app->overlay.width - app->selection.w);
    app->selection.y = clampd(app->selection.y + dy, 0,
                              app->overlay.height - app->selection.h);
    request_damage(app, selection_damage_rect(app, before));
    request_damage(app, selection_damage_rect(app, app->selection));
}

/* ------------------------------------------------------------------ */
/* Arrastre                                                            */
/* ------------------------------------------------------------------ */

static void start_new_selection(App *app, double x, double y) {
    app->drag_origin = app->selection;
    app->drag_restore = app->has_selection;
    app->drag = DRAG_NEW;
    app->drag_start_x = clampd(x, 0, app->overlay.width);
    app->drag_start_y = clampd(y, 0, app->overlay.height);
    app->has_selection = true;
    app->selection = (RectD){app->drag_start_x, app->drag_start_y, 0, 0};
}

static void start_move(App *app, double x, double y) {
    app->drag = DRAG_MOVE;
    app->drag_origin = app->selection;
    app->drag_start_x = x;
    app->drag_start_y = y;
}

static void start_resize(App *app, double x, double y, int handle) {
    app->drag = DRAG_RESIZE;
    app->drag_origin = app->selection;
    app->drag_start_x = x;
    app->drag_start_y = y;
    app->resize_handle = handle;
}

static void start_shape(App *app, double x, double y) {
    RectD s = app->selection;
    double lx = clampd(x - s.x, 0, s.w);
    double ly = clampd(y - s.y, 0, s.h);
    ShapeType type = SHAPE_RECT;
    if (app->tool == TOOL_LINE)
        type = SHAPE_LINE;
    else if (app->tool == TOOL_ARROW)
        type = SHAPE_ARROW;
    else if (app->tool == TOOL_RECT_FILL)
        type = SHAPE_RECT_FILL;
    else if (app->tool == TOOL_HIGHLIGHT)
        type = SHAPE_HIGHLIGHT;
    else if (app->tool == TOOL_BLUR)
        type = SHAPE_BLUR;
    app->preview_shape = (Shape){
        .type = type,
        .x0 = lx,
        .y0 = ly,
        .x1 = lx,
        .y1 = ly,
        .color = palette_color(app->color_index),
        .width = app->line_width,
    };
    app->drawing_shape = true;
    app->drag = DRAG_SHAPE;
}

static void cancel_drag(App *app) {
    if (app->drag == DRAG_NEW) {
        if (app->drag_restore) {
            app->selection = app->drag_origin;
            app->has_selection = true;
        } else {
            app->has_selection = false;
        }
    } else if (app->drag == DRAG_MOVE || app->drag == DRAG_RESIZE) {
        app->selection = app->drag_origin;
    } else if (app->drag == DRAG_SHAPE) {
        app->drawing_shape = false;
    }
    app->drag = DRAG_NONE;
    app->drag_button = 0;
    app->resize_handle = -1;
    request_redraw(app);
    update_cursor(app);
}

static void pointer_press(App *app, double x, double y) {
    if (app->editing_text)
        text_edit_commit(app);
    if (app->drag != DRAG_NONE)
        return;
    if (app->show_help) {
        app->show_help = false;
        request_redraw(app);
        return;
    }
    if (toolbar_click(app, x, y))
        return;
    if (!app->has_selection) {
        start_new_selection(app, x, y);
        return;
    }
    if (app->tool == TOOL_SELECT) {
        int handle = selection_handle_at(app, x, y);
        if (handle >= 0) {
            start_resize(app, x, y, handle);
            return;
        }
        if (rect_contains(app->selection, x, y)) {
            start_move(app, x, y);
            return;
        }
        if (app->shapes.count == 0)
            start_new_selection(app, x, y);
        return;
    }
    if (app->tool == TOOL_TEXT) {
        if (rect_contains(app->selection, x, y))
            text_edit_begin(app, x, y);
        else if (app->shapes.count == 0)
            start_new_selection(app, x, y);
        return;
    }
    if (rect_contains(app->selection, x, y)) {
        start_shape(app, x, y);
        return;
    }
    if (app->shapes.count == 0)
        start_new_selection(app, x, y);
}

static void resize_selection(App *app, double px, double py) {
    RectD origin = app->drag_origin;
    double left = origin.x, right = origin.x + origin.w;
    double top = origin.y, bottom = origin.y + origin.h;
    int h = app->resize_handle;
    if (h == 0 || h == 6 || h == 7)
        left = clampd(px, 0, right - 4);
    if (h == 2 || h == 3 || h == 4)
        right = clampd(px, left + 4, app->overlay.width);
    if (h == 0 || h == 1 || h == 2)
        top = clampd(py, 0, bottom - 4);
    if (h == 4 || h == 5 || h == 6)
        bottom = clampd(py, top + 4, app->overlay.height);
    app->selection = (RectD){left, top, right - left, bottom - top};
}

static void pointer_release(App *app) {
    if (app->drag == DRAG_NEW) {
        if (app->selection.w < 3 || app->selection.h < 3) {
            app->has_selection = false;
        } else {
            selection_clamp(app);
            shapes_free(&app->shapes);
            shapes_init(&app->shapes);
        }
    } else if (app->drag == DRAG_SHAPE) {
        Shape *s = &app->preview_shape;
        bool ok;
        bool is_rect = s->type == SHAPE_RECT || s->type == SHAPE_RECT_FILL ||
                       s->type == SHAPE_HIGHLIGHT || s->type == SHAPE_BLUR;
        if (is_rect)
            ok = fabs(s->x1 - s->x0) >= 3 && fabs(s->y1 - s->y0) >= 3;
        else
            ok = hypot(s->x1 - s->x0, s->y1 - s->y0) >= 4;
        if (ok) {
            /* Las anotaciones se guardan en coordenadas de pantalla para que
             * no se muevan al mover o redimensionar el área de captura. */
            Shape stored = *s;
            stored.x0 += app->selection.x;
            stored.y0 += app->selection.y;
            stored.x1 += app->selection.x;
            stored.y1 += app->selection.y;
            shapes_begin_action(&app->shapes);
            shapes_add(&app->shapes, &stored);
        }
        app->drawing_shape = false;
    }
    app->drag = DRAG_NONE;
    app->drag_button = 0;
    app->resize_handle = -1;
    request_redraw(app);
    update_cursor(app);
}

/* ------------------------------------------------------------------ */
/* Puntero                                                             */
/* ------------------------------------------------------------------ */

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t sx,
                          wl_fixed_t sy) {
    (void)pointer;
    (void)surface;
    App *app = data;
    app->pointer_enter_serial = serial;
    app->pointer_inside = true;
    app->pointer_x = wl_fixed_to_double(sx);
    app->pointer_y = wl_fixed_to_double(sy);
    app->cursor_name = NULL;
    update_cursor(app);
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface) {
    (void)pointer;
    (void)serial;
    (void)surface;
    App *app = data;
    app->pointer_inside = false;
    app->pointer_enter_serial = 0;
    app->hover_item = -1;
    request_damage(app, toolbar_bounds(app));
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                           wl_fixed_t sx, wl_fixed_t sy) {
    (void)pointer;
    (void)time;
    App *app = data;
    double x = wl_fixed_to_double(sx);
    double y = wl_fixed_to_double(sy);
    app->pointer_x = x;
    app->pointer_y = y;

    int hover = toolbar_hit(app, x, y);
    if (hover != app->hover_item) {
        app->hover_item = hover;
        request_damage(app, toolbar_bounds(app));
    }

    if (app->drag == DRAG_NEW) {
        bool was_valid = app->selection.w >= 1 && app->selection.h >= 1;
        RectD before = app->selection;
        double x1 = clampd(x, 0, app->overlay.width);
        double y1 = clampd(y, 0, app->overlay.height);
        bool shift = app->xkb_state &&
                     xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_SHIFT,
                                                 XKB_STATE_MODS_EFFECTIVE);
        if (shift) {
            double dx = x1 - app->drag_start_x, dy = y1 - app->drag_start_y;
            double m = fmax(fabs(dx), fabs(dy));
            x1 = clampd(app->drag_start_x + (dx < 0 ? -m : m), 0,
                        app->overlay.width);
            y1 = clampd(app->drag_start_y + (dy < 0 ? -m : m), 0,
                        app->overlay.height);
        }
        app->selection = (RectD){fmin(app->drag_start_x, x1),
                                 fmin(app->drag_start_y, y1),
                                 fabs(x1 - app->drag_start_x),
                                 fabs(y1 - app->drag_start_y)};
        bool now_valid = app->selection.w >= 1 && app->selection.h >= 1;
        if (was_valid != now_valid) {
            /* Aparece o desaparece el velo completo y el texto central. */
            request_redraw(app);
        } else {
            request_damage(app, selection_damage_rect(app, before));
            request_damage(app, selection_damage_rect(app, app->selection));
        }
    } else if (app->drag == DRAG_MOVE) {
        RectD before = app->selection;
        RectD o = app->drag_origin;
        app->selection.x = clampd(o.x + (x - app->drag_start_x), 0,
                                   app->overlay.width - o.w);
        app->selection.y = clampd(o.y + (y - app->drag_start_y), 0,
                                   app->overlay.height - o.h);
        request_damage(app, selection_damage_rect(app, before));
        request_damage(app, selection_damage_rect(app, app->selection));
    } else if (app->drag == DRAG_RESIZE) {
        RectD before = app->selection;
        resize_selection(app, x, y);
        request_damage(app, selection_damage_rect(app, before));
        request_damage(app, selection_damage_rect(app, app->selection));
    } else if (app->drag == DRAG_SHAPE) {
        RectD before = shape_damage_rect(app, &app->preview_shape);
        RectD s = app->selection;
        double lx = clampd(x - s.x, 0, s.w);
        double ly = clampd(y - s.y, 0, s.h);
        bool shift = app->xkb_state &&
                     xkb_state_mod_name_is_active(app->xkb_state, XKB_MOD_NAME_SHIFT,
                                                 XKB_STATE_MODS_EFFECTIVE);
        if (shift && (app->preview_shape.type == SHAPE_RECT ||
                      app->preview_shape.type == SHAPE_RECT_FILL ||
                      app->preview_shape.type == SHAPE_HIGHLIGHT ||
                      app->preview_shape.type == SHAPE_BLUR)) {
            double dx = lx - app->preview_shape.x0;
            double dy = ly - app->preview_shape.y0;
            double m = fmax(fabs(dx), fabs(dy));
            lx = clampd(app->preview_shape.x0 + (dx < 0 ? -m : m), 0, s.w);
            ly = clampd(app->preview_shape.y0 + (dy < 0 ? -m : m), 0, s.h);
        }
        app->preview_shape.x1 = lx;
        app->preview_shape.y1 = ly;
        request_damage(app, before);
        request_damage(app, shape_damage_rect(app, &app->preview_shape));
    }
    update_cursor(app);
}

static void pointer_button(void *data, struct wl_pointer *pointer,
                           uint32_t serial, uint32_t time, uint32_t button,
                           uint32_t state) {
    (void)pointer;
    (void)time;
    App *app = data;

    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (button == BTN_RIGHT) {
            if (app->show_help) {
                app->show_help = false;
                request_redraw(app);
            } else if (app->editing_text)
                text_edit_cancel(app);
            else if (app->drag != DRAG_NONE || app->drawing_shape)
                cancel_drag(app);
            else
                app->running = false;
            return;
        }
        if (button == BTN_MIDDLE) {
            if (app->has_selection && app->drag == DRAG_NONE) {
                app->drag_button = button;
                start_move(app, app->pointer_x, app->pointer_y);
                update_cursor(app);
            }
            return;
        }
        if (button == BTN_LEFT) {
            app->button_down = true;
            app->last_button_serial = serial;
            app->drag_button = button;
            pointer_press(app, app->pointer_x, app->pointer_y);
            update_cursor(app);
        }
    } else if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (button == app->drag_button) {
            app->button_down = false;
            pointer_release(app);
        }
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                         uint32_t axis, wl_fixed_t value) {
    (void)pointer;
    (void)time;
    App *app = data;
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
        return;
    double v = wl_fixed_to_double(value);
    if (app->editing_text) {
        double old_font = app->font_size;
        app->font_size = clampd(app->font_size + (v > 0 ? 2 : -2), 8, 72);
        request_damage(app, text_editor_damage_for(app, old_font));
        request_damage(app, text_editor_damage_for(app, app->font_size));
    } else {
        if (app->tool == TOOL_TEXT)
            app->font_size = clampd(app->font_size + (v > 0 ? 2 : -2), 8, 72);
        else
            app->line_width = clampd(app->line_width + (v > 0 ? 1 : -1), 1, 12);
        if (app->has_selection)
            request_damage(app, selection_damage_rect(app, app->selection));
    }
}

static void pointer_frame(void *data, struct wl_pointer *pointer) {
    (void)data;
    (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer,
                                uint32_t source) {
    (void)data;
    (void)pointer;
    (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
                              uint32_t time, uint32_t axis) {
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
                                  uint32_t axis, int32_t discrete) {
    (void)data;
    (void)pointer;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
};

/* ------------------------------------------------------------------ */
/* Teclado                                                             */
/* ------------------------------------------------------------------ */

void finish_with_export(App *app, bool copy) {
    if (!app->has_selection)
        select_all(app);
    char *path = NULL;
    bool ok = save_capture(app, copy && !app->no_clipboard, true, &path);
    if (ok) {
        if (path)
            printf("%s\n", path);
        free(path);
        app->running = false;
    }
}

/* ------------------------------------------------------------------ */
/* Edición de texto                                                    */
/* ------------------------------------------------------------------ */

/* La tabla de compose se parsea solo cuando se empieza a escribir: forma
 * parte del arranque y casi nunca se usa. */
static void ensure_compose(App *app) {
    if (app->compose_state || app->compose_table || !app->xkb_context)
        return;
    const char *locale = setlocale(LC_CTYPE, NULL);
    if (!locale || !*locale)
        locale = "en_US.UTF-8";
    app->compose_table = xkb_compose_table_new_from_locale(
        app->xkb_context, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!app->compose_table)
        app->compose_table = xkb_compose_table_new_from_locale(
            app->xkb_context, "en_US.UTF-8", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (app->compose_table)
        app->compose_state = xkb_compose_state_new(app->compose_table,
                                                   XKB_COMPOSE_STATE_NO_FLAGS);
}

static void text_edit_begin(App *app, double x, double y) {
    RectD sel = app->selection;
    ensure_compose(app);
    app->editing_text = true;
    app->text_len = 0;
    app->text_buffer[0] = '\0';
    double max_x = sel.w > 8 ? sel.w - 8 : 0;
    double min_y = fmin(app->font_size, sel.h);
    double max_y = sel.h > 4 ? sel.h - 4 : sel.h;
    app->text_x = clampd(x - sel.x, 0, max_x);
    app->text_y = clampd(y - sel.y, min_y, fmax(min_y, max_y));
    if (app->compose_state)
        xkb_compose_state_reset(app->compose_state);
    request_redraw(app);
}

static void text_edit_cancel(App *app) {
    if (!app->editing_text)
        return;
    app->editing_text = false;
    app->text_len = 0;
    app->text_buffer[0] = '\0';
    if (app->compose_state)
        xkb_compose_state_reset(app->compose_state);
    request_redraw(app);
}

static void text_edit_commit(App *app) {
    if (!app->editing_text)
        return;
    app->editing_text = false;
    if (app->compose_state)
        xkb_compose_state_reset(app->compose_state);
    if (app->text_len == 0) {
        request_redraw(app);
        return;
    }
    Shape shape;
    memset(&shape, 0, sizeof shape);
    shape.type = SHAPE_TEXT;
    shape.x0 = app->selection.x + app->text_x;
    shape.y0 = app->selection.y + app->text_y;
    shape.color = palette_color(app->color_index);
    shape.width = app->line_width;
    shape.font_size = app->font_size;
    memcpy(shape.text, app->text_buffer, app->text_len + 1);
    shapes_begin_action(&app->shapes);
    shapes_add(&app->shapes, &shape);
    app->text_len = 0;
    app->text_buffer[0] = '\0';
    request_redraw(app);
}

static void text_delete_last_cp(App *app) {
    if (app->text_len == 0)
        return;
    size_t i = app->text_len - 1;
    while (i > 0 && (app->text_buffer[i] & 0xC0) == 0x80)
        i--;
    app->text_len = i;
    app->text_buffer[i] = '\0';
    request_damage(app, text_editor_damage_for(app, app->font_size));
}

static void text_append(App *app, const char *utf8, size_t len) {
    if (len == 0 || app->text_len + len >= sizeof app->text_buffer)
        return;
    memcpy(app->text_buffer + app->text_len, utf8, len);
    app->text_len += len;
    app->text_buffer[app->text_len] = '\0';
    request_damage(app, text_editor_damage_for(app, app->font_size));
}

static void text_edit_key(App *app, xkb_keysym_t sym, bool ctrl, bool shift) {
    (void)shift;
    if (sym == XKB_KEY_Escape) {
        text_edit_cancel(app);
        return;
    }
    if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
        text_edit_commit(app);
        return;
    }
    if (sym == XKB_KEY_BackSpace) {
        text_delete_last_cp(app);
        return;
    }
    if (sym == XKB_KEY_bracketleft || sym == XKB_KEY_bracketright) {
        double old_font = app->font_size;
        app->font_size = clampd(app->font_size + (sym == XKB_KEY_bracketright ? 2 : -2),
                                8, 72);
        request_damage(app, text_editor_damage_for(app, old_font));
        request_damage(app, text_editor_damage_for(app, app->font_size));
        return;
    }
    if (ctrl)
        return;

    xkb_keysym_t out = sym;
    if (app->compose_state) {
        xkb_compose_state_feed(app->compose_state, sym);
        enum xkb_compose_status status =
            xkb_compose_state_get_status(app->compose_state);
        if (status == XKB_COMPOSE_COMPOSING)
            return;
        if (status == XKB_COMPOSE_COMPOSED)
            out = xkb_compose_state_get_one_sym(app->compose_state);
        xkb_compose_state_reset(app->compose_state);
        if (status == XKB_COMPOSE_CANCELLED)
            return;
    }

    char utf8[32];
    int n = xkb_keysym_to_utf8(out, utf8, sizeof utf8);
    if (n <= 1)
        return;
    n--; /* sin el NUL final */
    if (n == 1 && ((unsigned char)utf8[0] < 0x20 || utf8[0] == 0x7f))
        return;
    text_append(app, utf8, (size_t)n);
}

/* Cambian las anotaciones: se repinta el área de la selección y la barra
 * (los botones de undo/redo cambian de estado). */
static void damage_shapes(App *app) {
    if (app->has_selection)
        request_damage(app, selection_damage_rect(app, app->selection));
    request_damage(app, toolbar_bounds(app));
}

static void handle_key(App *app, xkb_keysym_t sym, bool ctrl, bool shift) {
    if (app->editing_text) {
        text_edit_key(app, sym, ctrl, shift);
        return;
    }
    if (app->drag != DRAG_NONE && sym != XKB_KEY_Escape)
        return;

    if (app->show_help) {
        if (sym == XKB_KEY_Escape || sym == XKB_KEY_question ||
            sym == XKB_KEY_F1) {
            app->show_help = false;
            request_redraw(app);
        }
        return;
    }

    bool handled = true;
    bool local_damage = false;
    switch (sym) {
    case XKB_KEY_Escape:
        if (app->drag != DRAG_NONE || app->drawing_shape)
            cancel_drag(app);
        else
            app->running = false;
        break;
    case XKB_KEY_Return:
    case XKB_KEY_KP_Enter:
        finish_with_export(app, true);
        break;
    case XKB_KEY_z:
        if (ctrl) {
            if (shift)
                shapes_redo(&app->shapes);
            else
                shapes_undo(&app->shapes);
            damage_shapes(app);
            local_damage = true;
        } else {
            handled = false;
        }
        break;
    case XKB_KEY_y:
        if (ctrl) {
            shapes_redo(&app->shapes);
            damage_shapes(app);
            local_damage = true;
        } else
            handled = false;
        break;
    case XKB_KEY_c:
        if (ctrl) {
            if (!app->has_selection)
                select_all(app);
            finish_with_export(app, true);
        } else {
            app->color_index =
                (app->color_index + (shift ? -1 : 1) + NS_PALETTE_COUNT) %
                NS_PALETTE_COUNT;
            request_damage(app, toolbar_bounds(app));
            local_damage = true;
        }
        break;
    case XKB_KEY_s:
        if (ctrl) {
            if (!app->has_selection)
                select_all(app);
            finish_with_export(app, false);
        } else {
            handled = false;
        }
        break;
    case XKB_KEY_a:
        if (ctrl)
            select_all(app);
        else
            app->tool = TOOL_ARROW;
        break;
    case XKB_KEY_v:
        app->tool = TOOL_SELECT;
        break;
    case XKB_KEY_r:
        app->tool = TOOL_RECT;
        break;
    case XKB_KEY_l:
        app->tool = TOOL_LINE;
        break;
    case XKB_KEY_t:
        app->tool = TOOL_TEXT;
        break;
    case XKB_KEY_f:
        app->tool = TOOL_RECT_FILL;
        break;
    case XKB_KEY_h:
        app->tool = TOOL_HIGHLIGHT;
        break;
    case XKB_KEY_b:
        app->tool = TOOL_BLUR;
        break;
    case XKB_KEY_e:
        if (shapes_delete_last(&app->shapes)) {
            damage_shapes(app);
            local_damage = true;
        }
        break;
    case XKB_KEY_Tab:
        app->tool = (Tool)(((int)app->tool + (shift ? -1 : 1) + TOOL_COUNT) %
                           TOOL_COUNT);
        break;
    case XKB_KEY_question:
    case XKB_KEY_F1:
        app->show_help = true;
        break;
    case XKB_KEY_1:
        app->tool = TOOL_SELECT;
        break;
    case XKB_KEY_2:
        app->tool = TOOL_RECT;
        break;
    case XKB_KEY_3:
        app->tool = TOOL_LINE;
        break;
    case XKB_KEY_4:
        app->tool = TOOL_ARROW;
        break;
    case XKB_KEY_5:
        app->tool = TOOL_TEXT;
        break;
    case XKB_KEY_6:
        app->tool = TOOL_RECT_FILL;
        break;
    case XKB_KEY_7:
        app->tool = TOOL_HIGHLIGHT;
        break;
    case XKB_KEY_8:
        app->tool = TOOL_BLUR;
        break;
    case XKB_KEY_BackSpace:
    case XKB_KEY_Delete:
        if (shapes_delete_last(&app->shapes)) {
            damage_shapes(app);
            local_damage = true;
        }
        break;
    case XKB_KEY_Left:
        nudge_selection(app, shift ? -10 : -1, 0);
        break;
    case XKB_KEY_Right:
        nudge_selection(app, shift ? 10 : 1, 0);
        break;
    case XKB_KEY_Up:
        nudge_selection(app, 0, shift ? -10 : -1);
        break;
    case XKB_KEY_Down:
        nudge_selection(app, 0, shift ? 10 : 1);
        break;
    case XKB_KEY_bracketleft:
        if (app->tool == TOOL_TEXT)
            app->font_size = clampd(app->font_size - 2, 8, 72);
        else
            app->line_width = clampd(app->line_width - 1, 1, 12);
        if (app->has_selection) {
            request_damage(app, selection_damage_rect(app, app->selection));
            local_damage = true;
        }
        break;
    case XKB_KEY_bracketright:
        if (app->tool == TOOL_TEXT)
            app->font_size = clampd(app->font_size + 2, 8, 72);
        else
            app->line_width = clampd(app->line_width + 1, 1, 12);
        if (app->has_selection) {
            request_damage(app, selection_damage_rect(app, app->selection));
            local_damage = true;
        }
        break;
    default:
        handled = false;
        break;
    }

    if (handled && app->tool != TOOL_SELECT)
        app->drawing_shape = false;
    if (handled && !local_damage)
        request_redraw(app);
}

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard,
                            uint32_t format, int fd, uint32_t size) {
    (void)keyboard;
    App *app = data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }
    char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map != MAP_FAILED) {
        struct xkb_keymap *keymap = xkb_keymap_new_from_string(
            app->xkb_context, map, XKB_KEYMAP_FORMAT_TEXT_V1,
            XKB_KEYMAP_COMPILE_NO_FLAGS);
        munmap(map, size);
        if (keymap) {
            if (app->xkb_state)
                xkb_state_unref(app->xkb_state);
            if (app->xkb_keymap)
                xkb_keymap_unref(app->xkb_keymap);
            app->xkb_keymap = keymap;
            app->xkb_state = xkb_state_new(keymap);
        }
    }
    close(fd);
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface,
                           struct wl_array *keys) {
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)surface;
    (void)keys;
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard,
                           uint32_t serial, struct wl_surface *surface) {
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)surface;
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard,
                         uint32_t serial, uint32_t time, uint32_t key,
                         uint32_t state) {
    (void)keyboard;
    (void)serial;
    (void)time;
    App *app = data;
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !app->xkb_state)
        return;
    xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, key + 8);
    bool ctrl = xkb_state_mod_name_is_active(
        app->xkb_state, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE);
    bool shift = xkb_state_mod_name_is_active(
        app->xkb_state, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE);
    log_msg(app, "key sym=0x%x ctrl=%d shift=%d", (unsigned)sym, ctrl, shift);
    handle_key(app, sym, ctrl, shift);
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard,
                               uint32_t serial, uint32_t depressed,
                               uint32_t latched, uint32_t locked,
                               uint32_t group) {
    (void)keyboard;
    (void)serial;
    App *app = data;
    if (app->xkb_state)
        xkb_state_update_mask(app->xkb_state, depressed, latched, locked, 0, 0,
                              group);
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
                                 int32_t rate, int32_t delay) {
    (void)data;
    (void)keyboard;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

/* ------------------------------------------------------------------ */
/* Seat                                                                */
/* ------------------------------------------------------------------ */

static void seat_capabilities(void *data, struct wl_seat *seat,
                              uint32_t capabilities) {
    App *app = data;
    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
        app->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(app->pointer, &pointer_listener, app);
        if (!app->cursor_surface)
            app->cursor_surface = wl_compositor_create_surface(app->compositor);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
        if (wl_proxy_get_version((struct wl_proxy *)app->pointer) >= 3)
            wl_pointer_release(app->pointer);
        else
            wl_pointer_destroy(app->pointer);
        app->pointer = NULL;
    }
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
        app->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
    } else if (!(capabilities & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
        if (wl_proxy_get_version((struct wl_proxy *)app->keyboard) >= 3)
            wl_keyboard_release(app->keyboard);
        else
            wl_keyboard_destroy(app->keyboard);
        app->keyboard = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* ------------------------------------------------------------------ */
/* Superficie layer-shell                                              */
/* ------------------------------------------------------------------ */

static void layer_configure(void *data, struct zwlr_layer_surface_v1 *layer_surface,
                            uint32_t serial, uint32_t width, uint32_t height) {
    App *app = data;
    Overlay *o = &app->overlay;
    zwlr_layer_surface_v1_ack_configure(layer_surface, serial);

    if (width == 0)
        width = o->width > 0 ? o->width : 1;
    if (height == 0)
        height = o->height > 0 ? o->height : 1;
    if (width == 0 || height == 0)
        return;

    if (!o->configured || o->width != width || o->height != height ||
        o->buffer_count == 0) {
        o->width = width;
        o->height = height;
        int scale = app->output && app->output->scale > 0 ? app->output->scale : 1;
        o->buffer_scale = scale;
        wl_surface_set_buffer_scale(o->surface, scale);
        for (int i = 0; i < o->buffer_count; i++)
            shm_buffer_fini(&o->buffers[i]);
        o->buffer_count = 0;
        o->last_buffer = NULL;
        for (int i = 0; i < NS_MAX_BUFFERS; i++) {
            int bw = (int)width * scale;
            int bh = (int)height * scale;
            if (!shm_buffer_init(app, &o->buffers[i], bw, bh, bw * 4,
                                 WL_SHM_FORMAT_XRGB8888, true))
                break;
            o->buffer_count++;
        }
        struct wl_region *region = wl_compositor_create_region(app->compositor);
        if (region) {
            wl_region_add(region, 0, 0, (int32_t)width, (int32_t)height);
            wl_surface_set_opaque_region(o->surface, region);
            wl_region_destroy(region);
        }
    }

    o->configured = true;
    log_msg(app, "layer configured: %ux%u (scale %d)", width, height,
            o->buffer_scale);

    if (app->smoke_test && !app->has_selection) {
        app->has_selection = true;
        app->selection = (RectD){width * 0.18, height * 0.22, width * 0.64,
                                 height * 0.56};
        double sx = app->selection.x, sy = app->selection.y;
        double sw = app->selection.w, sh = app->selection.h;
        Shape rect = {.type = SHAPE_RECT, .x0 = sx + 24, .y0 = sy + 24,
                      .x1 = sx + sw - 24, .y1 = sy + sh - 24,
                      .color = palette_color(0), .width = 3.0};
        Shape line = {.type = SHAPE_LINE, .x0 = sx + 24, .y0 = sy + sh - 30,
                      .x1 = sx + sw - 24, .y1 = sy + 30,
                      .color = palette_color(3), .width = 3.0};
        Shape arrow = {.type = SHAPE_ARROW, .x0 = sx + 30, .y0 = sy + sh * 0.52,
                       .x1 = sx + sw * 0.55, .y1 = sy + sh * 0.24,
                       .color = palette_color(2), .width = 3.0};
        Shape text = {.type = SHAPE_TEXT, .x0 = sx + 30, .y0 = sy + sh * 0.42,
                      .color = palette_color(5), .font_size = 22,
                      .text = "Niri Shot"};
        Shape fill = {.type = SHAPE_RECT_FILL, .x0 = sx + sw * 0.55,
                      .y0 = sy + sh - 70, .x1 = sx + sw - 30, .y1 = sy + sh - 40,
                      .color = palette_color(1), .width = 2.0};
        Shape high = {.type = SHAPE_HIGHLIGHT, .x0 = sx + 24,
                      .y0 = sy + sh * 0.64, .x1 = sx + sw * 0.62,
                      .y1 = sy + sh * 0.72, .color = palette_color(2),
                      .width = 2.0};
        Shape blur = {.type = SHAPE_BLUR, .x0 = sx + sw * 0.62,
                      .y0 = sy + 30, .x1 = sx + sw - 30, .y1 = sy + 80,
                      .color = palette_color(5), .width = 2.0};
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &rect);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &line);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &arrow);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &text);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &fill);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &high);
        shapes_begin_action(&app->shapes);
        shapes_add(&app->shapes, &blur);
        shapes_undo(&app->shapes);
        shapes_redo(&app->shapes);
    }

    app->dirty = true;
}

static void layer_closed(void *data, struct zwlr_layer_surface_v1 *layer_surface) {
    (void)layer_surface;
    App *app = data;
    app->overlay.closed = true;
    app->running = false;
}

static const struct zwlr_layer_surface_v1_listener layer_listener = {
    .configure = layer_configure,
    .closed = layer_closed,
};

/* ------------------------------------------------------------------ */
/* Instancia única                                                     */
/* ------------------------------------------------------------------ */

static bool acquire_lock(App *app) {
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    char path[4096];
    snprintf(path, sizeof path, "%s/niri-shot.lock", runtime ? runtime : "/tmp");
    int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0)
        return true;
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        close(fd);
        return false;
    }
    app->lock_fd = fd;
    return true;
}

/* ------------------------------------------------------------------ */
/* Limpieza                                                            */
/* ------------------------------------------------------------------ */

static void cleanup(App *app) {
    Overlay *o = &app->overlay;

    for (int i = 0; i < o->buffer_count; i++)
        shm_buffer_fini(&o->buffers[i]);
    o->buffer_count = 0;
    if (o->shot)
        cairo_surface_destroy(o->shot);
    if (o->layer_surface)
        zwlr_layer_surface_v1_destroy(o->layer_surface);
    if (o->surface)
        wl_surface_destroy(o->surface);
    if (app->cursor_surface)
        wl_surface_destroy(app->cursor_surface);
    if (app->cursor_theme)
        wl_cursor_theme_destroy(app->cursor_theme);
    if (app->pointer) {
        if (wl_proxy_get_version((struct wl_proxy *)app->pointer) >= 3)
            wl_pointer_release(app->pointer);
        else
            wl_pointer_destroy(app->pointer);
    }
    if (app->keyboard) {
        if (wl_proxy_get_version((struct wl_proxy *)app->keyboard) >= 3)
            wl_keyboard_release(app->keyboard);
        else
            wl_keyboard_destroy(app->keyboard);
    }
    if (app->seat) {
        if (wl_proxy_get_version((struct wl_proxy *)app->seat) >= 5)
            wl_seat_release(app->seat);
        else
            wl_seat_destroy(app->seat);
    }
    for (int i = 0; i < app->output_count; i++) {
        OutputInfo *out = &app->outputs[i];
        if (!out->wl_output)
            continue;
        if (out->version >= 3)
            wl_output_release(out->wl_output);
        else
            wl_output_destroy(out->wl_output);
    }
    free(app->outputs);
    if (app->layer_shell)
        zwlr_layer_shell_v1_destroy(app->layer_shell);
    if (app->screencopy)
        zwlr_screencopy_manager_v1_destroy(app->screencopy);
    if (app->registry)
        wl_registry_destroy(app->registry);
    if (app->xkb_state)
        xkb_state_unref(app->xkb_state);
    if (app->xkb_keymap)
        xkb_keymap_unref(app->xkb_keymap);
    if (app->compose_state)
        xkb_compose_state_unref(app->compose_state);
    if (app->compose_table)
        xkb_compose_table_unref(app->compose_table);
    if (app->xkb_context)
        xkb_context_unref(app->xkb_context);
    shapes_free(&app->shapes);
    shapes_render_cache_free();
    if (app->lock_fd >= 0)
        close(app->lock_fd);
    if (app->display)
        wl_display_disconnect(app->display);
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static int dispatch_events(App *app, int timeout_ms) {
    struct wl_display *display = app->display;
    while (wl_display_prepare_read(display) != 0) {
        if (wl_display_dispatch_pending(display) < 0)
            return -1;
    }
    if (wl_display_flush(display) < 0 && errno != EAGAIN) {
        wl_display_cancel_read(display);
        return -1;
    }
    struct pollfd pfd = {.fd = wl_display_get_fd(display), .events = POLLIN};
    int ret = poll(&pfd, 1, timeout_ms);
    if (ret < 0) {
        wl_display_cancel_read(display);
        return errno == EINTR ? 0 : -1;
    }
    if (ret == 0) {
        wl_display_cancel_read(display);
        return 0;
    }
    if (pfd.revents & POLLIN) {
        if (wl_display_read_events(display) < 0)
            return -1;
        if (wl_display_dispatch_pending(display) < 0)
            return -1;
    } else {
        wl_display_cancel_read(display);
        return -1;
    }
    return 0;
}

static long elapsed_ms(const struct timespec *start) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (now.tv_sec - start->tv_sec) * 1000L +
           (now.tv_nsec - start->tv_nsec) / 1000000L;
}

static void usage(const char *argv0) {
    printf("niri-shot - native screenshot tool for Niri\n\n"
           "Usage: %s [options]\n\n"
           "Options:\n"
           "  --output NAME          Capture that output (focused one by default)\n"
           "  --output-dir DIR       Directory to save screenshots\n"
           "  --no-copy              Do not copy to the clipboard\n"
           "  --no-notify            Do not show a notification when saving\n"
           "  --capture-test FILE    Capture the whole output to FILE and exit\n"
           "  --smoke-test           Open the overlay, draw a sample and exit\n"
           "  --verbose              Debug messages\n"
           "  -h, --help             Show this help\n"
           "  -V, --version          Version\n",
           argv0);
}

int main(int argc, char **argv) {
    App *app = &g_app;
    setlocale(LC_ALL, "");
    memset(app, 0, sizeof *app);
    app->lock_fd = -1;
    app->tool = TOOL_SELECT;
    app->line_width = 3;
    app->font_size = 20;
    app->color_index = 0;
    app->hover_item = -1;
    app->resize_handle = -1;
    app->running = true;
    app->grab_keyboard = true;
    shapes_init(&app->shapes);

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--smoke-test")) {
            app->smoke_test = true;
        } else if (!strcmp(argv[i], "--capture-test") && i + 1 < argc) {
            app->capture_test = true;
            app->capture_test_path = argv[++i];
        } else if (!strcmp(argv[i], "--output-dir") && i + 1 < argc) {
            app->output_dir = argv[++i];
        } else if (!strcmp(argv[i], "--output") && i + 1 < argc) {
            app->output_name = argv[++i];
        } else if (!strcmp(argv[i], "--no-copy") ||
                   !strcmp(argv[i], "--no-clipboard")) {
            app->no_clipboard = true;
        } else if (!strcmp(argv[i], "--no-notify")) {
            app->no_notify = true;
        } else if (!strcmp(argv[i], "--verbose")) {
            app->verbose = true;
        } else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            usage(argv[0]);
            return 0;
        } else if (!strcmp(argv[i], "-V") || !strcmp(argv[i], "--version")) {
            printf("niri-shot 2.0\n");
            return 0;
        } else {
            fprintf(stderr, "niri-shot: unknown option: %s\n", argv[i]);
            usage(argv[0]);
            return 2;
        }
    }
    if (app->smoke_test) {
        app->grab_keyboard = false;
        app->no_clipboard = true;
        app->no_notify = true;
    }

    install_signals();

    if (!acquire_lock(app)) {
        fprintf(stderr, "niri-shot: another instance is already running\n");
        return 0;
    }

    app->display = wl_display_connect(NULL);
    if (!app->display) {
        fprintf(stderr, "niri-shot: could not connect to Wayland\n");
        cleanup(app);
        return 1;
    }

    app->xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    app->registry = wl_display_get_registry(app->display);
    wl_registry_add_listener(app->registry, &registry_listener, app);
    wl_display_roundtrip(app->display);
    if (app->seat)
        wl_seat_add_listener(app->seat, &seat_listener, app);
    wl_display_roundtrip(app->display);
    wl_display_roundtrip(app->display);

    if (!app->compositor || !app->shm || !app->layer_shell || !app->screencopy ||
        !app->seat) {
        fprintf(stderr,
                "niri-shot: missing Wayland globals (compositor, shm, seat, "
                "layer-shell or screencopy)\n");
        cleanup(app);
        return 1;
    }

    app->output = choose_output(app);
    if (!app->output) {
        fprintf(stderr, "niri-shot: no output available\n");
        cleanup(app);
        return 1;
    }
    log_msg(app, "output: %s (%dx%d scale %d)", app->output->name,
            app->output->mode_w, app->output->mode_h, app->output->scale);

    app->cursor_theme = wl_cursor_theme_load(
        NULL, 24 * (app->output->scale > 1 ? app->output->scale : 1), app->shm);

    if (!capture_output(app, app->output, &app->overlay.shot)) {
        cleanup(app);
        return 1;
    }
    app->overlay.shot_width = cairo_image_surface_get_width(app->overlay.shot);
    app->overlay.shot_height = cairo_image_surface_get_height(app->overlay.shot);
    log_msg(app, "screenshot: %dx%d", app->overlay.shot_width,
            app->overlay.shot_height);

    if (app->capture_test) {
        cairo_status_t st = cairo_surface_write_to_png(app->overlay.shot,
                                                      app->capture_test_path);
        int rc = st == CAIRO_STATUS_SUCCESS ? 0 : 1;
        if (rc)
            fprintf(stderr, "niri-shot: could not write %s\n",
                    app->capture_test_path);
        cleanup(app);
        return rc;
    }

    Overlay *o = &app->overlay;
    o->surface = wl_compositor_create_surface(app->compositor);
    o->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        app->layer_shell, o->surface, app->output->wl_output,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "niri-shot");
    if (!o->surface || !o->layer_surface) {
        fprintf(stderr, "niri-shot: could not create the overlay surface\n");
        cleanup(app);
        return 1;
    }
    zwlr_layer_surface_v1_add_listener(o->layer_surface, &layer_listener, app);
    zwlr_layer_surface_v1_set_anchor(
        o->layer_surface, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                             ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(o->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        o->layer_surface,
        app->grab_keyboard
            ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
            : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(o->surface);

    struct timespec started;
    clock_gettime(CLOCK_MONOTONIC, &started);

    while (app->running) {
        if (app->dirty)
            render_overlay(app);
        if (!app->running)
            break;
        int timeout = -1;
        if (app->smoke_test) {
            long elapsed = elapsed_ms(&started);
            if (elapsed >= 2000)
                break;
            timeout = (int)(2000 - elapsed);
        }
        if (dispatch_events(app, timeout) < 0)
            break;
    }

    if (app->smoke_test) {
        char *path = NULL;
        if (o->configured && save_capture(app, false, false, &path))
            printf("SMOKE: %s\n", path);
        else
            fprintf(stderr, "SMOKE: could not save the screenshot\n");
        free(path);
    }

    cleanup(app);
    return 0;
}
