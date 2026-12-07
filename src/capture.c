#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    App *app;
    struct zwlr_screencopy_frame_v1 *frame;
    ShmBuffer buffer;
    bool have_buffer;
    bool ready;
    bool failed;
    bool y_invert;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
} Capture;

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

bool capture_output(App *app, OutputInfo *out, cairo_surface_t **result) {
    *result = NULL;
    if (!app->screencopy) {
        fprintf(stderr, "niri-shot: el compositor no ofrece wlr-screencopy\n");
        return false;
    }

    Capture cap;
    memset(&cap, 0, sizeof cap);
    cap.app = app;
    cap.format = 0xffffffffu;

    cap.frame = zwlr_screencopy_manager_v1_capture_output(app->screencopy, 0,
                                                          out->wl_output);
    if (!cap.frame) {
        fprintf(stderr, "niri-shot: no se pudo crear el frame de captura\n");
        return false;
    }
    zwlr_screencopy_frame_v1_add_listener(cap.frame, &frame_listener, &cap);

    while (!cap.ready && !cap.failed) {
        if (wl_display_dispatch(app->display) < 0) {
            cap.failed = true;
            break;
        }
        if (!cap.have_buffer && cap.stride > 0 && cap.width > 0 && cap.height > 0) {
            if (!shm_buffer_init(app, &cap.buffer, (int)cap.width, (int)cap.height,
                                 (int)cap.stride, cap.format, false)) {
                fprintf(stderr, "niri-shot: no se pudo crear el buffer de captura\n");
                cap.failed = true;
                break;
            }
            cap.have_buffer = true;
            zwlr_screencopy_frame_v1_copy(cap.frame, cap.buffer.wl_buffer);
        }
    }

    bool ok = cap.ready && !cap.failed && cap.have_buffer;
    if (ok) {
        cairo_surface_t *surface = cairo_image_surface_create(
            CAIRO_FORMAT_ARGB32, (int)cap.width, (int)cap.height);
        if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(surface);
            ok = false;
        } else {
            unsigned char *dst = cairo_image_surface_get_data(surface);
            int dst_stride = cairo_image_surface_get_stride(surface);
            for (uint32_t y = 0; y < cap.height; y++) {
                uint32_t src_y = cap.y_invert ? (cap.height - 1 - y) : y;
                const uint32_t *src = (const uint32_t *)(cap.buffer.data +
                                                        (size_t)src_y * cap.stride);
                uint32_t *row = (uint32_t *)(dst + (size_t)y * dst_stride);
                for (uint32_t x = 0; x < cap.width; x++)
                    row[x] = convert_pixel(src[x], cap.format);
            }
            cairo_surface_mark_dirty(surface);
            *result = surface;
        }
    } else {
        fprintf(stderr, "niri-shot: la captura de pantalla falló\n");
    }

    if (cap.have_buffer)
        shm_buffer_fini(&cap.buffer);
    zwlr_screencopy_frame_v1_destroy(cap.frame);
    return ok;
}
