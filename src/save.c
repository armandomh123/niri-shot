#include "app.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    unsigned char *data;
    size_t len;
    size_t cap;
} PngMemory;

static cairo_status_t png_write_cb(void *closure, const unsigned char *data,
                                   unsigned int length) {
    PngMemory *mem = closure;
    if (mem->len + length > mem->cap) {
        size_t cap = mem->cap ? mem->cap : 65536;
        while (cap < mem->len + length)
            cap *= 2;
        unsigned char *grown = realloc(mem->data, cap);
        if (!grown)
            return CAIRO_STATUS_WRITE_ERROR;
        mem->data = grown;
        mem->cap = cap;
    }
    memcpy(mem->data + mem->len, data, length);
    mem->len += length;
    return CAIRO_STATUS_SUCCESS;
}

static bool mkdir_p(const char *path) {
    char tmp[4096];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof tmp)
        return false;
    memcpy(tmp, path, len + 1);
    if (tmp[len - 1] == '/')
        tmp[len - 1] = '\0';
    for (char *p = tmp + (tmp[0] == '/' ? 1 : 0); *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) < 0 && errno != EEXIST)
                return false;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) < 0 && errno != EEXIST)
        return false;
    return true;
}

static bool write_file(const char *path, const unsigned char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = fwrite(data, 1, len, f) == len;
    if (fclose(f) != 0)
        ok = false;
    return ok;
}

static bool copy_png_to_clipboard(const unsigned char *data, size_t len) {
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
        close(fds[1]);
        if (dup2(fds[0], STDIN_FILENO) < 0)
            _exit(127);
        close(fds[0]);
        execlp("wl-copy", "wl-copy", "--type", "image/png", (char *)NULL);
        _exit(127);
    }
    close(fds[0]);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fds[1], data + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        off += (size_t)n;
    }
    close(fds[1]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
        ;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static void notify_saved(const char *path) {
    pid_t pid = fork();
    if (pid == 0) {
        execlp("notify-send", "notify-send", "-a", "Niri Shot", "-i",
               "accessories-screenshot", "Captura guardada", path,
               (char *)NULL);
        _exit(127);
    }
}

/* Resolve the XDG pictures directory, honoring the localized folder name
 * (e.g. ~/Imágenes on a Spanish system). Falls back to ~/Pictures. */
static void pictures_directory(char *out, size_t size) {
    const char *home = getenv("HOME");
    if (!home)
        home = "/tmp";

    const char *env = getenv("XDG_PICTURES_DIR");
    if (env && *env) {
        snprintf(out, size, "%s", env);
        return;
    }

    const char *config = getenv("XDG_CONFIG_HOME");
    char file[4096];
    if (config && *config)
        snprintf(file, sizeof file, "%s/user-dirs.dirs", config);
    else
        snprintf(file, sizeof file, "%s/.config/user-dirs.dirs", home);

    FILE *f = fopen(file, "r");
    if (f) {
        char line[4096];
        while (fgets(line, sizeof line, f)) {
            char *p = line;
            while (*p == ' ' || *p == '\t')
                p++;
            if (strncmp(p, "XDG_PICTURES_DIR=", 17) != 0)
                continue;
            p += 17;
            char *value = p;
            size_t len = strlen(value);
            while (len > 0 && (value[len - 1] == '\n' || value[len - 1] == '\r'))
                value[--len] = '\0';
            if (len >= 2 && (value[0] == '"' || value[0] == '\'') &&
                value[len - 1] == value[0]) {
                value[len - 1] = '\0';
                value++;
            }
            if (!*value)
                continue;
            if (strncmp(value, "$HOME", 5) == 0)
                snprintf(out, size, "%s%s", home, value + 5);
            else
                snprintf(out, size, "%s", value);
            fclose(f);
            return;
        }
        fclose(f);
    }
    snprintf(out, size, "%s/Pictures", home);
}

static void output_directory(App *app, char *out, size_t size) {
    const char *dir = app->output_dir;
    if (!dir || !*dir)
        dir = getenv("NIRI_SHOT_DIR");
    if (dir && *dir) {
        snprintf(out, size, "%s", dir);
        return;
    }
    char pictures[4096];
    pictures_directory(pictures, sizeof pictures);
    snprintf(out, size, "%s/Screenshots", pictures);
}

bool save_capture(App *app, bool copy_clipboard, bool notify, char **path_out) {
    if (path_out)
        *path_out = NULL;
    Overlay *o = &app->overlay;
    if (!o->shot || !app->has_selection)
        return false;

    RectD sel = app->selection;
    if (sel.x < 0) {
        sel.w += sel.x;
        sel.x = 0;
    }
    if (sel.y < 0) {
        sel.h += sel.y;
        sel.y = 0;
    }
    if (sel.x + sel.w > o->width)
        sel.w = o->width - sel.x;
    if (sel.y + sel.h > o->height)
        sel.h = o->height - sel.y;
    if (sel.w < 1 || sel.h < 1)
        return false;
    if (app->verbose)
        fprintf(stderr, "niri-shot: selection %.1f,%.1f %.1f×%.1f\n", sel.x, sel.y,
                sel.w, sel.h);

    double fx = (double)o->shot_width / o->width;
    double fy = (double)o->shot_height / o->height;
    int px0 = (int)lround(sel.x * fx);
    int py0 = (int)lround(sel.y * fy);
    int px1 = (int)lround((sel.x + sel.w) * fx);
    int py1 = (int)lround((sel.y + sel.h) * fy);
    if (px0 < 0) px0 = 0;
    if (py0 < 0) py0 = 0;
    if (px1 > o->shot_width) px1 = o->shot_width;
    if (py1 > o->shot_height) py1 = o->shot_height;
    if (px1 <= px0) px1 = px0 + 1;
    if (py1 <= py0) py1 = py0 + 1;
    int pw = px1 - px0, ph = py1 - py0;

    cairo_surface_t *final = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    if (cairo_surface_status(final) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(final);
        return false;
    }
    cairo_t *cr = cairo_create(final);
    cairo_set_source_surface(cr, o->shot, -px0, -py0);
    cairo_paint(cr);

    cairo_save(cr);
    cairo_rectangle(cr, 0, 0, pw, ph);
    cairo_clip(cr);
    cairo_scale(cr, (double)pw / sel.w, (double)ph / sel.h);
    ShapeSource src = {
        .surface = o->shot,
        .scale_x = (double)pw / sel.w,
        .scale_y = (double)ph / sel.h,
        .off_x = px0,
        .off_y = py0,
    };
    for (int i = 0; i < app->shapes.count; i++)
        shape_render(cr, &app->shapes.items[i], -sel.x, -sel.y, 1.0, &src);
    cairo_restore(cr);
    cairo_destroy(cr);

    PngMemory png = {0};
    cairo_status_t status = cairo_surface_write_to_png_stream(final, png_write_cb, &png);
    cairo_surface_destroy(final);
    if (status != CAIRO_STATUS_SUCCESS) {
        free(png.data);
        return false;
    }

    char dir[4096];
    output_directory(app, dir, sizeof dir);
    if (!mkdir_p(dir)) {
        free(png.data);
        return false;
    }

    char stamp[64];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);

    char path[4600];
    snprintf(path, sizeof path, "%s/niri-shot-%s.png", dir, stamp);
    if (access(path, F_OK) == 0)
        snprintf(path, sizeof path, "%s/niri-shot-%s-%d.png", dir, stamp, (int)getpid());

    bool ok = write_file(path, png.data, png.len);
    bool copied = false;
    if (ok && copy_clipboard)
        copied = copy_png_to_clipboard(png.data, png.len);
    if (ok && notify && !app->no_notify)
        notify_saved(path);
    free(png.data);

    if (!ok)
        return false;
    if (path_out)
        *path_out = strdup(path);
    if (app->verbose)
        fprintf(stderr, "niri-shot: saved to %s (clipboard: %s)\n", path,
                copied ? "yes" : "no");
    return true;
}
