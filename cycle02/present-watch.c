/* SPDX-License-Identifier: MIT
 * Count how the X server presents the focused window. Never creates a window
 * or changes the client's event selection. Use over SSH, or start with a delay.
 *
 * cc -O2 -Wall -Wextra -Werror present-watch.c -lxcb-present -lxcb -o present-watch
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <xcb/xcb.h>
#include <xcb/present.h>

static int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) {
        perror("clock_gettime");
        exit(1);
    }
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int seconds(const char *text, int min)
{
    char *tail;
    errno = 0;
    long n = strtol(text, &tail, 10);
    if (errno || *tail || tail == text || n < min || n > 3600)
        return -1;
    return (int)n;
}

static int wait_for(int fd, int64_t until)
{
    struct pollfd p = {.fd = fd, .events = POLLIN};
    for (;;) {
        const int64_t ms = until - now_ms();
        if (ms <= 0)
            return 0;
        const int rc = poll(&p, 1, (int)ms);
        if (rc < 0 && errno == EINTR)
            continue;
        if (rc < 0 || (p.revents & (POLLNVAL | POLLHUP | POLLERR)))
            return -1;
        return rc;
    }
}

static xcb_window_t focus(xcb_connection_t *c)
{
    xcb_get_input_focus_reply_t *f =
        xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
    if (!f)
        return XCB_NONE;
    xcb_window_t w = f->focus;
    free(f);
    return w;
}

static int sample(xcb_connection_t *c, int duration)
{
    const xcb_query_extension_reply_t *ext = xcb_get_extension_data(c, &xcb_present_id);
    if (!ext || !ext->present) {
        fprintf(stderr, "The X server does not advertise Present.\n");
        return 1;
    }
    const xcb_window_t w = focus(c);
    if (w == XCB_NONE || w == XCB_INPUT_FOCUS_POINTER_ROOT) {
        fprintf(stderr, "No focused client window.\n");
        return 1;
    }
    const xcb_present_event_t eid = xcb_generate_id(c);
    xcb_generic_error_t *error = xcb_request_check(c, xcb_present_select_input_checked(
        c, eid, w, XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY));
    if (error) {
        fprintf(stderr, "Cannot observe Present events on the focused window (%u).\n",
                error->error_code);
        free(error);
        return 1;
    }
    const int fd = xcb_get_file_descriptor(c);
    if (fd < 0)
        return 1;
    const int64_t until = now_ms() + 1000 * duration;
    unsigned long flip = 0, copy = 0, skip = 0, suboptimal = 0, other = 0;
    while (now_ms() < until) {
        xcb_generic_event_t *event = xcb_poll_for_event(c);
        if (!event) {
            if (xcb_connection_has_error(c) || wait_for(fd, until) < 0) {
                fprintf(stderr, "Lost connection to X.\n");
                return 1;
            }
            continue;
        }
        if (!event->response_type) {
            free(event);
            fprintf(stderr, "X error while counting completions.\n");
            return 1;
        }
        if ((event->response_type & 0x7f) == XCB_GE_GENERIC) {
            const xcb_present_complete_notify_event_t *e = (const void *)event;
            if (e->extension == ext->major_opcode &&
                e->event_type == XCB_PRESENT_COMPLETE_NOTIFY && e->event == eid &&
                e->window == w && e->kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP) {
                switch (e->mode) {
                case XCB_PRESENT_COMPLETE_MODE_FLIP: ++flip; break;
                case XCB_PRESENT_COMPLETE_MODE_COPY: ++copy; break;
                case XCB_PRESENT_COMPLETE_MODE_SKIP: ++skip; break;
                case XCB_PRESENT_COMPLETE_MODE_SUBOPTIMAL_COPY: ++suboptimal; break;
                default: ++other; break;
                }
            }
        }
        free(event);
    }
    if (focus(c) != w) {
        fprintf(stderr, "Focus changed. Repeat with the game focused throughout.\n");
        return 1;
    }
    const unsigned long displayed = flip + copy + suboptimal;
    printf("seconds=%d flip=%lu copy=%lu suboptimal_copy=%lu skip=%lu other=%lu\n",
           duration, flip, copy, suboptimal, skip, other);
    if (!displayed) {
        fprintf(stderr, "No displayed pixmaps observed. The presentation mode is unknown.\n");
        return 3;
    }
    printf("flip_share=%.2f%%\n", 100.0 * flip / displayed);
    return 0;
}

int main(int argc, char **argv)
{
    const int duration = argc > 1 ? seconds(argv[1], 1) : 10;
    const int delay = argc > 2 ? seconds(argv[2], 0) : 0;
    if (argc > 3 || duration < 0 || delay < 0) {
        fprintf(stderr, "usage: %s [seconds 1..3600] [start delay 0..3600]\n", argv[0]);
        return 2;
    }
    if (delay && wait_for(-1, now_ms() + delay * 1000) < 0)
        return 1;
    xcb_connection_t *c = xcb_connect(NULL, NULL);
    if (!c || xcb_connection_has_error(c)) {
        fprintf(stderr, "Cannot connect to X. Check DISPLAY and XAUTHORITY.\n");
        if (c)
            xcb_disconnect(c);
        return 1;
    }
    const int result = sample(c, duration);
    xcb_disconnect(c);
    return result;
}
