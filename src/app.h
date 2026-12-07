#ifndef NIRI_SHOT_APP_H
#define NIRI_SHOT_APP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <cairo/cairo.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-screencopy-unstable-v1-client-protocol.h"

#define NS_PALETTE_COUNT 6
#define NS_MAX_BUFFERS 3

typedef struct {
    double x, y, w, h;
} RectD;

typedef enum {
    TOOL_SELECT = 0,
    TOOL_RECT,
    TOOL_LINE,
    TOOL_ARROW,
    TOOL_TEXT,
    TOOL_RECT_FILL,
    TOOL_HIGHLIGHT,
    TOOL_BLUR,
    TOOL_COUNT
} Tool;

typedef enum {
    SHAPE_RECT,
    SHAPE_LINE,
    SHAPE_ARROW,
    SHAPE_TEXT,
    SHAPE_RECT_FILL,
    SHAPE_HIGHLIGHT,
    SHAPE_BLUR
} ShapeType;

typedef struct {
    ShapeType type;
    double x0, y0, x1, y1; /* coordenadas locales a la selección */
    uint32_t color;       /* 0xAARRGGBB */
    double width;
    double font_size;
    char text[256];
} Shape;

typedef struct {
    Shape *items;
    int count;
} ShapeSnapshot;

typedef struct {
    Shape *items;
    int count, cap;
    ShapeSnapshot *undo;
    int undo_count, undo_cap;
    ShapeSnapshot *redo;
    int redo_count, redo_cap;
} ShapeStore;

typedef struct App App;

/* Origen de la captura para las anotaciones que muestrean la imagen
 * (por ejemplo el desenfoque): píxel = (coordenada local + offset) * escala. */
typedef struct {
    cairo_surface_t *surface;
    double scale_x, scale_y;
    double off_x, off_y;
} ShapeSource;

typedef struct {
    App *app;
    struct wl_buffer *wl_buffer;
    unsigned char *data;
    size_t size;
    int width, height, stride;
    bool busy;
    bool valid; /* alguna vez se pintó completo: seguro para daño parcial */
    cairo_surface_t *surface;
} ShmBuffer;

typedef struct {
    struct wl_output *wl_output;
    uint32_t global_name;
    uint32_t version;
    char name[64];
    char description[128];
    int x, y;
    int phys_w, phys_h;
    int mode_w, mode_h;
    int scale;
    int transform;
    bool done;
    bool removed;
} OutputInfo;

typedef struct {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    uint32_t width, height; /* lógicos */
    int buffer_scale;
    bool configured;
    bool closed;
    ShmBuffer buffers[NS_MAX_BUFFERS];
    int buffer_count;
    ShmBuffer *last_buffer; /* último buffer commiteado (contenido vigente) */
    cairo_surface_t *shot;
    int shot_width, shot_height;
} Overlay;

typedef enum {
    DRAG_NONE = 0,
    DRAG_NEW,
    DRAG_MOVE,
    DRAG_RESIZE,
    DRAG_SHAPE
} DragMode;

struct App {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct zwlr_screencopy_manager_v1 *screencopy;

    struct wl_cursor_theme *cursor_theme;
    struct wl_surface *cursor_surface;
    const char *cursor_name;

    OutputInfo *outputs;
    int output_count, output_cap;
    OutputInfo *output;

    Overlay overlay;

    struct xkb_context *xkb_context;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    struct xkb_compose_table *compose_table;
    struct xkb_compose_state *compose_state;

    double pointer_x, pointer_y;
    bool pointer_inside;
    uint32_t pointer_enter_serial;
    uint32_t last_button_serial;
    bool button_down;
    int hover_item;

    Tool tool;
    int color_index;
    double line_width;
    double font_size;
    bool has_selection;
    RectD selection;
    DragMode drag;
    uint32_t drag_button;
    int resize_handle;
    double drag_start_x, drag_start_y;
    RectD drag_origin;
    bool drag_restore;

    bool editing_text;
    char text_buffer[256];
    size_t text_len;
    double text_x, text_y;

    bool drawing_shape;
    Shape preview_shape;

    ShapeStore shapes;

    bool show_help;
    bool dirty;
    bool pending_frame;
    bool running;
    bool grab_keyboard;

    /* Región pendiente de repintar, en coordenadas lógicas. Si
     * damage_full está activo se repinta todo el overlay. */
    RectD damage;
    bool damage_full;

    bool smoke_test;
    bool capture_test;
    const char *capture_test_path;
    const char *output_dir;
    const char *output_name;
    bool no_clipboard;
    bool no_notify;
    bool verbose;

    int lock_fd;
};

/* shm.c */
int create_anonymous_file(const char *name, size_t size);
bool shm_buffer_init(App *app, ShmBuffer *buf, int width, int height, int stride,
                     uint32_t format, bool create_surface);
void shm_buffer_fini(ShmBuffer *buf);

/* capture.c */
bool capture_output(App *app, OutputInfo *out, cairo_surface_t **result);

/* shapes.c */
void shapes_init(ShapeStore *s);
void shapes_free(ShapeStore *s);
void shapes_begin_action(ShapeStore *s);
void shapes_add(ShapeStore *s, const Shape *shape);
bool shapes_undo(ShapeStore *s);
bool shapes_redo(ShapeStore *s);
bool shapes_delete_last(ShapeStore *s);
void shape_render(cairo_t *cr, const Shape *s, double ox, double oy, double alpha,
                  const ShapeSource *src);
void shapes_render_cache_free(void);

/* render.c */
void render_overlay(App *app);
int toolbar_hit(App *app, double x, double y);
bool toolbar_click(App *app, double x, double y);
RectD toolbar_bounds(App *app);
RectD selection_pill_bounds(App *app, RectD selection);
const char *tool_name(Tool t);
uint32_t palette_color(int index);

/* save.c */
bool save_capture(App *app, bool copy_clipboard, bool notify, char **path_out);

/* main.c */
void request_redraw(App *app);
void request_damage(App *app, RectD rect);
void update_cursor(App *app);
void finish_with_export(App *app, bool copy);

#endif
