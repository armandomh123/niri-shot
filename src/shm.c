#include "app.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

int create_anonymous_file(const char *name, size_t size) {
    int fd = (int)syscall(SYS_memfd_create, name, MFD_CLOEXEC);
    if (fd < 0) {
        char template_name[128];
        snprintf(template_name, sizeof template_name, "/%s-%d", name, (int)getpid());
        fd = shm_open(template_name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0)
            shm_unlink(template_name);
    }
    if (fd < 0)
        return -1;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void buffer_release(void *data, struct wl_buffer *wl_buffer) {
    (void)wl_buffer;
    ShmBuffer *buf = data;
    buf->busy = false;
    if (buf->app && buf->app->pending_frame) {
        buf->app->pending_frame = false;
        buf->app->dirty = true;
    }
}

static const struct wl_buffer_listener buffer_listener = {
    .release = buffer_release,
};

bool shm_buffer_init(App *app, ShmBuffer *buf, int width, int height, int stride,
                     uint32_t format, bool create_surface) {
    memset(buf, 0, sizeof *buf);
    buf->app = app;
    buf->width = width;
    buf->height = height;
    buf->stride = stride;
    buf->size = (size_t)stride * (size_t)height;
    if (width <= 0 || height <= 0 || stride < width * 4)
        return false;

    int fd = create_anonymous_file("niri-shot", buf->size);
    if (fd < 0)
        return false;

    buf->data = mmap(NULL, buf->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (buf->data == MAP_FAILED) {
        buf->data = NULL;
        close(fd);
        return false;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int)buf->size);
    buf->wl_buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);

    if (!buf->wl_buffer) {
        munmap(buf->data, buf->size);
        buf->data = NULL;
        return false;
    }

    wl_buffer_add_listener(buf->wl_buffer, &buffer_listener, buf);

    if (create_surface) {
        /* El overlay es opaco: XRGB8888 se corresponde con RGB24 y evita
         * mezclar un canal alpha que no tiene significado. */
        cairo_format_t cformat = format == WL_SHM_FORMAT_XRGB8888
                                     ? CAIRO_FORMAT_RGB24
                                     : CAIRO_FORMAT_ARGB32;
        buf->surface = cairo_image_surface_create_for_data(
            buf->data, cformat, width, height, stride);
        if (cairo_surface_status(buf->surface) != CAIRO_STATUS_SUCCESS) {
            cairo_surface_destroy(buf->surface);
            buf->surface = NULL;
            shm_buffer_fini(buf);
            return false;
        }
    }
    return true;
}

void shm_buffer_fini(ShmBuffer *buf) {
    if (buf->surface) {
        cairo_surface_destroy(buf->surface);
        buf->surface = NULL;
    }
    if (buf->wl_buffer) {
        wl_buffer_destroy(buf->wl_buffer);
        buf->wl_buffer = NULL;
    }
    if (buf->data) {
        munmap(buf->data, buf->size);
        buf->data = NULL;
    }
    buf->busy = false;
}
