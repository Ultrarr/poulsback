/* SPDX-License-Identifier: MIT
 * A small marker at a fixed position on an isolated Sway output.
 * One line per requested buffer, after the compositor's frame callback. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell.h"
#include <time.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static int configured, complete;

static void global(void *p, struct wl_registry *r, uint32_t name,
                   const char *iface, uint32_t version)
{
#define BIND(var, type) if (!strcmp(iface, #type)) \
    var = wl_registry_bind(r, name, &type##_interface, 1)
    BIND(compositor, wl_compositor);
    BIND(shm, wl_shm);
    BIND(wm, xdg_wm_base);
#undef BIND
}
static void removed(void *p, struct wl_registry *r, uint32_t name) {}
static void ping(void *p, struct xdg_wm_base *base, uint32_t serial)
{
    xdg_wm_base_pong(base, serial);
}
static void configure(void *p, struct xdg_surface *s, uint32_t serial)
{
    xdg_surface_ack_configure(s, serial);
    configured = 1;
}
static void size(void *p, struct xdg_toplevel *top, int32_t w, int32_t h, struct wl_array *states) {}
static void close_window(void *p, struct xdg_toplevel *top) { _exit(3); }
static void done(void *data, struct wl_callback *callback, uint32_t timestamp)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    printf("%llu\n", (unsigned long long)ts.tv_sec * 1000000000ULL + ts.tv_nsec);
    fflush(stdout);
    wl_callback_destroy(callback);
    complete = 1;
}

int main(void)
{
    struct wl_display *d = wl_display_connect(NULL);
    assert(d);
    struct wl_registry *reg = wl_display_get_registry(d);
    const struct wl_registry_listener registry = {global, removed};
    wl_registry_add_listener(reg, &registry, NULL);
    assert(wl_display_roundtrip(d) >= 0 && compositor && wm && shm);
    const struct xdg_wm_base_listener base = {ping};
    xdg_wm_base_add_listener(wm, &base, NULL);
    struct wl_surface *surface = wl_compositor_create_surface(compositor);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, surface);
    const struct xdg_surface_listener config = {configure};
    xdg_surface_add_listener(xs, &config, NULL);
    struct xdg_toplevel *top = xdg_surface_get_toplevel(xs);
    const struct xdg_toplevel_listener listener = {.configure=size, .close=close_window};
    xdg_toplevel_add_listener(top, &listener, NULL);
    xdg_toplevel_set_app_id(top, "pb-marker");
    xdg_toplevel_set_title(top, "Presentation marker");
    wl_surface_commit(surface);
    while (!configured) assert(wl_display_dispatch(d) >= 0);

    enum { W=80, H=60, BYTES=W*H*4 };
    FILE *file = tmpfile();
    assert(file && !ftruncate(fileno(file), 2*BYTES));
    uint32_t *pixels = mmap(NULL, 2*BYTES, PROT_WRITE, MAP_SHARED, fileno(file), 0);
    assert(pixels != MAP_FAILED);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fileno(file), 2*BYTES);
    struct wl_buffer *buf[2];
    for (int i=0; i<2; i++) {
        for (int j=0; j<W*H; j++) pixels[i*W*H+j] = 0xff182c41+i;
        buf[i] = wl_shm_pool_create_buffer(pool, i*BYTES, W, H, 4*W, WL_SHM_FORMAT_XRGB8888);
    }
    munmap(pixels, 2*BYTES);
    wl_shm_pool_destroy(pool);
    fclose(file);

    const struct wl_callback_listener events = {done};
    int i=0;
    while (getchar() != EOF) {
        complete = 0;
        struct wl_callback *fb = wl_surface_frame(surface);
        wl_callback_add_listener(fb, &events, NULL);
        wl_surface_attach(surface, buf[i++ & 1], 0, 0);
        wl_surface_damage(surface, 0, 0, 1, 1);
        wl_surface_commit(surface);
        while (!complete) assert(wl_display_dispatch(d) >= 0);
    }
    wl_display_disconnect(d);
    return 0;
}
