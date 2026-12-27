#include "rail_internal.h"
#include "rail_xdnd.h"

#define NT_XDND_MAX_URI_BYTES (4u * 1024u * 1024u)
#define NT_XDND_PASTE_DELAY_MS 80

static Atom g_xdnd_aware       = None;
static Atom g_xdnd_enter       = None;
static Atom g_xdnd_position    = None;
static Atom g_xdnd_leave       = None;
static Atom g_xdnd_drop        = None;
static Atom g_xdnd_status      = None;
static Atom g_xdnd_finished    = None;
static Atom g_xdnd_selection   = None;
static Atom g_xdnd_type_list   = None;
static Atom g_xdnd_action_copy = None;
static Atom g_xdnd_uri_list    = None;
static Atom g_xdnd_prop        = None;
static Atom g_xdnd_incr        = None;

/* Active drag transaction state (X11 main thread only) */
static Window   g_xdnd_src          = None;
static Window   g_xdnd_target_xwin  = None;
static uint32_t g_xdnd_target_wid   = 0;
static int      g_xdnd_version      = 5;
static int      g_xdnd_has_uri      = 0;
static int      g_xdnd_awaiting_sel = 0;

/* Optional INCR accumulation for very large file drops */
static int      g_xdnd_incr_active  = 0;
static uint8_t *g_xdnd_incr_buf     = NULL;
static size_t   g_xdnd_incr_len     = 0;
static size_t   g_xdnd_incr_cap     = 0;

/* Non-blocking post-activation Ctrl+V paste trigger */
static int      g_paste_pending     = 0;
static uint32_t g_paste_wid         = 0;
static int64_t  g_paste_due_ms      = 0;

static void xdnd_reset_drag(void) {
    g_xdnd_src          = None;
    g_xdnd_target_xwin  = None;
    g_xdnd_target_wid   = 0;
    g_xdnd_version      = 5;
    g_xdnd_has_uri      = 0;
    g_xdnd_awaiting_sel = 0;
    g_xdnd_incr_active  = 0;
    free(g_xdnd_incr_buf);
    g_xdnd_incr_buf     = NULL;
    g_xdnd_incr_len     = 0;
    g_xdnd_incr_cap     = 0;
}

static void xdnd_send_status(Window src, Window target, int accept) {
    if (!g_dpy || src == None || target == None) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type         = ClientMessage;
    ev.xclient.display      = g_dpy;
    ev.xclient.window       = src;
    ev.xclient.message_type = g_xdnd_status;
    ev.xclient.format       = 32;
    ev.xclient.data.l[0]    = (long)target;
    ev.xclient.data.l[1]    = accept ? 1L : 0L; /* bit0=accept, bit1=0 (keep sending XdndPosition) */
    ev.xclient.data.l[2]    = 0;
    ev.xclient.data.l[3]    = 0;
    ev.xclient.data.l[4]    = accept ? (long)g_xdnd_action_copy : (long)None;
    XSendEvent(g_dpy, src, False, NoEventMask, &ev);
    XFlush(g_dpy);
}

static void xdnd_send_finished(Window src, Window target, int accepted) {
    if (!g_dpy || src == None || target == None) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type         = ClientMessage;
    ev.xclient.display      = g_dpy;
    ev.xclient.window       = src;
    ev.xclient.message_type = g_xdnd_finished;
    ev.xclient.format       = 32;
    ev.xclient.data.l[0]    = (long)target;
    ev.xclient.data.l[1]    = accepted ? 1L : 0L;
    ev.xclient.data.l[2]    = accepted ? (long)g_xdnd_action_copy : (long)None;
    XSendEvent(g_dpy, src, False, NoEventMask, &ev);
    XFlush(g_dpy);
}

static int xdnd_src_offers_uri_list(const XClientMessageEvent *cm) {
    if (!cm) return 0;
    Window src = (Window)cm->data.l[0];
    int more_than_3 = (cm->data.l[1] & 1L) ? 1 : 0;
    if (!more_than_3) {
        for (int i = 2; i <= 4; i++) {
            if ((Atom)cm->data.l[i] == g_xdnd_uri_list) return 1;
        }
        return 0;
    }
    if (src == None) return 0;
    Atom actual_type = None;
    int actual_fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    int found = 0;
    if (XGetWindowProperty(g_dpy, src, g_xdnd_type_list, 0, 256, False, XA_ATOM,
                           &actual_type, &actual_fmt, &nitems, &bytes_after, &data) == Success &&
        data && actual_fmt == 32) {
        const Atom *atoms = (const Atom *)data;
        for (unsigned long i = 0; i < nitems; i++) {
            if (atoms[i] == g_xdnd_uri_list) { found = 1; break; }
        }
    }
    if (data) XFree(data);
    return found;
}

static void finish_xdnd_drop(const uint8_t *uri_data, size_t uri_len) {
    Window src = g_xdnd_src;
    Window target = g_xdnd_target_xwin;
    uint32_t wid = g_xdnd_target_wid;
    int ok = 0;
    if (uri_data && uri_len > 0 && wid != 0) {
        ok = nt_clip_drop_local_uris(uri_data, uri_len, wid);
    }
    xdnd_send_finished(src, target, ok);
    xdnd_reset_drag();
}

void rail_xdnd_init(Display *dpy) {
    if (!dpy) return;
    g_xdnd_aware       = XInternAtom(dpy, "XdndAware", False);
    g_xdnd_enter       = XInternAtom(dpy, "XdndEnter", False);
    g_xdnd_position    = XInternAtom(dpy, "XdndPosition", False);
    g_xdnd_leave       = XInternAtom(dpy, "XdndLeave", False);
    g_xdnd_drop        = XInternAtom(dpy, "XdndDrop", False);
    g_xdnd_status      = XInternAtom(dpy, "XdndStatus", False);
    g_xdnd_finished    = XInternAtom(dpy, "XdndFinished", False);
    g_xdnd_selection   = XInternAtom(dpy, "XdndSelection", False);
    g_xdnd_type_list   = XInternAtom(dpy, "XdndTypeList", False);
    g_xdnd_action_copy = XInternAtom(dpy, "XdndActionCopy", False);
    g_xdnd_uri_list    = XInternAtom(dpy, "text/uri-list", False);
    g_xdnd_prop        = XInternAtom(dpy, "NT_SEAMLESS_XDND_PROP", False);
    g_xdnd_incr        = XInternAtom(dpy, "INCR", False);
}

void rail_xdnd_register_window(Display *dpy, Window xwin) {
    if (!dpy || xwin == None || g_xdnd_aware == None) return;
    Atom version = 5;
    XChangeProperty(dpy, xwin, g_xdnd_aware, XA_ATOM, 32, PropModeReplace,
                    (const unsigned char *)&version, 1);
}

void rail_xdnd_on_window_destroyed(Window xwin) {
    if (xwin != None && xwin == g_xdnd_target_xwin) {
        xdnd_reset_drag();
    }
}

int rail_xdnd_handle_x11_event(const XEvent *ev) {
    if (!g_dpy || !ev || g_xdnd_aware == None) return 0;

    if (ev->type == ClientMessage) {
        const XClientMessageEvent *cm = &ev->xclient;
        if (cm->message_type == g_xdnd_enter) {
            xdnd_reset_drag();
            g_xdnd_src         = (Window)cm->data.l[0];
            g_xdnd_target_xwin = cm->window;
            g_xdnd_version     = (int)((cm->data.l[1] >> 24) & 0xFFL);
            g_xdnd_has_uri     = xdnd_src_offers_uri_list(cm);
            RailWin *rw = find_by_xwin(cm->window);
            g_xdnd_target_wid = rw ? rw->windowId : 0;
            return 1;
        }
        if (cm->message_type == g_xdnd_position) {
            Window src = (Window)cm->data.l[0];
            int rx = (int)(int16_t)((cm->data.l[2] >> 16) & 0xFFFFL);
            int ry = (int)(int16_t)(cm->data.l[2] & 0xFFFFL);
            RailWin *rw = find_by_xwin(cm->window);
            int accept = (rw && !rw->is_popup && g_xdnd_has_uri) ? 1 : 0;
            if (accept) {
                g_xdnd_src         = src;
                g_xdnd_target_xwin = cm->window;
                g_xdnd_target_wid  = rw->windowId;
                int gx = rw->vis_x + (rx - rw->x11_x);
                int gy = rw->vis_y + (ry - rw->x11_y);
                send_mouse_event_fast(gx, gy, NT_SHM_MOUSE_MOVE, 0);
            }
            xdnd_send_status(src, cm->window, accept);
            return 1;
        }
        if (cm->message_type == g_xdnd_leave) {
            xdnd_reset_drag();
            return 1;
        }
        if (cm->message_type == g_xdnd_drop) {
            Window src = (Window)cm->data.l[0];
            Time ts = (g_xdnd_version >= 1) ? (Time)cm->data.l[2] : CurrentTime;
            RailWin *rw = find_by_xwin(cm->window);
            if (!rw || rw->is_popup || !g_xdnd_has_uri) {
                xdnd_send_finished(src, cm->window, 0);
                xdnd_reset_drag();
                return 1;
            }
            g_xdnd_src          = src;
            g_xdnd_target_xwin  = cm->window;
            g_xdnd_target_wid   = rw->windowId;
            g_xdnd_awaiting_sel = 1;
            g_xdnd_incr_active  = 0;
            g_xdnd_incr_len     = 0;
            XDeleteProperty(g_dpy, cm->window, g_xdnd_prop);
            XConvertSelection(g_dpy, g_xdnd_selection, g_xdnd_uri_list, g_xdnd_prop, cm->window, ts);
            XFlush(g_dpy);
            return 1;
        }
        return 0;
    }

    if (ev->type == SelectionNotify && ev->xselection.selection == g_xdnd_selection) {
        const XSelectionEvent *se = &ev->xselection;
        if (!g_xdnd_awaiting_sel || se->requestor != g_xdnd_target_xwin) return 1;
        g_xdnd_awaiting_sel = 0;

        if (se->property == None) {
            finish_xdnd_drop(NULL, 0);
            return 1;
        }

        Atom actual_type = None;
        int actual_fmt = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(g_dpy, se->requestor, se->property, 0,
                               (long)(NT_XDND_MAX_URI_BYTES / 4), True, AnyPropertyType,
                               &actual_type, &actual_fmt, &nitems, &bytes_after, &data) != Success) {
            finish_xdnd_drop(NULL, 0);
            return 1;
        }
        if (actual_type == g_xdnd_incr) {
            g_xdnd_incr_active = 1;
            g_xdnd_incr_len = 0;
            if (data) XFree(data);
            XFlush(g_dpy);
            return 1;
        }
        size_t nbytes = (size_t)nitems * (size_t)(actual_fmt / 8);
        finish_xdnd_drop(data, nbytes);
        if (data) XFree(data);
        return 1;
    }

    if (ev->type == PropertyNotify && g_xdnd_incr_active) {
        const XPropertyEvent *pe = &ev->xproperty;
        if (pe->window == g_xdnd_target_xwin && pe->atom == g_xdnd_prop &&
            pe->state == PropertyNewValue) {
            Atom actual_type = None;
            int actual_fmt = 0;
            unsigned long nitems = 0, bytes_after = 0;
            unsigned char *chunk = NULL;
            if (XGetWindowProperty(g_dpy, pe->window, g_xdnd_prop, 0,
                                   (long)(NT_XDND_MAX_URI_BYTES / 4), True, AnyPropertyType,
                                   &actual_type, &actual_fmt, &nitems, &bytes_after, &chunk) == Success) {
                size_t nb = (size_t)nitems * (size_t)(actual_fmt / 8);
                if (nb == 0) {
                    finish_xdnd_drop(g_xdnd_incr_buf, g_xdnd_incr_len);
                } else if (g_xdnd_incr_len + nb <= NT_XDND_MAX_URI_BYTES) {
                    if (g_xdnd_incr_len + nb > g_xdnd_incr_cap) {
                        size_t nc = g_xdnd_incr_cap ? g_xdnd_incr_cap * 2 : 65536;
                        while (nc < g_xdnd_incr_len + nb) nc *= 2;
                        uint8_t *nbuf = (uint8_t *)realloc(g_xdnd_incr_buf, nc);
                        if (nbuf) { g_xdnd_incr_buf = nbuf; g_xdnd_incr_cap = nc; }
                    }
                    if (g_xdnd_incr_len + nb <= g_xdnd_incr_cap) {
                        memcpy(g_xdnd_incr_buf + g_xdnd_incr_len, chunk, nb);
                        g_xdnd_incr_len += nb;
                    }
                }
                if (chunk) XFree(chunk);
                XFlush(g_dpy);
            }
            return 1;
        }
    }

    return 0;
}

void rail_xdnd_trigger_paste_on_win(uint32_t target_wid) {
    RailWin *rw = find_by_wid(target_wid);
    if (!rw || !rw->xwin || !rw->mapped || rw->is_popup) return;

    /* 1. Ask Host WM (KWin) to raise and focus the target RAIL window */
    XEvent aev;
    memset(&aev, 0, sizeof(aev));
    aev.xclient.type         = ClientMessage;
    aev.xclient.window       = rw->xwin;
    aev.xclient.message_type = g_net_active_window;
    aev.xclient.format       = 32;
    aev.xclient.data.l[0]    = 1;
    aev.xclient.data.l[1]    = CurrentTime;
    XSendEvent(g_dpy, g_root, False, SubstructureRedirectMask | SubstructureNotifyMask, &aev);
    XFlush(g_dpy);

    /* 2. Tell Windows RAIL to activate the target HWND */
    if (g_ctx && g_ctx->rail && g_ctx->rail->ClientActivate) {
        RAIL_ACTIVATE_ORDER act = { .windowId = target_wid, .enabled = TRUE };
        (void)g_ctx->rail->ClientActivate(g_ctx->rail, &act);
    }

    /* 3. Schedule non-blocking Ctrl+V injection once Windows finishes SetForegroundWindow */
    g_paste_pending = 1;
    g_paste_wid     = target_wid;
    g_paste_due_ms  = now_ms() + NT_XDND_PASTE_DELAY_MS;
}

void rail_xdnd_poll(void) {
    if (!g_paste_pending) return;
    if (now_ms() < g_paste_due_ms) return;
    g_paste_pending = 0;

    RailWin *rw = find_by_wid(g_paste_wid);
    rdpInput *input = g_ctx ? g_ctx->common.context.input : NULL;
    if (!rw || !rw->mapped || !input) return;

    /* Release any stale held modifiers before synthesizing Ctrl+V */
    static const uint32_t kMods[] = { 0x1D, 0x11D, 0x2A, 0x36, 0x38, 0x138 };
    for (size_t i = 0; i < sizeof(kMods) / sizeof(kMods[0]); i++) {
        uint32_t mc = kMods[i];
        if (mc < 512 && g_held_keys[mc]) {
            freerdp_input_send_keyboard_event_ex(input, FALSE, FALSE, mc);
            g_held_keys[mc] = 0;
        }
    }

    freerdp_input_send_keyboard_event_ex(input, TRUE,  FALSE, 0x1D); /* LCtrl down */
    freerdp_input_send_keyboard_event_ex(input, TRUE,  FALSE, 0x2F); /* V down     */
    freerdp_input_send_keyboard_event_ex(input, FALSE, FALSE, 0x2F); /* V up       */
    freerdp_input_send_keyboard_event_ex(input, FALSE, FALSE, 0x1D); /* LCtrl up   */
    printf("[nt-xdnd] Injected Ctrl+V drop-paste into wid=0x%x '%s'\n", rw->windowId, rw->title);
    fflush(stdout);
}
