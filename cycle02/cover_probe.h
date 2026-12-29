/* SPDX-License-Identifier: MIT */
/* This benchmark opens only its own override-redirect test window. The X
 * connection belongs to the child process and closes at the end of the run. */
#include <X11/Xlib.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static void cover_probe(unsigned frame)
{
    static Display *d;
    static Window w;
    static int mode;
    if (frame == 100) {
        const char *value = getenv("PB_TEST_OVERLAP");
        assert(value && *value && !value[1]);
        mode = *value - '0';
        assert(mode >= 0 && mode <= 3);
        d = XOpenDisplay(NULL);
        assert(d && DisplayWidth(d, DefaultScreen(d)) == 1600 &&
               DisplayHeight(d, DefaultScreen(d)) == 768);
        XSetWindowAttributes a = {.override_redirect = True, .background_pixel = 0x334455};
        w = XCreateWindow(d, DefaultRootWindow(d), mode == 3 ? 0 : 1350,
                          mode == 3 ? 0 : 26, mode == 2 ? 118 : 1, mode == 2 ? 53 : 1, 0,
                          CopyFromParent, InputOutput, CopyFromParent,
                          CWOverrideRedirect | CWBackPixel, &a);
        assert(w);
        if (mode)
            XMapRaised(d, w);
        XSync(d, False);
    }
    if (frame == 155 || frame == 898) {
        XWindowAttributes a;
        assert(XGetWindowAttributes(d, w, &a));
        assert(a.map_state == (mode ? IsViewable : IsUnmapped));
        fprintf(stderr, "PB_COVER %u %d %d %d %d %d %d\n", frame, mode, a.map_state,
                a.x, a.y, a.width, a.height);
        fflush(stderr);
    }
}
