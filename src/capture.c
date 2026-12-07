#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* El buffer de captura se queda vivo mientras viva la superficie cairo que
 * apunta a sus píxeles; este dueño lo libera al destruirla. */
typedef struct {
    ShmBuffer buf;
} ShotOwner;

typedef struct {
    App *app;
    struct zwlr_screencopy_frame_v1 *frame;
    ShmBuffer *buffer;
    ShotOwner *owner;
    bool have_buffer;
    bool ready;
    bool failed;
    bool y_invert;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} Capture;

static const cairo_user_data_key_t shot_owner_key;

static void shot_owner_destroy(void *data) {
    ShotOwner *owner = data;
    shm_buffer_fini(&owner->buf);
    free(owner);
}

static void frame_buffer(void *data, struct zwlr_screencopy_frame_v1 *frame,
                         uint32_t format, uint32_t width, uint32_t height,
                         uint32_t stride) {
    (void)frame;
    Capture *cap = data;
    cap->format = format;
    cap->width = width;
    cap->height = height;
    cap->stride = stride;
}

static void frame_flags(void *data, struct zwlr_screencopy_frame_v1 *frame,
                        uint32_t flags) {
    (void)frame;
    Capture *cap = data;
    cap->y_invert = (flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
}

static void frame_ready(void *data, struct zwlr_screencopy_frame_v1 *frame,
                        uint32_t tv_sec_hi, uint32_t tv_sec_lo,
                        uint32_t tv_nsec) {
    (void)frame;
    (void)tv_sec_hi;
    (void)tv_sec_lo;
    (void)tv_nsec;
    Capture *cap = data;
    cap->ready = true;
}

static void frame_failed(void *data, struct zwlr_screencopy_frame_v1 *frame) {
    (void)frame;
    Capture *cap = data;
    cap->failed = true;
}

static const struct zwlr_screencopy_frame_v1_listener frame_listener = {
    .buffer = frame_buffer,
    .flags = frame_flags,
    .ready = frame_ready,
    .failed = frame_failed,
};

static uint32_t convert_pixel(uint32_t pixel, uint32_t format) {
    switch (format) {
    case WL_SHM_FORMAT_ARGB8888:
        return pixel;
    case WL_SHM_FORMAT_XRGB8888:
        return pixel | 0xff000000u;
    case WL_SHM_FORMAT_ABGR8888:
        return (pixel & 0xff00ff00u) | ((pixel & 0x000000ffu) << 16) |
               ((pixel >> 16) & 0x000000ffu);
    case WL_SHM_FORMAT_XBGR8888:
        return ((pixel & 0xff00ff00u) | ((pixel & 0x000000ffu) << 16) |
                ((pixel >> 16) & 0x000000ffu)) | 0xff000000u;
    default:
        return pixel | 0xff000000u;
    }
}

/* Intercambia los canales R y B in situ. */
static void swap_red_blue(uint32_t *pix, uint32_t width, uint32_t height,
                          int pitch) {
    for (uint32_t y = 0; y < height; y++) {
        uint32_t *row = pix + (size_t)y * pitch;
        for (uint32_t x = 0; x < width; x++) {
            uint32_t p = row[x];
            row[x] = (p & 0xff00ff00u) | ((p & 0x000000ffu) << 16) |
                     ((p >> 16) & 0x000000ffu);
        }
    }
}

/* Invierte el orden de las filas in situ (el compositor puede entregar la
 * imagen al revés). No toca nada si no puede reservar la fila temporal. */
static bool flip_rows(unsigned char *data, uint32_t height, uint32_t stride) {
    unsigned char *tmp = malloc(stride);
    if (!tmp)
        return false;
    for (uint32_t y = 0; y < height / 2; y++) {
        unsigned char *a = data + (size_t)y * stride;
        unsigned char *b = data + (size_t)(height - 1 - y) * stride;
        memcpy(tmp, a, stride);
        memcpy(a, b, stride);
        memcpy(b, tmp, stride);
    }
    free(tmp);
    return true;
}

/* Superficie cairo sobre el propio mmap de la captura: corrige in situ el
 * orden de canales y la orientación en vez de copiar 8 millones de píxeles.
 * Devuelve NULL si el formato no se puede usar sin copia. */
static cairo_surface_t *shot_surface_take(ShmBuffer *buf, uint32_t format,
                                         uint32_t width, uint32_t height,
                                         uint32_t stride, bool y_invert) {
    if (!buf->data || width == 0 || height == 0 || stride < width * 4)
        return NULL;
    switch (format) {
    case WL_SHM_FORMAT_ARGB8888:
    case WL_SHM_FORMAT_XRGB8888:
    case WL_SHM_FORMAT_ABGR8888:
    case WL_SHM_FORMAT_XBGR8888:
        break;
    default:
        return NULL;
    }

    /* RGB24: el canal alpha de la captura no tiene significado y así
     * ignorarlo sale gratis (la captura es siempre opaca). */
    cairo_surface_t *surface = cairo_image_surface_create_for_data(
        buf->data, CAIRO_FORMAT_RGB24, (int)width, (int)height, (int)stride);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }
    if (y_invert && !flip_rows(buf->data, height, stride)) {
        cairo_surface_destroy(surface);
        return NULL;
    }
    if (format == WL_SHM_FORMAT_ABGR8888 || format == WL_SHM_FORMAT_XBGR8888)
        swap_red_blue((uint32_t *)buf->data, width, height, (int)(stride / 4));
    cairo_surface_mark_dirty(surface);
    return surface;
}

/* Camino lento para formatos exóticos: copia a una superficie ARGB32
 * convirtiendo cada píxel. */
static cairo_surface_t *shot_surface_copy(const ShmBuffer *buf, uint32_t format,
                                         uint32_t width, uint32_t height,
                                         uint32_t stride, bool y_invert) {
    cairo_surface_t *surface =
        cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)width, (int)height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return NULL;
    }
    unsigned char *dst = cairo_image_surface_get_data(surface);
    int dst_stride = cairo_image_surface_get_stride(surface);
    for (uint32_t y = 0; y < height; y++) {
        uint32_t src_y = y_invert ? (height - 1 - y) : y;
        const uint32_t *src =
            (const uint32_t *)(buf->data + (size_t)src_y * stride);
        uint32_t *row = (uint32_t *)(dst + (size_t)y * dst_stride);
        for (uint32_t x = 0; x < width; x++)
            row[x] = convert_pixel(src[x], format);
    }
    cairo_surface_mark_dirty(surface);
    return surface;
}

bool capture_output(App *app, OutputInfo *out, cairo_surface_t **result) {
    *result = NULL;
    if (!app->screencopy) {
        fprintf(stderr, "niri-shot: the compositor does not offer wlr-screencopy\n");
        return false;
    }

    Capture cap;
    memset(&cap, 0, sizeof cap);
    cap.app = app;
    cap.format = 0xffffffffu;

    cap.frame = zwlr_screencopy_manager_v1_capture_output(app->screencopy, 0,
                                                          out->wl_output);
    if (!cap.frame) {
        fprintf(stderr, "niri-shot: could not create the capture frame\n");
        return false;
    }
    zwlr_screencopy_frame_v1_add_listener(cap.frame, &frame_listener, &cap);

    while (!cap.ready && !cap.failed) {
        if (wl_display_dispatch(app->display) < 0) {
            cap.failed = true;
            break;
        }
        if (!cap.have_buffer && cap.stride > 0 && cap.width > 0 && cap.height > 0) {
            cap.owner = calloc(1, sizeof *cap.owner);
            if (!cap.owner ||
                !shm_buffer_init(app, &cap.owner->buf, (int)cap.width,
                                 (int)cap.height, (int)cap.stride, cap.format,
                                 false)) {
                free(cap.owner);
                cap.owner = NULL;
                fprintf(stderr, "niri-shot: could not create the capture buffer\n");
                cap.failed = true;
                break;
            }
            cap.buffer = &cap.owner->buf;
            cap.have_buffer = true;
            zwlr_screencopy_frame_v1_copy(cap.frame, cap.buffer->wl_buffer);
        }
    }

    bool ok = cap.ready && !cap.failed && cap.have_buffer;
    if (ok) {
        cairo_surface_t *surface = shot_surface_take(
            cap.buffer, cap.format, cap.width, cap.height, cap.stride,
            cap.y_invert);
        if (!surface)
            surface = shot_surface_copy(cap.buffer, cap.format, cap.width,
                                        cap.height, cap.stride, cap.y_invert);
        if (surface) {
            cairo_status_t st = cairo_surface_set_user_data(
                surface, &shot_owner_key, cap.owner, shot_owner_destroy);
            if (st == CAIRO_STATUS_SUCCESS) {
                cap.owner = NULL; /* desde aquí la superficie es la dueña */
                *result = surface;
            } else {
                cairo_surface_destroy(surface);
                ok = false;
            }
        } else {
            ok = false;
        }
    }
    if (!ok)
        fprintf(stderr, "niri-shot: screenshot capture failed\n");

    /* Si la captura falló no se libera el buffer: el compositor puede
     * seguir leyéndolo y el proceso termina de todos modos. */
    zwlr_screencopy_frame_v1_destroy(cap.frame);
    return ok;
}
