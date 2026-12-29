/* SPDX-License-Identifier: MIT */
/* Separate connection. Never select events on a different application's window.
 * Collect only completion modes and continuity in the steady-state interval. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/present.h>

static void observe_present(unsigned frame)
{
    static xcb_connection_t *c;
    static xcb_present_event_t eid;
    static xcb_window_t w;
    static uint8_t opcode;
    static unsigned count[4], last, discontinuity, events;
    if (frame < 85 || frame > 899)
        return;
    if (!c) {
        c = xcb_connect(NULL, NULL);
        assert(c && !xcb_connection_has_error(c));
        const xcb_query_extension_reply_t *ext = xcb_get_extension_data(c, &xcb_present_id);
        assert(ext && ext->present);
        opcode = ext->major_opcode;
        xcb_get_input_focus_reply_t *focus =
            xcb_get_input_focus_reply(c, xcb_get_input_focus(c), NULL);
        assert(focus);
        w = focus->focus;
        free(focus);
        const char atom[] = "_NET_WM_PID";
        xcb_intern_atom_reply_t *a =
            xcb_intern_atom_reply(c, xcb_intern_atom(c, 1, sizeof(atom) - 1, atom), NULL);
        assert(a && a->atom);
        xcb_get_property_reply_t *pid = xcb_get_property_reply(
            c, xcb_get_property(c, 0, w, a->atom, XCB_ATOM_CARDINAL, 0, 1), NULL);
        free(a);
        assert(pid && xcb_get_property_value_length(pid) == 4);
        uint32_t owner;
        memcpy(&owner, xcb_get_property_value(pid), 4);
        free(pid);
        assert(owner == (uint32_t)getpid());
        xcb_get_geometry_reply_t *g =
            xcb_get_geometry_reply(c, xcb_get_geometry(c, w), NULL);
        assert(g && g->width == 1600 && g->height == 768);
        free(g);
        eid = xcb_generate_id(c);
        xcb_generic_error_t *err = xcb_request_check(c, xcb_present_select_input_checked(
            c, eid, w, XCB_PRESENT_EVENT_MASK_COMPLETE_NOTIFY));
        assert(!err);
    }
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(c))) {
        assert(ev->response_type);
        if (frame > 200 && (ev->response_type & 0x7f) == XCB_GE_GENERIC) {
            const xcb_present_complete_notify_event_t *e = (const void *)ev;
            if (e->extension == opcode && e->event_type == XCB_PRESENT_COMPLETE_NOTIFY &&
                e->kind == XCB_PRESENT_COMPLETE_KIND_PIXMAP) {
                assert(e->event == eid && e->window == w && e->mode < 4);
                discontinuity += events && e->serial != last + 1u;
                events++;
                last = e->serial;
                count[e->mode]++;
            }
        }
        free(ev);
    }
    assert(!xcb_connection_has_error(c));
    if (frame == 899) {
        fprintf(stderr, "PB_MODES %u %u %u %u %u %u\n", count[0], count[1], count[2], count[3],
                events, discontinuity);
        fflush(stderr);
    }
}
