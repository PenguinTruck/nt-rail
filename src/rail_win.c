#include "rail_internal.h"

static Cursor load_themed_cursor(const char *const *names, unsigned int xfont_fallback) {
    for (int i = 0; names && names[i]; i++) {
        Cursor c = XcursorLibraryLoadCursor(g_dpy, names[i]);
        if (c != None) return c;
    }
    return xfont_fallback ? XCreateFontCursor(g_dpy, xfont_fallback) : None;
}

void init_xcursors(void) {
    static const char *const kNames[NT_CUR_STD_COUNT][5] = {
        [NT_CUR_ARROW]    = { "left_ptr", "default", "arrow", NULL, NULL },
        [NT_CUR_IBEAM]    = { "xterm", "text", "ibeam", NULL, NULL },
        [NT_CUR_WAIT]     = { "watch", "wait", "clock", NULL, NULL },
        [NT_CUR_CROSS]    = { "crosshair", "cross", "tcross", NULL, NULL },
        [NT_CUR_UPARROW]  = { "center_ptr", "up-arrow", "sb_up_arrow", NULL, NULL },
        [NT_CUR_SIZENWSE] = { "nwse-resize", "bd_double_arrow", "size_fdiag", "bottom_right_corner", NULL },
        [NT_CUR_SIZENESW] = { "nesw-resize", "fd_double_arrow", "size_bdiag", "bottom_left_corner", NULL },
        [NT_CUR_SIZEWE]   = { "ew-resize", "sb_h_double_arrow", "size_hor", "h_double_arrow", NULL },
        [NT_CUR_SIZENS]   = { "ns-resize", "sb_v_double_arrow", "size_ver", "v_double_arrow", NULL },
        [NT_CUR_SIZEALL]  = { "fleur", "all-scroll", "size_all", "move", NULL },
        [NT_CUR_NO]       = { "crossed_circle", "not-allowed", "no-drop", "pirate", NULL },
        [NT_CUR_HAND]     = { "hand2", "pointer", "hand1", "hand", NULL },
        [NT_CUR_APPSTART] = { "left_ptr_watch", "progress", "half-busy", "watch", NULL },
        [NT_CUR_HELP]     = { "question_arrow", "help", "whats_this", "left_ptr", NULL },
    };
    static const unsigned int kFontFallback[NT_CUR_STD_COUNT] = {
        [NT_CUR_ARROW]    = XC_left_ptr,
        [NT_CUR_IBEAM]    = XC_xterm,
        [NT_CUR_WAIT]     = XC_watch,
        [NT_CUR_CROSS]    = XC_crosshair,
        [NT_CUR_UPARROW]  = XC_center_ptr,
        [NT_CUR_SIZENWSE] = XC_bottom_right_corner,
        [NT_CUR_SIZENESW] = XC_bottom_left_corner,
        [NT_CUR_SIZEWE]   = XC_sb_h_double_arrow,
        [NT_CUR_SIZENS]   = XC_sb_v_double_arrow,
        [NT_CUR_SIZEALL]  = XC_fleur,
        [NT_CUR_NO]       = XC_X_cursor,
        [NT_CUR_HAND]     = XC_hand2,
        [NT_CUR_APPSTART] = XC_watch,
        [NT_CUR_HELP]     = XC_question_arrow,
    };
    for (uint32_t i = 1; i < NT_CUR_STD_COUNT; i++) {
        g_std_cursors[i] = load_themed_cursor(kNames[i], kFontFallback[i]);
    }
    XcursorImage *blank = XcursorImageCreate(1, 1);
    if (blank) {
        blank->xhot = 0; blank->yhot = 0;
        blank->pixels[0] = 0;
        g_blank_cursor = XcursorImageLoadCursor(g_dpy, blank);
        XcursorImageDestroy(blank);
    }
    g_resize_cursors[0] = g_std_cursors[NT_CUR_SIZENWSE];
    g_resize_cursors[1] = g_std_cursors[NT_CUR_SIZENS];
    g_resize_cursors[2] = g_std_cursors[NT_CUR_SIZENESW];
    g_resize_cursors[3] = g_std_cursors[NT_CUR_SIZEWE];
    g_resize_cursors[4] = g_std_cursors[NT_CUR_SIZENWSE];
    g_resize_cursors[5] = g_std_cursors[NT_CUR_SIZENS];
    g_resize_cursors[6] = g_std_cursors[NT_CUR_SIZENESW];
    g_resize_cursors[7] = g_std_cursors[NT_CUR_SIZEWE];
}

void apply_win_cursor_to_all(void) {
    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (!rw->xwin || !rw->mapped || rw->cur_cursor_dir >= 0) continue;
        if (g_win_cursor != None) XDefineCursor(g_dpy, rw->xwin, g_win_cursor);
        else XUndefineCursor(g_dpy, rw->xwin);
    }
    XFlush(g_dpy);
}

void detect_host_display_metrics(void) {
    g_scr_w = DisplayWidth(g_dpy, g_screen);
    g_scr_h = DisplayHeight(g_dpy, g_screen);
    g_work_x = 0; g_work_y = 0; g_work_w = g_scr_w; g_work_h = g_scr_h;

    g_monitor_count = 0;
    int nmon = 0;
    XRRMonitorInfo *mons = XRRGetMonitors(g_dpy, g_root, True, &nmon);
    int pri_x = 0, pri_y = 0, pri_w = g_scr_w, pri_h = g_scr_h;
    if (mons && nmon > 0) {
        int found_pri = 0;
        for (int i = 0; i < nmon && g_monitor_count < 16; i++) {
            rdpMonitor *m = &g_monitors[g_monitor_count++];
            memset(m, 0, sizeof(*m));
            m->x = mons[i].x;
            m->y = mons[i].y;
            m->width = mons[i].width;
            m->height = mons[i].height;
            m->is_primary = mons[i].primary ? 1 : 0;
            m->orig_screen = (UINT32)i;
            m->attributes.physicalWidth = (UINT32)(mons[i].mwidth > 0 ? mons[i].mwidth : 400);
            m->attributes.physicalHeight = (UINT32)(mons[i].mheight > 0 ? mons[i].mheight : 225);
            m->attributes.orientation = ORIENTATION_LANDSCAPE;
            if (m->is_primary) {
                found_pri = 1;
                pri_x = m->x; pri_y = m->y; pri_w = m->width; pri_h = m->height;
            }
        }
        if (!found_pri && g_monitor_count > 0) {
            g_monitors[0].is_primary = 1;
            pri_x = g_monitors[0].x; pri_y = g_monitors[0].y;
            pri_w = g_monitors[0].width; pri_h = g_monitors[0].height;
        }
        XRRFreeMonitors(mons);
    }

    g_work_x = pri_x; g_work_y = pri_y; g_work_w = pri_w; g_work_h = pri_h;

    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(g_dpy, g_root, g_net_workarea, 0, 4, False, XA_CARDINAL,
                           &type, &fmt, &nitems, &after, &prop) == Success && prop && nitems >= 4) {
        unsigned long *vals = (unsigned long *)prop;
        int wx0 = (int)vals[0], wy0 = (int)vals[1];
        int wx1 = wx0 + (int)vals[2], wy1 = wy0 + (int)vals[3];
        if (wx0 > g_work_x) g_work_x = wx0;
        if (wy0 > g_work_y) g_work_y = wy0;
        int r = pri_x + pri_w;
        int b = pri_y + pri_h;
        if (wx1 < r) r = wx1;
        if (wy1 < b) b = wy1;
        if (r > g_work_x) g_work_w = r - g_work_x;
        if (b > g_work_y) g_work_h = b - g_work_y;
    }
    if (prop) XFree(prop);

    Atom a_client_list = XInternAtom(g_dpy, "_NET_CLIENT_LIST", False);
    Atom a_strut_partial = XInternAtom(g_dpy, "_NET_WM_STRUT_PARTIAL", False);
    prop = NULL;
    if (XGetWindowProperty(g_dpy, g_root, a_client_list, 0, 1024, False, XA_WINDOW,
                           &type, &fmt, &nitems, &after, &prop) == Success && prop && nitems > 0) {
        Window *wins = (Window *)prop;
        int wl = g_work_x, wt = g_work_y, wr = g_work_x + g_work_w, wb = g_work_y + g_work_h;
        for (unsigned long i = 0; i < nitems; i++) {
            Atom st; int sf; unsigned long sn = 0, sa = 0; unsigned char *sp = NULL;
            if (XGetWindowProperty(g_dpy, wins[i], a_strut_partial, 0, 12, False, XA_CARDINAL,
                                   &st, &sf, &sn, &sa, &sp) == Success && sp && sn >= 12) {
                unsigned long *s = (unsigned long *)sp;
                if (s[3] > 0 && (int)s[10] < pri_x + pri_w && (int)s[11] >= pri_x) {
                    int nb = g_scr_h - (int)s[3];
                    if (nb < wb && nb > pri_y) wb = nb;
                }
                if (s[2] > 0 && (int)s[8] < pri_x + pri_w && (int)s[9] >= pri_x) {
                    int nt = (int)s[2];
                    if (nt > wt && nt < pri_y + pri_h) wt = nt;
                }
                if (s[0] > 0 && (int)s[4] < pri_y + pri_h && (int)s[5] >= pri_y) {
                    int nl = (int)s[0];
                    if (nl > wl && nl < pri_x + pri_w) wl = nl;
                }
                if (s[1] > 0 && (int)s[6] < pri_y + pri_h && (int)s[7] >= pri_y) {
                    int nr = g_scr_w - (int)s[1];
                    if (nr < wr && nr > pri_x) wr = nr;
                }
            }
            if (sp) XFree(sp);
        }
        g_work_x = wl; g_work_y = wt; g_work_w = wr - wl; g_work_h = wb - wt;
        XFree(prop);
    }

    Atom res_mgr = XInternAtom(g_dpy, "RESOURCE_MANAGER", False);
    prop = NULL;
    if (XGetWindowProperty(g_dpy, g_root, res_mgr, 0, 65536, False, XA_STRING,
                           &type, &fmt, &nitems, &after, &prop) == Success && prop) {
        const char *p = strstr((const char *)prop, "Xft.dpi:");
        if (p) {
            double dpi = atof(p + 8);
            if (dpi >= 160.0) g_scale_pct = 180;
            else if (dpi >= 115.0) g_scale_pct = 140;
            else g_scale_pct = 100;
        }
        XFree(prop);
    }
    for (int i = 0; i < g_monitor_count; i++) {
        g_monitors[i].attributes.desktopScaleFactor = g_scale_pct;
        g_monitors[i].attributes.deviceScaleFactor = g_scale_pct;
    }

    /* Optional static 200x200 virtual parking monitor (mode=monitor): gives Windows a real
     * empty off-display area for cursor parking without creating any TOPMOST/LAYERED overlay
     * HWND and without altering primary/secondary monitor resolutions or maximize bounds. */
    g_park_mon_w = g_park_mon_h = 0;
    if (g_cursor_park_mode == NT_PARK_MONITOR) {
        if (g_monitor_count == 0) {
            memset(&g_monitors[0], 0, sizeof(g_monitors[0]));
            g_monitors[0].x = 0;
            g_monitors[0].y = 0;
            g_monitors[0].width = g_scr_w;
            g_monitors[0].height = g_scr_h;
            g_monitors[0].is_primary = 1;
            g_monitors[0].attributes.desktopScaleFactor = g_scale_pct;
            g_monitors[0].attributes.deviceScaleFactor = g_scale_pct;
            g_monitor_count = 1;
        }
        if (g_monitor_count < 16) {
            int max_x = g_monitors[0].x + g_monitors[0].width;
            int ref_y = g_monitors[0].y;
            for (int i = 1; i < g_monitor_count; i++) {
                int rx = g_monitors[i].x + g_monitors[i].width;
                if (rx > max_x) {
                    max_x = rx;
                    ref_y = g_monitors[i].y;
                }
            }
            rdpMonitor *pm = &g_monitors[g_monitor_count++];
            memset(pm, 0, sizeof(*pm));
            pm->x = max_x;
            pm->y = ref_y;
            pm->width = 200;
            pm->height = 200;
            pm->is_primary = 0;
            pm->attributes.desktopScaleFactor = g_scale_pct;
            pm->attributes.deviceScaleFactor = g_scale_pct;
            g_park_mon_x = max_x;
            g_park_mon_y = ref_y;
            g_park_mon_w = 200;
            g_park_mon_h = 200;
            g_park_x = max_x + 100;
            g_park_y = ref_y + 50;
            if (max_x + 200 > g_scr_w) g_scr_w = max_x + 200;
            if (ref_y + 200 > g_scr_h) g_scr_h = ref_y + 200;
            printf("[nt-rail] Virtual cursor-park monitor enabled at (%d,%d 200x200), park=(%d,%d)\n",
                   g_park_mon_x, g_park_mon_y, g_park_x, g_park_y);
        }
    }
    printf("[nt-rail] Host display=%dx%d (%d monitors), primary workarea=(%d,%d %dx%d), scale=%u%%, cursor_park=%s\n",
           g_scr_w, g_scr_h, g_monitor_count, g_work_x, g_work_y, g_work_w, g_work_h, g_scale_pct,
           g_cursor_park_mode == NT_PARK_MONITOR ? "monitor" :
           (g_cursor_park_mode == NT_PARK_WINDOW ? "window" : "none"));
    fflush(stdout);
}

void send_ewmh_maximized(RailWin *rw, int maximize) {
    if (!rw || !rw->xwin || rw->is_popup) return;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = rw->xwin;
    ev.xclient.message_type = g_net_wm_state;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = maximize ? 1 : 0;
    ev.xclient.data.l[1] = (long)g_net_wm_state_max_h;
    ev.xclient.data.l[2] = (long)g_net_wm_state_max_v;
    ev.xclient.data.l[3] = 1;
    telem("EWMH_SET_MAX wid=0x%x max=%d (wm_max=%d show=%u)",
          rw->windowId, maximize, rw->wm_maximized, rw->showState);
    XSendEvent(g_dpy, g_root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(g_dpy);
}

void log_wm_state_prop(RailWin *rw) {
    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    char buf[256] = "";
    size_t pos = 0;
    int has_max_h = 0, has_max_v = 0;
    if (XGetWindowProperty(g_dpy, rw->xwin, g_net_wm_state, 0, 32, False, XA_ATOM,
                           &type, &fmt, &nitems, &after, &prop) == Success && prop) {
        Atom *atoms = (Atom *)prop;
        for (unsigned long i = 0; i < nitems; i++) {
            if (atoms[i] == g_net_wm_state_max_h) has_max_h = 1;
            if (atoms[i] == g_net_wm_state_max_v) has_max_v = 1;
            if (pos + 32 < sizeof(buf)) {
                char *nm = XGetAtomName(g_dpy, atoms[i]);
                if (nm) {
                    const char *short_nm = strncmp(nm, "_NET_WM_STATE_", 14) == 0 ? nm + 14 : nm;
                    pos += (size_t)snprintf(buf + pos, sizeof(buf) - pos, "%s%s", i ? "," : "", short_nm);
                    XFree(nm);
                }
            }
        }
        XFree(prop);
    }
    int now_max = (has_max_h && has_max_v) ? 1 : 0;
    int prev_max = rw->wm_maximized;
    rw->wm_maximized = now_max;
    telem("X11_WM_STATE wid=0x%x states=[%s] wm_max=%d->%d desired_max=%d show=%u x11=(%d,%d %dx%d) local_mv=%d",
          rw->windowId, buf, prev_max, now_max, rw->desired_maximized, rw->showState,
          rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->in_local_move);

    if (now_max != rw->desired_maximized) {
        push_desired_geom(rw, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, now_max);
    }
}

void log_root_active_window(void) {
    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    Window active = None;
    if (XGetWindowProperty(g_dpy, g_root, g_net_active_window, 0, 1, False, XA_WINDOW,
                           &type, &fmt, &nitems, &after, &prop) == Success && prop && nitems >= 1) {
        active = *(Window *)prop;
    }
    if (prop) XFree(prop);
    RailWin *rw = active ? find_by_xwin(active) : NULL;
    g_active_is_rail = rw ? 1 : 0;
    if (rw) {
        telem("X11_ROOT_ACTIVE xwin=0x%lx -> RAIL wid=0x%x '%s'", (unsigned long)active, rw->windowId, rw->title);
    } else if (active) {
        char name[128] = "";
        unsigned char *np = NULL;
        unsigned long nn = 0, na = 0;
        if (XGetWindowProperty(g_dpy, active, g_net_wm_name, 0, 32, False, g_utf8_string,
                               &type, &fmt, &nn, &na, &np) == Success && np && nn > 0) {
            snprintf(name, sizeof(name), "%.*s", (int)(nn < 120 ? nn : 120), (char *)np);
            XFree(np);
        } else {
            char *xn = NULL;
            if (XFetchName(g_dpy, active, &xn) && xn) {
                snprintf(name, sizeof(name), "%s", xn);
                XFree(xn);
            }
        }
        telem("X11_ROOT_ACTIVE xwin=0x%lx -> EXT '%s'", (unsigned long)active, name);
    } else {
        telem("X11_ROOT_ACTIVE xwin=None");
    }
}

static uint32_t g_last_wm_zorder[MAX_RAIL_WINS];
static int      g_last_wm_zorder_cnt = 0;

void sync_rail_zorder_from_wm(void) {
    if (!g_dpy || g_net_client_list_stacking == None) return;
    Atom type = None;
    int fmt = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(g_dpy, g_root, g_net_client_list_stacking, 0, 1024, False, XA_WINDOW,
                           &type, &fmt, &nitems, &after, &prop) != Success || !prop) {
        return;
    }

    uint32_t order[MAX_RAIL_WINS];
    int cnt = 0;
    if (type == XA_WINDOW && fmt == 32) {
        const Window *wins = (const Window *)prop;
        for (unsigned long i = 0; i < nitems && cnt < MAX_RAIL_WINS; i++) {
            RailWin *rw = find_by_xwin(wins[i]);
            if (rw && !rw->is_popup && rw->mapped) {
                order[cnt++] = rw->windowId;
            }
        }
    }
    XFree(prop);

    if (cnt == g_last_wm_zorder_cnt &&
        (cnt == 0 || memcmp(order, g_last_wm_zorder, (size_t)cnt * sizeof(uint32_t)) == 0)) {
        return;
    }
    if (cnt > 0) memcpy(g_last_wm_zorder, order, (size_t)cnt * sizeof(uint32_t));
    g_last_wm_zorder_cnt = cnt;

    if (cnt == 0) return;
    telem("ZORDER_SYNC cnt=%d bottom=0x%x top=0x%x", cnt, order[0], order[cnt - 1]);
    /* Push bottom-to-top so Windows's Z-order becomes identical to Host WM's stacking order */
    for (int i = 0; i < cnt; i++) {
        send_mouse_event_fast((int)(int32_t)order[i], 0, NT_SHM_MOUSE_RAISE, 0);
    }
}

void free_win_image(RailWin *rw) {
    int any_busy = (rw->shm_busy[0] || rw->shm_busy[1]);
    if (any_busy) {
        XSync(g_dpy, False);
        rw->shm_busy[0] = rw->shm_busy[1] = 0;
    }
    for (int b = 0; b < 2; b++) {
        if (rw->ximg[b]) {
            if (rw->shm_attached[b]) {
                XShmDetach(g_dpy, &rw->shminfo[b]);
                shmdt(rw->shminfo[b].shmaddr);
                shmctl(rw->shminfo[b].shmid, IPC_RMID, 0);
                rw->shm_attached[b] = 0;
            }
            XDestroyImage(rw->ximg[b]);
            rw->ximg[b] = NULL;
        }
    }
    rw->cur_buf = 0;
    rw->num_bufs = 0;
    rw->img_w = rw->img_h = 0;
    rw->cap_w = rw->cap_h = 0;
}

static int alloc_one_ximg(RailWin *rw, int b, int alloc_w, int alloc_h) {
    Visual *vis = g_visual;
    int depth = g_depth;

    if (g_use_shm) {
        XImage *im = XShmCreateImage(g_dpy, vis, (unsigned)depth, ZPixmap, NULL,
                                     &rw->shminfo[b], (unsigned)alloc_w, (unsigned)alloc_h);
        if (im) {
            rw->shminfo[b].shmid = shmget(IPC_PRIVATE, (size_t)im->bytes_per_line * (size_t)im->height,
                                          IPC_CREAT | 0600);
            if (rw->shminfo[b].shmid >= 0) {
                rw->shminfo[b].shmaddr = im->data = (char *)shmat(rw->shminfo[b].shmid, 0, 0);
                if (rw->shminfo[b].shmaddr != (char *)-1) {
                    rw->shminfo[b].readOnly = False;
                    if (XShmAttach(g_dpy, &rw->shminfo[b])) {
                        XSync(g_dpy, False);
                        shmctl(rw->shminfo[b].shmid, IPC_RMID, 0);
                        rw->ximg[b] = im;
                        rw->shm_attached[b] = 1;
                        rw->shm_busy[b] = 0;
                        return 0;
                    }
                    shmdt(rw->shminfo[b].shmaddr);
                }
                shmctl(rw->shminfo[b].shmid, IPC_RMID, 0);
            }
            im->data = NULL;
            XDestroyImage(im);
        }
    }

    char *buf = (char *)calloc((size_t)alloc_w * (size_t)alloc_h, 4);
    if (!buf) return -1;
    rw->ximg[b] = XCreateImage(g_dpy, vis, (unsigned)depth, ZPixmap, 0, buf,
                               (unsigned)alloc_w, (unsigned)alloc_h, 32, alloc_w * 4);
    if (!rw->ximg[b]) { free(buf); return -1; }
    rw->shm_attached[b] = 0;
    rw->shm_busy[b] = 0;
    return 0;
}

int ensure_win_image(RailWin *rw, int w, int h) {
    if (w <= 0 || h <= 0) return -1;
    if (rw->ximg[0] && rw->cap_w >= w && rw->cap_h >= h) {
        rw->img_w = w;
        rw->img_h = h;
        return 0;
    }
    free_win_image(rw);

    int alloc_w = w;
    int alloc_h = h;
    int want_bufs = (!rw->is_popup && g_use_shm && g_shm_evt_base > 0) ? 2 : 1;
    if (!rw->is_popup) {
        int max_mw = g_work_w > 0 ? g_work_w : g_scr_w;
        int max_mh = g_work_h > 0 ? g_work_h : g_scr_h;
        for (int i = 0; i < g_monitor_count; i++) {
            if ((int)g_monitors[i].width  > max_mw) max_mw = (int)g_monitors[i].width;
            if ((int)g_monitors[i].height > max_mh) max_mh = (int)g_monitors[i].height;
        }
        if (alloc_w < max_mw) alloc_w = max_mw;
        if (alloc_h < max_mh) alloc_h = max_mh;
        if (alloc_w > max_mw) alloc_w = (alloc_w + 255) & ~255;
        if (alloc_h > max_mh) alloc_h = (alloc_h + 255) & ~255;
    } else {
        alloc_w = (alloc_w + 63) & ~63;
        alloc_h = (alloc_h + 63) & ~63;
    }

    if (alloc_one_ximg(rw, 0, alloc_w, alloc_h) < 0) return -1;
    rw->num_bufs = 1;
    if (want_bufs == 2 && alloc_one_ximg(rw, 1, alloc_w, alloc_h) == 0) {
        rw->num_bufs = 2;
    }
    rw->cur_buf = 0;
    rw->cap_w = alloc_w;
    rw->cap_h = alloc_h;
    rw->img_w = w;
    rw->img_h = h;
    return 0;
}

static void set_borderless(Window w) {
    struct {
        unsigned long flags, functions, decorations;
        long input_mode;
        unsigned long status;
    } hints = { 2, 0, 0, 0, 0 };
    XChangeProperty(g_dpy, w, g_motif_hints, g_motif_hints, 32, PropModeReplace,
                    (const unsigned char *)&hints, 5);
}

static void set_window_title(Window w, const char *title) {
    XStoreName(g_dpy, w, title);
    XChangeProperty(g_dpy, w, g_net_wm_name, g_utf8_string, 8, PropModeReplace,
                    (const unsigned char *)title, (int)strlen(title));
}

void record_srv_move(RailWin *rw, int x, int y, int w, int h) {
    int idx = rw->srv_hist_head & 15;
    rw->srv_hist_x[idx] = x;
    rw->srv_hist_y[idx] = y;
    rw->srv_hist_w[idx] = w;
    rw->srv_hist_h[idx] = h;
    rw->srv_hist_head = (rw->srv_hist_head + 1) & 15;
    if (rw->srv_hist_count < 16) rw->srv_hist_count++;
    if (rw->srv_echo_pending < 16) rw->srv_echo_pending++;
}

int match_srv_move_hist(const RailWin *rw, int x, int y, int w, int h, int *is_latest) {
    if (is_latest) *is_latest = 0;
    for (int i = 0; i < rw->srv_hist_count; i++) {
        int idx = (rw->srv_hist_head - 1 - i) & 15;
        if (rw->srv_hist_x[idx] == x && rw->srv_hist_y[idx] == y &&
            rw->srv_hist_w[idx] == w && rw->srv_hist_h[idx] == h) {
            if (is_latest && i == 0) *is_latest = 1;
            return 1;
        }
    }
    return 0;
}

void clear_srv_move_hist(RailWin *rw) {
    rw->srv_hist_count = 0;
    rw->srv_echo_pending = 0;
}

void paint_rail_win(RailWin *rw) {
    if (!rw->mapped || rw->vis_w <= 0 || rw->vis_h <= 0 || !g_ctx) return;

    /* Path 0: Zero-copy IVSHMEM-plain shared RAM */
    if (shm_agent_alive()) {
        for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
            if (g_shm_hdr->slots[i].hwnd == rw->windowId && g_shm_hdr->slots[i].seq >= 2) {
                if (paint_rail_win_from_shm(rw, i, 1)) return;
            }
        }
    }
    if (rw->shm_active_ms > 0 && (now_ms() - rw->shm_active_ms < 1500)) return;

    /* Path 1: HiDef RemoteApp / vsock per-HWND surface */
    pthread_mutex_lock(&g_surf_lock);
    HiDefSurf *sb = NULL;
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (g_surfs[i].in_use && g_surfs[i].windowId == rw->windowId && g_surfs[i].pixels && g_surfs[i].w > 0 && g_surfs[i].h > 0) {
            sb = &g_surfs[i];
            break;
        }
    }
    if (sb) {
        if (sb->from_vsock) {
            rw->vis_x = sb->win_x;
            rw->vis_y = sb->win_y;
        }
        int paint_w = rw->x11_w > 0 ? rw->x11_w : rw->vis_w;
        int paint_h = rw->x11_h > 0 ? rw->x11_h : rw->vis_h;
        if (ensure_win_image(rw, paint_w, paint_h) < 0) {
            pthread_mutex_unlock(&g_surf_lock);
            return;
        }
        int off_x = 0, off_y = 0;
        if (!sb->from_vsock && rw->margin_l > 0 && sb->w == paint_w + rw->margin_l + rw->margin_r) {
            off_x = rw->margin_l;
        }
        if (!sb->from_vsock && rw->margin_t > 0 && sb->h == paint_h + rw->margin_t + rw->margin_b) {
            off_y = rw->margin_t;
        }
        int has_any_alpha = 0, has_any_rgb = 0;
        if (sb->format != PIXEL_FORMAT_BGRX32) {
            int step_y = sb->h > 64 ? sb->h / 32 : 1;
            int step_x = sb->w > 64 ? sb->w / 32 : 1;
            for (int sy = 0; sy < sb->h && !has_any_alpha; sy += step_y) {
                const uint32_t *row = (const uint32_t *)(sb->pixels + (size_t)sy * (size_t)sb->w * 4);
                for (int sx = 0; sx < sb->w; sx += step_x) {
                    uint32_t px = row[sx];
                    if (px & 0xFF000000u) { has_any_alpha = 1; break; }
                    if (px & 0x00FFFFFFu) has_any_rgb = 1;
                }
            }
        } else {
            has_any_rgb = 1;
        }
        int force_opaque = (!has_any_alpha && has_any_rgb);

        if (!sb->logged_once) {
            sb->logged_once = 1;
            printf("[nt-rail] %s blit wid=0x%x surf=(%dx%d) fmt=0x%x win=(%dx%d) x11=(%dx%d)\n",
                   sb->from_vsock ? "VSOCK" : "HiDef",
                   rw->windowId, sb->w, sb->h, sb->format,
                   rw->win_w, rw->win_h, paint_w, paint_h);
            fflush(stdout);
        }
        int b = rw->cur_buf;
        if (rw->shm_attached[b] && rw->shm_busy[b]) {
            if (rw->num_bufs > 1 && rw->shm_attached[b ^ 1] && !rw->shm_busy[b ^ 1]) {
                b ^= 1;
            } else {
                XSync(g_dpy, False);
                rw->shm_busy[0] = rw->shm_busy[1] = 0;
            }
        }
        uint8_t *dst_base = (uint8_t *)rw->ximg[b]->data;
        int dst_stride = rw->ximg[b]->bytes_per_line;
        int src_stride = sb->w * 4;
        for (int y = 0; y < paint_h; y++) {
            int sy = off_y + y;
            uint8_t *dst_row = dst_base + (size_t)y * (size_t)dst_stride;
            if (sy < 0 || sy >= sb->h) {
                memset(dst_row, 0, (size_t)paint_w * 4);
                continue;
            }
            int cw = paint_w;
            if (off_x + cw > sb->w) cw = sb->w - off_x;
            if (cw > 0) {
                const uint32_t *srow = (const uint32_t *)(sb->pixels + (size_t)sy * (size_t)src_stride + (size_t)off_x * 4);
                uint32_t *drow = (uint32_t *)dst_row;
                if (force_opaque) {
                    for (int x = 0; x < cw; x++) drow[x] = srow[x] | 0xFF000000u;
                } else {
                    memcpy(drow, srow, (size_t)cw * 4);
                }
            }
            if (cw < paint_w) {
                memset(dst_row + (size_t)(cw > 0 ? cw : 0) * 4, 0, (size_t)(paint_w - (cw > 0 ? cw : 0)) * 4);
            }
        }
        pthread_mutex_unlock(&g_surf_lock);

        rw->cur_buf = b;
        if (rw->shm_attached[b]) {
            XShmPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                         (unsigned)rw->img_w, (unsigned)rw->img_h,
                         (g_shm_evt_base > 0) ? True : False);
            rw->shm_busy[b] = 1;
        } else {
            XPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                      (unsigned)rw->img_w, (unsigned)rw->img_h);
        }
        return;
    }
    pthread_mutex_unlock(&g_surf_lock);

    if (g_hidef_active || shm_agent_alive() || (g_ctx && g_ctx->gfx != NULL)) return;

    /* Path 2: Legacy/Win7 fallback — shared GDI desktop framebuffer */
    rdpGdi *gdi = g_ctx->common.context.gdi;
    if (!gdi || !gdi->primary_buffer) return;

    if (ensure_win_image(rw, rw->vis_w, rw->vis_h) < 0) return;

    pthread_mutex_lock(&g_gdi_lock);
    int gdi_w = (int)gdi->width;
    int gdi_h = (int)gdi->height;
    int gdi_stride = (int)gdi->stride;
    const uint8_t *src_base = (const uint8_t *)gdi->primary_buffer;
    int b = rw->cur_buf;
    if (rw->shm_attached[b] && rw->shm_busy[b]) {
        XSync(g_dpy, False);
        rw->shm_busy[0] = rw->shm_busy[1] = 0;
    }
    uint8_t *dst_base = (uint8_t *)rw->ximg[b]->data;
    int dst_stride = rw->ximg[b]->bytes_per_line;

    for (int y = 0; y < rw->vis_h; y++) {
        int sy = rw->vis_y + y;
        uint8_t *dst_row = dst_base + (size_t)y * (size_t)dst_stride;
        if (sy < 0 || sy >= gdi_h) {
            memset(dst_row, 0, (size_t)rw->vis_w * 4);
            continue;
        }
        int sx0 = rw->vis_x;
        int dx0 = 0;
        int cw = rw->vis_w;
        if (sx0 < 0) {
            dx0 = -sx0;
            cw += sx0;
            sx0 = 0;
            memset(dst_row, 0, (size_t)dx0 * 4);
        }
        if (sx0 + cw > gdi_w) {
            int over = (sx0 + cw) - gdi_w;
            cw -= over;
            if (cw < 0) cw = 0;
        }
        if (cw > 0) {
            const uint32_t *srow = (const uint32_t *)(src_base + (size_t)sy * (size_t)gdi_stride + (size_t)sx0 * 4);
            uint32_t *drow = (uint32_t *)(dst_row + (size_t)dx0 * 4);
            if (g_has_argb) {
                for (int x = 0; x < cw; x++) drow[x] = srow[x] | 0xFF000000u;
            } else {
                memcpy(drow, srow, (size_t)cw * 4);
            }
        }
    }
    pthread_mutex_unlock(&g_gdi_lock);

    if (rw->shm_attached[b]) {
        XShmPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                     (unsigned)rw->img_w, (unsigned)rw->img_h,
                     (g_shm_evt_base > 0) ? True : False);
        rw->shm_busy[b] = 1;
    } else {
        XPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                  (unsigned)rw->img_w, (unsigned)rw->img_h);
    }
}

void paint_all_windows(void) {
    for (int i = 0; i < g_win_count; i++) {
        paint_rail_win(g_wins[i]);
    }
    XFlush(g_dpy);
}

void start_ewmh_moveresize(RailWin *rw, int direction) {
    rw->local_move_dir = direction;
    rw->last_cfg_ms = now_ms();
    rw->last_ptr_poll_ms = rw->last_cfg_ms;
    Window rret, cret;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    XQueryPointer(g_dpy, g_root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);

    /* Always anchor _NET_WM_MOVERESIZE at the live pointer (rx, ry): if Windows
     * already moved the window (e.g. Win11 Explorer XAML titlebar) before
     * RAIL_LOCAL_MV arrived, stale btn1_down_rx/ry would offset KWin's grab point
     * by (-dx, -dy) and could land it directly on the X close button. */
    int grab_x = rx, grab_y = ry;

    telem("EWMH_MOVERESIZE_SEND wid=0x%x xwin=0x%lx dir=%d grab=(%d,%d) cur_ptr=(%d,%d) btn1=%d mask=0x%x x11=(%d,%d %dx%d) vis=(%d,%d %dx%d)",
          rw->windowId, (unsigned long)rw->xwin, direction, grab_x, grab_y, rx, ry,
          (mask & Button1Mask) ? 1 : 0, mask,
          rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
          rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h);

    /* Park Windows cursor while Host WM owns the move/resize according to --cursor-park mode */
    park_windows_cursor();

    XUngrabPointer(g_dpy, CurrentTime);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = rw->xwin;
    ev.xclient.message_type = g_net_wm_moveresize;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = grab_x;
    ev.xclient.data.l[1] = grab_y;
    ev.xclient.data.l[2] = (long)direction;
    ev.xclient.data.l[3] = 1;
    ev.xclient.data.l[4] = 1;
    XSendEvent(g_dpy, g_root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(g_dpy);
}

int border_resize_dir(const RailWin *rw, int x, int y) {
    if (rw->is_popup || !rw->is_resizable ||
        rw->showState == WINDOW_SHOW_MAXIMIZED || rw->wm_maximized) return -1;
    const int E = 6;
    int bw = rw->x11_w > 0 ? rw->x11_w : rw->vis_w;
    int bh = rw->x11_h > 0 ? rw->x11_h : rw->vis_h;
    int L = (x < E);
    int R = (x >= bw - E);
    int T = (y < E);
    int B = (y >= bh - E);
    if (T && L) return 0;
    if (T && R) return 2;
    if (B && R) return 4;
    if (B && L) return 6;
    if (T)      return 1;
    if (R)      return 3;
    if (B)      return 5;
    if (L)      return 7;
    return -1;
}

int rail_wmsz_to_ewmh(uint16_t type) {
    switch (type) {
        case RAIL_WMSZ_TOPLEFT:     return 0;
        case RAIL_WMSZ_TOP:         return 1;
        case RAIL_WMSZ_TOPRIGHT:    return 2;
        case RAIL_WMSZ_RIGHT:       return 3;
        case RAIL_WMSZ_BOTTOMRIGHT: return 4;
        case RAIL_WMSZ_BOTTOM:      return 5;
        case RAIL_WMSZ_BOTTOMLEFT:  return 6;
        case RAIL_WMSZ_LEFT:        return 7;
        case RAIL_WMSZ_MOVE:        return 8;
        default:                    return -1;
    }
}

void destroy_rail_win(uint32_t wid) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->windowId == wid) {
            RailWin *rw = g_wins[i];
            if (g_focused_rw == rw) g_focused_rw = NULL;
            if (g_ptr_locked_rw == rw) { XUngrabPointer(g_dpy, CurrentTime); g_ptr_locked_rw = NULL; }
            if (rw->xic) { XDestroyIC(rw->xic); rw->xic = NULL; }
            if (!rw->wl_blocked) {
                printf("[nt-rail] -Window 0x%x '%s'\n", rw->windowId, rw->title);
            }
            if (g_shm_hdr && !g_shutting_down && !g_reconnecting_state) {
                for (int k = 0; k < (int)NT_SHM_MAX_SLOTS; k++) {
                    if (g_shm_hdr->desired[k].hwnd == rw->windowId) {
                        g_shm_hdr->desired[k].gen = 0;
                        g_shm_hdr->desired[k].hwnd = 0;
                    }
                }
            }
            free_win_image(rw);
            if (rw->sync_counter) {
                if (rw->sync_pending) XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
                XSyncDestroyCounter(g_dpy, rw->sync_counter);
                rw->sync_counter = 0;
            }
            int was_child = rw->is_child_overlay;
            uint32_t owner_wid = rw->ownerWindowId;
            if (rw->gc) XFreeGC(g_dpy, rw->gc);
            if (rw->xwin) {
                /* Detach any composited child overlays before destroying parent X11 window */
                for (int k = 0; k < g_win_count; k++) {
                    if (g_wins[k] != rw && g_wins[k]->ownerWindowId == rw->windowId &&
                        g_wins[k]->is_child_overlay) {
                        g_wins[k]->parent_xwin = 0;
                        g_wins[k]->mapped = 0;
                        g_wins[k]->pending_map = 0;
                        g_wins[k]->is_child_overlay = 0;
                        g_wins[k]->awaiting_owner = 0;
                    }
                }
                rail_xdnd_on_window_destroyed(rw->xwin);
                XDestroyWindow(g_dpy, rw->xwin);
            }
            free(rw->icon_data);
            free(rw);
            for (int j = i; j < g_win_count - 1; j++) g_wins[j] = g_wins[j + 1];
            g_win_count--;
            g_vid_targets_dirty = 1;
            sync_xwin_map();
            if (was_child && owner_wid != 0) {
                RailWin *ow = find_by_wid(owner_wid);
                if (ow && ow->mapped) repaint_win_from_shm(ow);
            }
            XFlush(g_dpy);
            return;
        }
    }
}

static void compute_visible_rect(RailWin *rw) {
    rw->vis_x = rw->win_x;
    rw->vis_y = rw->win_y;
    rw->vis_w = rw->win_w;
    rw->vis_h = rw->win_h;
}

static int is_popup_like_style(const RailWin *rw) {
    int has_caption = ((rw->style & WS_CAPTION) == WS_CAPTION);
    return (((rw->style & WS_POPUP) && !has_caption) ||
            (rw->exStyle & WS_EX_TOOLWINDOW) ||
            (rw->exStyle & WS_EX_NOACTIVATE)) ? 1 : 0;
}

static int is_owned_layered_popup(const RailWin *rw) {
    if (!rw || rw->ownerWindowId == 0) return 0;
    if (!is_popup_like_style(rw)) return 0;
    /* Menus, flyouts, tooltips carry TOPMOST / TOOLWINDOW / NOACTIVATE and stay top-level popups.
     * Pure owned WS_POPUP | WS_EX_LAYERED overlays (e.g. WMP glass controls) belong to their owner. */
    if (rw->exStyle & (WS_EX_APPWINDOW | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return 0;
    if (rw->style & (WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) return 0;
    return (rw->exStyle & WS_EX_LAYERED) ? 1 : 0;
}

int should_be_child_overlay(const RailWin *rw, const RailWin *ow) {
    if (!is_owned_layered_popup(rw) || !ow) return 0;
    if (ow->is_popup || ow->vis_w <= 0 || ow->vis_h <= 0) return 0;
    /* Check invariant size containment instead of transient startup (x,y), which can race
     * by 1 frame when an app like WMP restores its saved position right after CreateWindow. */
    const int pad = 16;
    if (rw->vis_w <= ow->vis_w + pad && rw->vis_h <= ow->vis_h + pad) {
        return 1;
    }
    return 0;
}

static int should_be_override_redirect(const RailWin *rw) {
    if (!is_popup_like_style(rw)) return 0;
    if (rw->exStyle & WS_EX_APPWINDOW) return 0;
    if (rw->style & (WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)) return 0;
    if (((rw->style & WS_CAPTION) == WS_CAPTION) && !(rw->exStyle & WS_EX_NOACTIVATE)) return 0;
    if (is_owned_layered_popup(rw)) {
        const RailWin *ow = find_by_wid(rw->ownerWindowId);
        if (ow && should_be_child_overlay(rw, ow)) return 1;
    }
    return 1;
}

void sync_child_overlays_pos(RailWin *ow) {
    if (!ow || !ow->xwin) return;
    for (int i = 0; i < g_win_count; i++) {
        RailWin *c = g_wins[i];
        if (!c->is_child_overlay || c->parent_xwin != ow->xwin) continue;
        c->x11_x = ow->x11_x + c->rel_x;
        c->x11_y = ow->x11_y + c->rel_y;
    }
}

void sanitize_app_stem(const char *exe, char *stem, size_t stem_cap) {
    if (!stem || stem_cap == 0) return;
    if (!exe || !exe[0]) {
        snprintf(stem, stem_cap, "app");
        return;
    }
    size_t sl = strlen(exe);
    if (sl > 4 && strcasecmp(exe + sl - 4, ".exe") == 0) sl -= 4;
    size_t j = 0;
    for (size_t i = 0; i < sl && j + 1 < stem_cap; i++) {
        unsigned char c = (unsigned char)exe[i];
        stem[j++] = (isalnum(c) || c == '-' || c == '_') ? (char)tolower(c) : '-';
    }
    stem[j] = '\0';
    if (!stem[0]) snprintf(stem, stem_cap, "app");
}

int save_win_icon_png(const char *desktop_id, const unsigned long *icon_data,
                      size_t icon_len, char *out_path, size_t out_cap) {
    out_path[0] = '\0';
    if (!desktop_id || !desktop_id[0] || !icon_data || icon_len <= 2) return 0;
    unsigned int w = (unsigned int)icon_data[0];
    unsigned int h = (unsigned int)icon_data[1];
    if (w == 0 || h == 0 || w > 256 || h > 256 || 2u + (size_t)w * (size_t)h > icon_len) return 0;
    const char *home = getenv("HOME");
    if (!home || !home[0]) return 0;

    char d1[512], d2[512], d3[512], d4[512];
    snprintf(d1, sizeof(d1), "%s/.local", home);
    snprintf(d2, sizeof(d2), "%s/.local/share", home);
    snprintf(d3, sizeof(d3), "%s/.local/share/icons", home);
    snprintf(d4, sizeof(d4), "%s/.local/share/icons/nt-win", home);
    mkdir(d1, 0755); mkdir(d2, 0755); mkdir(d3, 0755); mkdir(d4, 0755);
    snprintf(out_path, out_cap, "%s/%s.png", d4, desktop_id);

    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", out_path, (int)getpid());
    FILE *fp = fopen(tmp, "wb");
    if (!fp) { out_path[0] = '\0'; return 0; }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png) png_destroy_write_struct(&png, info ? &info : NULL);
        fclose(fp);
        unlink(tmp);
        out_path[0] = '\0';
        return 0;
    }
    png_init_io(png, fp);
    png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    uint8_t *row = (uint8_t *)malloc((size_t)w * 4u);
    if (row) {
        for (unsigned int y = 0; y < h; y++) {
            const unsigned long *src = icon_data + 2 + (size_t)y * (size_t)w;
            for (unsigned int x = 0; x < w; x++) {
                uint32_t px = (uint32_t)src[x];
                row[x * 4 + 0] = (uint8_t)((px >> 16) & 0xFFu);
                row[x * 4 + 1] = (uint8_t)((px >>  8) & 0xFFu);
                row[x * 4 + 2] = (uint8_t)( px        & 0xFFu);
                row[x * 4 + 3] = (uint8_t)((px >> 24) & 0xFFu);
            }
            png_write_row(png, row);
        }
        free(row);
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    if (rename(tmp, out_path) != 0) {
        unlink(tmp);
        out_path[0] = '\0';
        return 0;
    }
    return 1;
}

int resolve_penguin_provider_bin(char *out, size_t out_sz) {
    if (!out || out_sz == 0) return 0;
    out[0] = '\0';
    const char *env = getenv("PENGUIN_PROVIDER_BIN");
    if (env && env[0] && access(env, X_OK) == 0) {
        snprintf(out, out_sz, "%s", env);
        return 1;
    }
    char self[512];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = '\0';
        char *slash = strrchr(self, '/');
        if (slash) {
            *slash = '\0';
            /* Check sibling PenguinTruck/penguin-providers or mono-repo sibling */
            static const char *const kRel[] = {
                "/../penguin-providers/penguin-provider",
                "/../../PenguinTruck/penguin-providers/penguin-provider",
                "/../../penguin-providers/penguin-provider",
                NULL
            };
            for (int i = 0; kRel[i]; i++) {
                char cand[768];
                snprintf(cand, sizeof(cand), "%s%s", self, kRel[i]);
                if (access(cand, X_OK) == 0) {
                    snprintf(out, out_sz, "%s", cand);
                    return 1;
                }
            }
        }
    }
    /* Fallback to PATH lookup via execvp("penguin-provider", ...) */
    snprintf(out, out_sz, "penguin-provider");
    return 1;
}

void dispatch_penguin_window_hint(Window xwin, const char *app_id, const char *display_name,
                                  const char *icon_path, int force) {
    if (!app_id || !app_id[0] || !display_name || !display_name[0]) return;
    char bin[768];
    if (!resolve_penguin_provider_bin(bin, sizeof(bin))) return;

    char xwin_str[32];
    snprintf(xwin_str, sizeof(xwin_str), "0x%lx", (unsigned long)xwin);

    /* Non-blocking double-fork so X11 render loop never stalls and no zombies accumulate */
    pid_t p1 = fork();
    if (p1 < 0) return;
    if (p1 == 0) {
        pid_t p2 = fork();
        if (p2 == 0) {
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            char *argv[14];
            int k = 0;
            argv[k++] = bin;
            argv[k++] = "window-hint";
            argv[k++] = "--xwin";
            argv[k++] = xwin_str;
            argv[k++] = "--app-id";
            argv[k++] = (char *)app_id;
            argv[k++] = "--name";
            argv[k++] = (char *)display_name;
            if (icon_path && icon_path[0]) {
                argv[k++] = "--icon";
                argv[k++] = (char *)icon_path;
            }
            if (force) {
                argv[k++] = "--force";
            }
            argv[k] = NULL;
            execvp(bin, argv);
            _exit(127);
        }
        _exit(0);
    }
    int st = 0;
    (void)waitpid(p1, &st, 0);
}

void sync_win_icon_and_desktop(RailWin *rw, int force_desktop) {
    if (!rw || !rw->xwin || rw->is_popup || !rw->desktop_id[0]) return;
    char icon_path[700] = "";
    if (rw->icon_data && rw->icon_len > 2) {
        /* Standard EWMH _NET_WM_ICON stays directly in nt-rail */
        XChangeProperty(g_dpy, rw->xwin, g_net_wm_icon, XA_CARDINAL, 32,
                        PropModeReplace, (const unsigned char *)rw->icon_data,
                        (int)rw->icon_len);
        if (strcmp(rw->desktop_id, "nt-win-nt-rail") != 0 &&
            save_win_icon_png(rw->desktop_id, rw->icon_data, rw->icon_len, icon_path, sizeof(icon_path))) {
            force_desktop = 1;
        }
    }
    /* Delegate DE-specific .desktop / _KDE_NET_WM_DESKTOP_FILE / _GTK_APPLICATION_ID to penguin-providers */
    dispatch_penguin_window_hint(rw->xwin, rw->desktop_id, rw->display_name, icon_path, force_desktop);
}

void apply_win_app_class(RailWin *rw) {
    if (!rw || !rw->xwin || rw->is_popup) return;
    char exe[48];
    lookup_hwnd_app_name(rw->windowId, exe, sizeof(exe));
    if (!exe[0]) snprintf(exe, sizeof(exe), "nt-rail");
    if (strcmp(rw->app_class, exe) == 0) return;

    char stem[48];
    sanitize_app_stem(exe, stem, sizeof(stem));
    snprintf(rw->desktop_id, sizeof(rw->desktop_id), "nt-win-%s", stem);

    if (strcmp(stem, "explorer") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "File Explorer");
    else if (strcmp(stem, "notepad") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Notepad");
    else if (strcmp(stem, "mspaint") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Paint");
    else if (strcmp(stem, "powershell") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Windows PowerShell");
    else if (strcmp(stem, "cmd") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Command Prompt");
    else {
        snprintf(rw->display_name, sizeof(rw->display_name), "%s", stem);
        rw->display_name[0] = (char)toupper((unsigned char)rw->display_name[0]);
    }

    int was_fallback = (strcmp(rw->app_class, "nt-rail") == 0 && strcmp(exe, "nt-rail") != 0);
    XClassHint ch = { .res_name = rw->desktop_id, .res_class = rw->desktop_id };
    XSetClassHint(g_dpy, rw->xwin, &ch);
    snprintf(rw->app_class, sizeof(rw->app_class), "%s", exe);
    sync_win_icon_and_desktop(rw, 0);
    if (was_fallback && rw->mapped && rw->embed_parent == None && !rw->is_child_overlay) {
        /* ICCCM 4.1.2.5: taskbars (KDE Plasma, GNOME Shell, Xfce, etc.) lock window grouping
         * from WM_CLASS at MapNotify time; re-withdraw+remap once when upgrading from the
         * generic nt-win-nt-rail fallback to the real app identity so icons split cleanly. */
        XWithdrawWindow(g_dpy, rw->xwin, DefaultScreen(g_dpy));
        XSync(g_dpy, False);
        XMapWindow(g_dpy, rw->xwin);
    }
    XFlush(g_dpy);
    maybe_attach_rail_embed(rw);
}

static int ci_contains_str(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static void attach_rail_win_embed(RailWin *rw, Window parent_xid, int w, int h) {
    if (!rw || !rw->xwin || parent_xid == None || w < 64 || h < 64) return;
    if (rw->embed_parent == parent_xid && rw->embed_w == w && rw->embed_h == h && rw->mapped) return;
    if (rw->mapped && rw->embed_parent != parent_xid) {
        XUnmapWindow(g_dpy, rw->xwin);
    }
    rw->embed_parent = parent_xid;
    rw->embed_w = w;
    rw->embed_h = h;
    rw->in_local_move = 0;
    rw->in_wm_grab = 0;
    rw->wm_maximized = 0;
    rw->pending_map = 0;
    rw->pending_map_activate = 0;

    XReparentWindow(g_dpy, rw->xwin, parent_xid, 0, 0);
    XMoveResizeWindow(g_dpy, rw->xwin, 0, 0, (unsigned)w, (unsigned)h);
    XMapWindow(g_dpy, rw->xwin);
    rw->mapped = 1;
    rw->x11_x = 0;
    rw->x11_y = 0;
    rw->x11_w = w;
    rw->x11_h = h;
    g_vid_targets_dirty = 1;

    int rx = g_work_x + 80, ry = g_work_y + 80;
    Window child = None;
    if (XTranslateCoordinates(g_dpy, parent_xid, g_root, 0, 0, &rx, &ry, &child)) {
        if (rx < g_work_x) rx = g_work_x;
        if (ry < g_work_y) ry = g_work_y;
    }
    push_desired_geom(rw, rx, ry, w, h, 0);
    paint_rail_win(rw);
    XFlush(g_dpy);
    printf("[nt-rail] Embedded wid=0x%x ('%s' / %s) into host widget 0x%lx (%dx%d)\n",
           rw->windowId, rw->title, rw->desktop_id, (unsigned long)parent_xid, w, h);
    fflush(stdout);
}

static int ci_match_pattern_list(const char *hay, const char *patterns) {
    if (!hay || !hay[0] || !patterns || !patterns[0]) return 0;
    const char *p = patterns;
    while (*p) {
        const char *bar = strchr(p, '|');
        size_t plen = bar ? (size_t)(bar - p) : strlen(p);
        if (plen > 0 && plen < 64) {
            char tok[64];
            memcpy(tok, p, plen);
            tok[plen] = '\0';
            if (ci_contains_str(hay, tok)) return 1;
        }
        if (!bar) break;
        p = bar + 1;
    }
    return 0;
}

int maybe_attach_rail_embed(RailWin *rw) {
    if (!rw || !rw->xwin || rw->is_popup || rw->is_child_overlay) return 0;
    if (g_embed_parent == None || !g_embed_class[0] || g_embed_w < 64 || g_embed_h < 64) return 0;
    if (rw->embed_parent == g_embed_parent) return 1;
    if (ci_match_pattern_list(rw->desktop_id, g_embed_class) ||
        ci_match_pattern_list(rw->app_class, g_embed_class) ||
        ci_match_pattern_list(rw->title, g_embed_class)) {
        attach_rail_win_embed(rw, g_embed_parent, g_embed_w, g_embed_h);
        return 1;
    }
    return 0;
}

int rail_embed_register(const char *wm_class, Window parent_xid, int w, int h) {
    if (!wm_class || !wm_class[0] || parent_xid == None || w < 64 || h < 64) return 0;
    snprintf(g_embed_class, sizeof(g_embed_class), "%s", wm_class);
    g_embed_parent = parent_xid;
    g_embed_w = w;
    g_embed_h = h;
    for (int i = 0; i < g_win_count; i++) {
        if (maybe_attach_rail_embed(g_wins[i])) break;
    }
    return 1;
}

int rail_embed_resize(Window parent_xid, int w, int h) {
    if (parent_xid == None || w < 64 || h < 64) return 0;
    if (g_embed_parent == parent_xid) {
        g_embed_w = w;
        g_embed_h = h;
    }
    int resized = 0;
    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (rw->embed_parent != parent_xid || !rw->xwin) continue;
        rw->embed_w = w;
        rw->embed_h = h;
        rw->x11_w = w;
        rw->x11_h = h;
        XMoveResizeWindow(g_dpy, rw->xwin, 0, 0, (unsigned)w, (unsigned)h);
        int tx = (rw->vis_x >= g_work_x) ? rw->vis_x : (g_work_x + 80);
        int ty = (rw->vis_y >= g_work_y) ? rw->vis_y : (g_work_y + 80);
        push_desired_geom(rw, tx, ty, w, h, 0);
        paint_rail_win(rw);
        resized = 1;
    }
    if (resized) XFlush(g_dpy);
    return 1;
}

int rail_embed_release(Window parent_xid) {
    if (parent_xid == None) return 0;
    if (g_embed_parent == parent_xid) {
        g_embed_parent = None;
        g_embed_class[0] = '\0';
        g_embed_w = 0;
        g_embed_h = 0;
    }
    int detached = 0;
    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (rw->embed_parent != parent_xid || !rw->xwin) continue;
        rw->embed_parent = None;
        rw->embed_w = 0;
        rw->embed_h = 0;
        rw->mapped = 0;
        XUnmapWindow(g_dpy, rw->xwin);
        XReparentWindow(g_dpy, rw->xwin, g_root, 0, 0);
        detached = 1;
        printf("[nt-rail] Detached embedded wid=0x%x from host widget 0x%lx\n",
               rw->windowId, (unsigned long)parent_xid);
        fflush(stdout);
    }
    if (detached) XSync(g_dpy, False);
    return 1;
}

#define NT_GEOM_CACHE_MAGIC   0x4E544743u /* "NTGC" */
#define NT_GEOM_CACHE_VERSION 1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t agent_pid;
    uint32_t count;
} GeomCacheHdr;

static SavedWinGeom g_restore_geoms[MAX_RAIL_WINS];
static int          g_restore_geom_count = 0;
static SavedWinGeom g_snap_geoms[MAX_RAIL_WINS];
static int          g_snap_geom_count = 0;

static void build_geom_cache_path(char *out, size_t out_sz) {
    const char *rdir = getenv("XDG_RUNTIME_DIR");
    if (!rdir || !rdir[0]) rdir = "/tmp";
    char key[48];
    rail_session_key(key, sizeof(key));
    snprintf(out, out_sz, "%s/nt-rail-geom-%s.dat", rdir, key);
}

static uint32_t current_shm_agent_pid(void) {
    if (!shm_agent_alive()) return 0;
    return __atomic_load_n(&g_shm_hdr->agent_pid, __ATOMIC_ACQUIRE);
}

void snapshot_live_win_geoms(void) {
    g_snap_geom_count = 0;
    for (int i = 0; i < g_win_count && g_snap_geom_count < MAX_RAIL_WINS; i++) {
        RailWin *rw = g_wins[i];
        if (!rw || !rw->xwin || rw->is_popup || rw->is_child_overlay) continue;
        if (rw->showState == WINDOW_SHOW_MINIMIZED) continue;
        if (rw->x11_w < 32 || rw->x11_h < 32) continue;
        if (rw->x11_x < -4000 || rw->x11_y < -4000) continue;
        SavedWinGeom *sg = &g_snap_geoms[g_snap_geom_count++];
        sg->hwnd = rw->windowId;
        sg->x = rw->x11_x;
        sg->y = rw->x11_y;
        sg->w = rw->x11_w;
        sg->h = rw->x11_h;
        sg->maximized = rw->wm_maximized ? 1 : 0;
        sg->valid = 1;
    }
}

int save_geom_cache_to_path(const char *path, uint32_t agent_pid) {
    if (!path || !path[0] || agent_pid == 0) return 0;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return 0;
    GeomCacheHdr hdr = {
        .magic = NT_GEOM_CACHE_MAGIC,
        .version = NT_GEOM_CACHE_VERSION,
        .agent_pid = agent_pid,
        .count = (uint32_t)g_snap_geom_count,
    };
    int ok = (fwrite(&hdr, sizeof(hdr), 1, fp) == 1);
    if (ok && g_snap_geom_count > 0) {
        ok = (fwrite(g_snap_geoms, sizeof(SavedWinGeom), (size_t)g_snap_geom_count, fp) ==
              (size_t)g_snap_geom_count);
    }
    fclose(fp);
    if (!ok || rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    chmod(path, 0600);
    return 1;
}

int load_geom_cache_from_path(const char *path, uint32_t expected_agent_pid) {
    g_restore_geom_count = 0;
    if (!path || !path[0] || expected_agent_pid == 0) return 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    GeomCacheHdr hdr;
    if (fread(&hdr, sizeof(hdr), 1, fp) != 1 ||
        hdr.magic != NT_GEOM_CACHE_MAGIC ||
        hdr.version != NT_GEOM_CACHE_VERSION ||
        hdr.agent_pid != expected_agent_pid ||
        hdr.count > MAX_RAIL_WINS) {
        fclose(fp);
        return 0;
    }
    if (hdr.count > 0 &&
        fread(g_restore_geoms, sizeof(SavedWinGeom), hdr.count, fp) != hdr.count) {
        fclose(fp);
        return 0;
    }
    fclose(fp);
    g_restore_geom_count = (int)hdr.count;
    return g_restore_geom_count;
}

void save_geom_cache_if_needed(int force) {
    if (!force) {
        if (!g_geom_cache_dirty) return;
        int64_t t = now_ms();
        /* Wait 3s after process start so initial windows finish consuming g_restore_geoms */
        if (g_t0_ms > 0 && (t - g_t0_ms) < 3000) return;
        if (g_last_geom_save_ms > 0 && (t - g_last_geom_save_ms) < 1500) return;
    }
    uint32_t pid = current_shm_agent_pid();
    if (pid == 0) return;
    snapshot_live_win_geoms();
    if (g_snap_geom_count == 0) return;
    char path[384];
    build_geom_cache_path(path, sizeof(path));
    if (save_geom_cache_to_path(path, pid)) {
        g_geom_cache_dirty = 0;
        g_last_geom_save_ms = now_ms();
    }
}

void load_geom_cache_for_host(void) {
    uint32_t pid = current_shm_agent_pid();
    if (pid == 0) return;
    char path[384];
    build_geom_cache_path(path, sizeof(path));
    int n = load_geom_cache_from_path(path, pid);
    if (n > 0) {
        printf("[nt-rail] Loaded %d cached window geometries for live session (agent_pid=%u)\n", n, pid);
        fflush(stdout);
    }
}

int take_saved_win_geom(uint32_t hwnd, int *x, int *y, int *w, int *h, int *maximized) {
    for (int i = 0; i < g_restore_geom_count; i++) {
        if (g_restore_geoms[i].valid && g_restore_geoms[i].hwnd == hwnd) {
            int sx = g_restore_geoms[i].x, sy = g_restore_geoms[i].y;
            int sw = g_restore_geoms[i].w, sh = g_restore_geoms[i].h;
            int smax = g_restore_geoms[i].maximized ? 1 : 0;
            g_restore_geoms[i].valid = 0;
            int max_w = (g_park_mon_w > 0 && g_park_mon_x > 0) ? g_park_mon_x : g_scr_w;
            if (sw < 32 || sh < 32 || sx < -sw + 32 || sx > max_w - 32 ||
                sy < -sh + 32 || sy > g_scr_h - 32) {
                return 0;
            }
            if (x) *x = sx;
            if (y) *y = sy;
            if (w) *w = sw;
            if (h) *h = sh;
            if (maximized) *maximized = smax;
            return 1;
        }
    }
    return 0;
}

void prune_stale_reconnecting_wins(void) {
    if (g_reconnect_prune_at_ms <= 0 || now_ms() < g_reconnect_prune_at_ms) return;
    g_reconnect_prune_at_ms = 0;
    for (int i = g_win_count - 1; i >= 0; i--) {
        if (g_wins[i]->reconnecting) {
            printf("[nt-rail] Pruning window 0x%x '%s' that closed while disconnected\n",
                   g_wins[i]->windowId, g_wins[i]->title);
            fflush(stdout);
            destroy_rail_win(g_wins[i]->windowId);
        }
    }
    save_geom_cache_if_needed(1);
}

void apply_win_create_update(const QueueEvt *ev) {
    RailWin *rw = find_by_wid(ev->windowId);
    int is_new = 0;

    if (!rw) {
        if (g_win_count >= MAX_RAIL_WINS) return;
        rw = (RailWin *)calloc(1, sizeof(RailWin));
        if (!rw) return;
        rw->windowId = ev->windowId;
        rw->cur_cursor_dir = -1;
        g_wins[g_win_count++] = rw;
        is_new = 1;
    }

    int was_reconnecting = rw->reconnecting;
    if (was_reconnecting) {
        rw->reconnecting = 0;
    }

    if (ev->fieldFlags & WINDOW_ORDER_FIELD_OWNER) rw->ownerWindowId = ev->ownerWindowId;
    if (ev->fieldFlags & WINDOW_ORDER_FIELD_STYLE) {
        rw->style = ev->style;
        rw->exStyle = ev->exStyle;
        rw->is_resizable = (rw->style & WS_THICKFRAME) ? 1 : 0;
    }
    if (ev->fieldFlags & WINDOW_ORDER_FIELD_SHOW) rw->showState = ev->showState;
    if (ev->fieldFlags & WINDOW_ORDER_FIELD_TITLE) {
        snprintf(rw->title, sizeof(rw->title), "%s", ev->title);
    }
    if (ev->fieldFlags & WINDOW_ORDER_FIELD_WND_OFFSET) {
        rw->win_x = ev->win_x;
        rw->win_y = ev->win_y;
    }
    if (ev->fieldFlags & WINDOW_ORDER_FIELD_WND_SIZE) {
        rw->win_w = ev->win_w;
        rw->win_h = ev->win_h;
    }
    if (ev->has_margins_x) {
        rw->margin_l = ev->margin_l;
        rw->margin_r = ev->margin_r;
        if (rw->showState != WINDOW_SHOW_MAXIMIZED && (ev->margin_l > 0 || ev->margin_r > 0)) {
            rw->norm_ml = ev->margin_l;
            rw->norm_mr = ev->margin_r;
            rw->has_norm_margins = 1;
        }
    }
    if (ev->has_margins_y) {
        rw->margin_t = ev->margin_t;
        rw->margin_b = ev->margin_b;
        if (rw->showState != WINDOW_SHOW_MAXIMIZED && (ev->margin_t > 0 || ev->margin_b > 0)) {
            rw->norm_mt = ev->margin_t;
            rw->norm_mb = ev->margin_b;
            rw->has_norm_margins = 1;
        }
    }
    if (ev->has_vis_info) {
        rw->has_vis_info = 1;
        rw->num_vis_rects = ev->num_vis_rects;
    }

    compute_visible_rect(rw);
    rw->is_popup = should_be_override_redirect(rw);

    int is_ghost_overlay =
        ((rw->exStyle & WS_EX_TRANSPARENT) &&
         ((rw->exStyle & WS_EX_NOACTIVATE) || (rw->exStyle & WS_EX_TOOLWINDOW) || (rw->exStyle & WS_EX_LAYERED))) ||
        (rw->is_popup && (rw->exStyle & WS_EX_LAYERED) && (rw->exStyle & WS_EX_TOOLWINDOW) &&
         rw->title[0] == '\0' && rw->vis_w >= 600 && rw->vis_h >= 200) ||
        (rw->is_popup && (rw->exStyle & WS_EX_LAYERED) && (rw->exStyle & WS_EX_NOACTIVATE) &&
         rw->title[0] == '\0' && (rw->vis_w <= 24 || rw->vis_h <= 24))
        ? 1 : 0;
    int should_hide = (rw->showState == WINDOW_HIDE) ||
                      (rw->vis_w < 2 || rw->vis_h < 2) ||
                      (rw->has_vis_info && rw->num_vis_rects == 0) ||
                      is_ghost_overlay ||
                      (strcmp(rw->title, "Program Manager") == 0);
    if (should_hide) {
        rw->wl_pending = 0;
        if (rw->pending_map) {
            rw->pending_map = 0;
            rw->pending_map_since_ms = 0;
            g_vid_targets_dirty = 1;
        }
        if (rw->is_child_overlay) {
            if (rw->mapped) {
                rw->mapped = 0;
                g_vid_targets_dirty = 1;
                RailWin *ow = find_by_wid(rw->ownerWindowId);
                if (ow && ow->mapped) { repaint_win_from_shm(ow); XFlush(g_dpy); }
            }
            return;
        }
        if (rw->xwin && rw->mapped) {
            if (rw->sync_pending && rw->sync_counter) {
                XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
                rw->sync_pending = 0;
            }
            XUnmapWindow(g_dpy, rw->xwin);
            rw->mapped = 0;
            g_vid_targets_dirty = 1;
            XFlush(g_dpy);
        }
        return;
    }

    int wl = whitelist_check_hwnd(rw);
    if (wl < 0) {
        rw->wl_pending = 0;
        rw->wl_blocked = 1;
        if (!rw->wl_blocked_logged) {
            rw->wl_blocked_logged = 1;
            printf("[nt-rail] Blocked non-whitelisted window 0x%x '%s'\n", rw->windowId, rw->title);
            fflush(stdout);
        }
        if (rw->pending_map) {
            rw->pending_map = 0;
            rw->pending_map_since_ms = 0;
            g_vid_targets_dirty = 1;
        }
        if (rw->is_child_overlay) {
            if (rw->mapped) {
                rw->mapped = 0;
                g_vid_targets_dirty = 1;
                RailWin *ow = find_by_wid(rw->ownerWindowId);
                if (ow && ow->mapped) { repaint_win_from_shm(ow); XFlush(g_dpy); }
            }
            return;
        }
        if (rw->xwin && rw->mapped) {
            XUnmapWindow(g_dpy, rw->xwin);
            rw->mapped = 0;
            g_vid_targets_dirty = 1;
            XFlush(g_dpy);
        }
        return;
    }
    if (wl == 0) {
        rw->wl_pending = 1;
        rw->wl_blocked = 0;
        if (shm_agent_alive()) {
            __atomic_store_n(&g_shm_hdr->whitelist.query_hwnd, rw->windowId, __ATOMIC_RELAXED);
            __atomic_add_fetch(&g_shm_hdr->whitelist.query_seq, 1u, __ATOMIC_RELEASE);
        }
        return;
    }
    rw->wl_pending = 0;
    rw->wl_blocked = 0;

    if (!rw->xwin && is_owned_layered_popup(rw)) {
        RailWin *ow = find_by_wid(rw->ownerWindowId);
        if (!ow || !ow->xwin) {
            /* Owner window hasn't been created yet (common on session reconnect); wait for it */
            rw->awaiting_owner = 1;
            return;
        }
        rw->awaiting_owner = 0;
    }

    if (was_reconnecting && rw->xwin && !rw->is_popup && !rw->is_child_overlay &&
        rw->showState != WINDOW_SHOW_MINIMIZED && rw->x11_w >= 32 && rw->x11_h >= 32) {
        /* Windows clamps windows onto a single headless display on RDP disconnect.
         * Keep the exact pre-sleep Linux X11 window position and snap Windows back! */
        printf("[nt-rail] Re-syncing preserved window 0x%x: win=(%d,%d %dx%d) -> linux=(%d,%d %dx%d) max=%d\n",
               rw->windowId, rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h,
               rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->wm_maximized);
        fflush(stdout);
        rw->vis_x = rw->x11_x;
        rw->vis_y = rw->x11_y;
        rw->vis_w = rw->x11_w;
        rw->vis_h = rw->x11_h;
        push_desired_geom(rw, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->wm_maximized);
        g_vid_targets_dirty = 1;
    }

    materialize_and_sync_win(rw, is_new || !rw->xwin, ev->fieldFlags);
}

static int has_ready_shm_or_hidef_frame(uint32_t wid) {
    if (shm_agent_alive()) {
        for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
            uint32_t s = __atomic_load_n(&g_shm_hdr->slots[i].seq, __ATOMIC_ACQUIRE);
            if (g_shm_hdr->slots[i].hwnd == wid && s >= 2 && !(s & 1u) &&
                g_shm_hdr->slots[i].width > 0 && g_shm_hdr->slots[i].height > 0) {
                return 1;
            }
        }
    }
    pthread_mutex_lock(&g_surf_lock);
    int has_surf = 0;
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (g_surfs[i].in_use && g_surfs[i].windowId == wid &&
            g_surfs[i].pixels && g_surfs[i].w > 0 && g_surfs[i].h > 0) {
            has_surf = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_surf_lock);
    return has_surf;
}

void map_rail_win_now(RailWin *rw) {
    if (!rw || !rw->xwin || rw->mapped) return;
    if (!rw->is_popup && !rw->is_child_overlay) {
        apply_win_app_class(rw);
    }
    if (maybe_attach_rail_embed(rw)) return;
    XMapWindow(g_dpy, rw->xwin);
    rw->mapped = 1;
    rw->pending_map = 0;
    rw->pending_map_since_ms = 0;
    g_vid_targets_dirty = 1;
    if (!rw->is_popup && !rw->is_child_overlay) g_geom_cache_dirty = 1;
    sync_xwin_map();
    if (rw->pending_map_activate) {
        rw->pending_map_activate = 0;
        XEvent aev;
        memset(&aev, 0, sizeof(aev));
        aev.xclient.type = ClientMessage;
        aev.xclient.window = rw->xwin;
        aev.xclient.message_type = g_net_active_window;
        aev.xclient.format = 32;
        aev.xclient.data.l[0] = 1;
        aev.xclient.data.l[1] = CurrentTime;
        XSendEvent(g_dpy, g_root, False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &aev);
    }
}

void flush_pending_maps(void) {
    int64_t t = now_ms();
    int any = 0;
    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (!rw->pending_map || !rw->xwin || rw->mapped) continue;
        int64_t limit_ms = rw->is_popup ? 250 : 1500;
        if (has_ready_shm_or_hidef_frame(rw->windowId) ||
            (rw->pending_map_since_ms > 0 && (t - rw->pending_map_since_ms) >= limit_ms)) {
            map_rail_win_now(rw);
            paint_rail_win(rw);
            any = 1;
        }
    }
    if (any) XFlush(g_dpy);
}

void materialize_and_sync_win(RailWin *rw, int is_new, uint32_t fieldFlags) {
    RailWin *ow_parent = (rw->ownerWindowId != 0) ? find_by_wid(rw->ownerWindowId) : NULL;

    /* Owned layered overlays inside their owner (e.g. WMP glass controls) are alpha-composited
     * directly onto the owner's XImage via Porter-Duff SRC_OVER instead of creating an X11
     * subwindow (which would punch alpha=0 holes through the parent!). */
    if (!rw->xwin && (rw->is_child_overlay ||
                      (ow_parent && ow_parent->xwin && should_be_child_overlay(rw, ow_parent)))) {
        int was_new_overlay = !rw->is_child_overlay;
        rw->is_child_overlay = 1;
        rw->is_popup = 1;
        rw->parent_xwin = ow_parent ? ow_parent->xwin : 0;
        rw->rel_x = ow_parent ? (rw->vis_x - ow_parent->vis_x) : 0;
        rw->rel_y = ow_parent ? (rw->vis_y - ow_parent->vis_y) : 0;
        rw->x11_x = ow_parent ? (ow_parent->x11_x + rw->rel_x) : rw->vis_x;
        rw->x11_y = ow_parent ? (ow_parent->x11_y + rw->rel_y) : rw->vis_y;
        rw->x11_w = rw->vis_w;
        rw->x11_h = rw->vis_h;
        if (!rw->mapped) {
            rw->mapped = 1;
            g_vid_targets_dirty = 1;
        }
        if (was_new_overlay) {
            printf("[nt-rail] +Window 0x%x (composited-overlay) (%d,%d %dx%d) show=%u st=0x%x ex=0x%x own=0x%x '%s'\n",
                   rw->windowId, rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h,
                   rw->showState, rw->style, rw->exStyle, rw->ownerWindowId, rw->title);
            fflush(stdout);
        }
        if (ow_parent && ow_parent->mapped) {
            repaint_win_from_shm(ow_parent);
            XFlush(g_dpy);
        }
        return;
    }

    if (!rw->xwin) {
        int restored_from_cache = 0;
        int rest_x = 0, rest_y = 0, rest_w = 0, rest_h = 0, rest_max = 0;
        int orig_vis_x = rw->vis_x, orig_vis_y = rw->vis_y, orig_vis_w = rw->vis_w, orig_vis_h = rw->vis_h;
        if (!rw->is_popup && !rw->is_child_overlay && rw->showState != WINDOW_SHOW_MINIMIZED &&
            take_saved_win_geom(rw->windowId, &rest_x, &rest_y, &rest_w, &rest_h, &rest_max)) {
            rw->vis_x = rest_x;
            rw->vis_y = rest_y;
            rw->vis_w = rest_w;
            rw->vis_h = rest_h;
            if (rest_max) rw->showState = WINDOW_SHOW_MAXIMIZED;
            restored_from_cache = 1;
        }
        XSetWindowAttributes swa;
        memset(&swa, 0, sizeof(swa));
        swa.event_mask = ExposureMask | StructureNotifyMask |
                         PointerMotionMask | ButtonPressMask | ButtonReleaseMask |
                         KeyPressMask | KeyReleaseMask | FocusChangeMask |
                         EnterWindowMask | LeaveWindowMask | PropertyChangeMask;
        swa.override_redirect = rw->is_popup ? True : False;
        swa.bit_gravity = NorthWestGravity;
        swa.background_pixmap = None;
        swa.border_pixel = 0;
        swa.colormap = g_colormap;

        unsigned long mask = CWEventMask | CWBitGravity | CWBackPixmap | CWBorderPixel | CWColormap |
                             (rw->is_popup ? CWOverrideRedirect : 0);
        rw->xwin = XCreateWindow(g_dpy, g_root, rw->vis_x, rw->vis_y,
                                 (unsigned)rw->vis_w, (unsigned)rw->vis_h, 0,
                                 g_depth, InputOutput,
                                 g_visual, mask, &swa);
        rw->gc = XCreateGC(g_dpy, rw->xwin, 0, NULL);
        if (rw->is_popup) {
            XChangeProperty(g_dpy, rw->xwin, g_net_wm_window_type, XA_ATOM, 32,
                            PropModeReplace, (const unsigned char *)&g_net_wm_type_popup, 1);
        } else {
            if (g_has_xsync) {
                XSyncValue zero;
                XSyncIntToValue(&zero, 0);
                rw->sync_counter = XSyncCreateCounter(g_dpy, zero);
                rw->sync_pending = 0;
                rw->sync_gen = 0;
                Atom protos[2] = { g_wm_delete, g_net_wm_sync_request };
                XSetWMProtocols(g_dpy, rw->xwin, protos, 2);
                XChangeProperty(g_dpy, rw->xwin, g_net_wm_sync_counter, XA_CARDINAL, 32,
                                PropModeReplace, (const unsigned char *)&rw->sync_counter, 1);
            } else {
                XSetWMProtocols(g_dpy, rw->xwin, &g_wm_delete, 1);
            }
            apply_win_app_class(rw);
            set_borderless(rw->xwin);
            int non_app_aux = (is_popup_like_style(rw) && !(rw->exStyle & WS_EX_APPWINDOW));
            int owned_dialog = (rw->ownerWindowId != 0 && !(rw->exStyle & WS_EX_APPWINDOW));
            if (non_app_aux || owned_dialog) {
                Atom wtype = non_app_aux ? g_net_wm_type_utility : g_net_wm_type_dialog;
                XChangeProperty(g_dpy, rw->xwin, g_net_wm_window_type, XA_ATOM, 32,
                                PropModeReplace, (const unsigned char *)&wtype, 1);
                Atom skip[2] = { g_net_wm_state_skip_tb, g_net_wm_state_skip_pg };
                XChangeProperty(g_dpy, rw->xwin, g_net_wm_state, XA_ATOM, 32,
                                PropModeReplace, (const unsigned char *)skip, 2);
                if (rw->exStyle & WS_EX_NOACTIVATE) {
                    XWMHints *wmh = XAllocWMHints();
                    if (wmh) {
                        wmh->flags = InputHint;
                        wmh->input = False;
                        XSetWMHints(g_dpy, rw->xwin, wmh);
                        XFree(wmh);
                    }
                }
            }
            XSizeHints *sh = XAllocSizeHints();
            if (sh) {
                sh->flags = USPosition | PPosition | USSize;
                sh->x = rw->vis_x;
                sh->y = rw->vis_y;
                sh->width = rw->vis_w;
                sh->height = rw->vis_h;
                XSetWMNormalHints(g_dpy, rw->xwin, sh);
                XFree(sh);
            }
            if (rw->ownerWindowId) {
                RailWin *ow = find_by_wid(rw->ownerWindowId);
                if (ow && ow->xwin) XSetTransientForHint(g_dpy, rw->xwin, ow->xwin);
            }
            rw->spot_x = -1;
            rw->spot_y = -1;
            create_xic_for_win(rw);
            rail_xdnd_register_window(g_dpy, rw->xwin);
        }
        rw->x11_x = rw->is_child_overlay && ow_parent ? (ow_parent->x11_x + rw->rel_x) : rw->vis_x;
        rw->x11_y = rw->is_child_overlay && ow_parent ? (ow_parent->x11_y + rw->rel_y) : rw->vis_y;
        rw->x11_w = rw->vis_w; rw->x11_h = rw->vis_h;
        rw->wm_x  = rw->x11_x; rw->wm_y  = rw->x11_y;
        rw->desired_maximized = (rw->showState == WINDOW_SHOW_MAXIMIZED) ? 1 : 0;
        if (g_shm_hdr) {
            for (uint32_t k = 0; k < NT_SHM_MAX_SLOTS; k++) {
                if (g_shm_hdr->desired[k].hwnd == rw->windowId) {
                    uint32_t g = __atomic_load_n(&g_shm_hdr->desired[k].gen, __ATOMIC_ACQUIRE);
                    rw->desired_gen = g;
                    rw->acked_gen = g;
                    break;
                }
            }
        }
        if (restored_from_cache) {
            printf("[nt-rail] Restored cached geometry wid=0x%x win=(%d,%d %dx%d) -> linux=(%d,%d %dx%d) max=%d\n",
                   rw->windowId, orig_vis_x, orig_vis_y, orig_vis_w, orig_vis_h,
                   rest_x, rest_y, rest_w, rest_h, rest_max);
            fflush(stdout);
            push_desired_geom(rw, rest_x, rest_y, rest_w, rest_h, rest_max);
        }
        printf("[nt-rail] +Window 0x%x %s (%d,%d %dx%d) show=%u st=0x%x ex=0x%x own=0x%x margins=(%d,%d,%d,%d) '%s'\n",
               rw->windowId, rw->is_child_overlay ? "(child-overlay)" : (rw->is_popup ? "(popup)" : ""),
               rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h, rw->showState, rw->style, rw->exStyle, rw->ownerWindowId,
               rw->margin_l, rw->margin_t, rw->margin_r, rw->margin_b, rw->title);
        fflush(stdout);

        /* Materialize any owned layered overlays that arrived before this owner window */
        if (!rw->is_popup) {
            for (int k = 0; k < g_win_count; k++) {
                RailWin *c = g_wins[k];
                if (c != rw && c->awaiting_owner && c->ownerWindowId == rw->windowId && !c->xwin) {
                    c->awaiting_owner = 0;
                    if (c->showState != WINDOW_HIDE && c->vis_w >= 2 && c->vis_h >= 2) {
                        materialize_and_sync_win(c, 1, WINDOW_ORDER_FIELD_TITLE | WINDOW_ORDER_FIELD_SHOW);
                    }
                }
            }
        }
    }

    if (!rw->is_popup && (fieldFlags & WINDOW_ORDER_FIELD_TITLE) && rw->title[0]) {
        set_window_title(rw->xwin, rw->title);
    }

    if (rw->showState == WINDOW_SHOW_MINIMIZED) {
        if (!rw->is_popup && rw->mapped) {
            XIconifyWindow(g_dpy, rw->xwin, g_screen);
            g_vid_targets_dirty = 1;
        }
    } else {
        int show_changed = (fieldFlags & WINDOW_ORDER_FIELD_SHOW) ? 1 : 0;
        if (show_changed) {
            g_vid_targets_dirty = 1;
        }
        if (!rw->mapped) {
            int want_activate = (is_new && !rw->is_popup && !is_popup_like_style(rw) && g_active_is_rail) ? 1 : 0;
            int wait_for_frame = (shm_agent_alive() || g_hidef_active || (g_ctx && g_ctx->gfx != NULL)) &&
                                 !has_ready_shm_or_hidef_frame(rw->windowId);
            if (wait_for_frame) {
                if (!rw->pending_map) {
                    rw->pending_map = 1;
                    rw->pending_map_since_ms = now_ms();
                    rw->pending_map_activate = want_activate;
                    g_vid_targets_dirty = 1;
                }
            } else {
                rw->pending_map_activate = want_activate;
                map_rail_win_now(rw);
            }
        }
        int in_flight = (rw->desired_gen > rw->acked_gen);
        int quiescent = (!rw->in_local_move && !in_flight && !rw->btn1_is_down);
        int suppress_geom = (!is_new && !quiescent);

        /* Titlebar double-click (WM_NCLBUTTONDBLCLK) fires on the 2nd ButtonPress while
         * btn1_is_down == 1; allow show_changed whenever not dragging and not in_flight. */
        if (!rw->is_popup && rw->embed_parent == None && (is_new || (!rw->in_local_move && !in_flight && show_changed))) {
            int win_max = (rw->showState == WINDOW_SHOW_MAXIMIZED) ? 1 : 0;
            if (win_max != rw->wm_maximized) {
                rw->desired_maximized = win_max;
                send_ewmh_maximized(rw, win_max);
            }
        }

        if (rw->embed_parent != None) {
            /* Natively embedded inside an external host widget (e.g. Qt QWidget):
             * always stay pinned at (0, 0) with the host container's physical size. */
            if (rw->embed_w >= 64 && rw->embed_h >= 64 &&
                (rw->x11_x != 0 || rw->x11_y != 0 || rw->x11_w != rw->embed_w || rw->x11_h != rw->embed_h)) {
                rw->x11_x = 0;
                rw->x11_y = 0;
                rw->x11_w = rw->embed_w;
                rw->x11_h = rw->embed_h;
                XMoveResizeWindow(g_dpy, rw->xwin, 0, 0,
                                  (unsigned)rw->embed_w, (unsigned)rw->embed_h);
            }
        } else if (rw->is_child_overlay && ow_parent && ow_parent->xwin) {
            int nrx = rw->vis_x - ow_parent->vis_x;
            int nry = rw->vis_y - ow_parent->vis_y;
            if (is_new || nrx != rw->rel_x || nry != rw->rel_y ||
                rw->vis_w != rw->x11_w || rw->vis_h != rw->x11_h) {
                rw->rel_x = nrx;
                rw->rel_y = nry;
                rw->x11_x = ow_parent->x11_x + nrx;
                rw->x11_y = ow_parent->x11_y + nry;
                rw->x11_w = rw->vis_w;
                rw->x11_h = rw->vis_h;
                XMoveResizeWindow(g_dpy, rw->xwin, nrx, nry,
                                  (unsigned)rw->vis_w, (unsigned)rw->vis_h);
            }
            if (rw->mapped) XRaiseWindow(g_dpy, rw->xwin);
        } else {
            int geom_diff = (is_new || rw->x11_x != rw->vis_x || rw->x11_y != rw->vis_y ||
                             rw->x11_w != rw->vis_w || rw->x11_h != rw->vis_h);
            if (!rw->is_popup && (geom_diff || show_changed)) {
                telem("RAIL_WND_UPD wid=0x%x flags=0x%x show=%u srv=(%d,%d %dx%d) x11=(%d,%d %dx%d) suppress=%d lmv=%d gen=%u/%u",
                      rw->windowId, fieldFlags, rw->showState,
                      rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h,
                      rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
                      suppress_geom, rw->in_local_move, rw->acked_gen, rw->desired_gen);
            }
            int size_diff = (rw->x11_w != rw->vis_w || rw->x11_h != rw->vis_h);
            int shm_owns_pos = (!is_new && !rw->is_popup && shm_agent_alive() && rw->shm_active_ms > 0 && !size_diff);
            if (!suppress_geom && geom_diff && !rw->wm_maximized && !shm_owns_pos) {
                if (!rw->is_popup) {
                    telem("X11_SRV_MOVERESIZE wid=0x%x (%d,%d %dx%d)->(%d,%d %dx%d)",
                          rw->windowId, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
                          rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h);
                }
                rw->x11_x = rw->vis_x; rw->x11_y = rw->vis_y;
                rw->x11_w = rw->vis_w; rw->x11_h = rw->vis_h;
                if (!rw->is_popup) record_srv_move(rw, rw->vis_x, rw->vis_y, rw->vis_w, rw->vis_h);
                XMoveResizeWindow(g_dpy, rw->xwin, rw->vis_x, rw->vis_y,
                                  (unsigned)rw->vis_w, (unsigned)rw->vis_h);
                sync_child_overlays_pos(rw);
            }
            if (rw->mapped && rw->is_popup && g_active_is_rail) XRaiseWindow(g_dpy, rw->xwin);
        }
        if (rw->mapped && !rw->is_popup && rw->embed_parent == None && g_cursor_park_mode == NT_PARK_MONITOR && g_park_mon_w > 0 &&
            rw->vis_x >= g_park_mon_x && rw->vis_x < g_park_mon_x + g_park_mon_w &&
            rw->vis_y >= g_park_mon_y && rw->vis_y < g_park_mon_y + g_park_mon_h) {
            /* Rescue any Windows window accidentally placed inside the 200x200 parking monitor */
            int nx = g_work_x + 80;
            int ny = g_work_y + 80;
            rw->x11_x = nx; rw->x11_y = ny;
            XMoveWindow(g_dpy, rw->xwin, nx, ny);
            push_desired_geom(rw, nx, ny, rw->x11_w, rw->x11_h, 0);
        }
        if (rw->mapped && (is_new || !shm_agent_alive() || rw->shm_active_ms == 0)) {
            paint_rail_win(rw);
        }
    }
    if (rw->mapped && rw->embed_parent == None) {
        maybe_attach_rail_embed(rw);
    }
    XFlush(g_dpy);
}

void apply_queued_events(void) {
    QueueEvt ev;
    while (dequeue_evt(&ev)) {
        switch (ev.type) {
            case QEVT_WIN_CREATE_UPDATE:
                apply_win_create_update(&ev);
                break;

            case QEVT_WIN_DELETE:
                if (!g_reconnecting_state) {
                    destroy_rail_win(ev.windowId);
                }
                break;

            case QEVT_WIN_ICON: {
                RailWin *rw = find_by_wid(ev.windowId);
                if (rw && !rw->is_popup && ev.icon_data && ev.icon_len > 2) {
                    unsigned int new_w = (unsigned int)ev.icon_data[0];
                    unsigned int old_w = (rw->icon_data && rw->icon_len > 2) ? (unsigned int)rw->icon_data[0] : 0;
                    if (!rw->icon_data || new_w >= old_w) {
                        free(rw->icon_data);
                        rw->icon_data = ev.icon_data;
                        rw->icon_len = ev.icon_len;
                        ev.icon_data = NULL;
                    }
                    if (rw->xwin) {
                        sync_win_icon_and_desktop(rw, 0);
                        XFlush(g_dpy);
                    }
                }
                free(ev.icon_data);
                break;
            }

            case QEVT_LOCAL_MOVESIZE: {
                RailWin *rw = find_by_wid(ev.windowId);
                if (!rw || !rw->xwin || rw->is_popup) break;
                Window rr, cr; int rx=0, ry=0, wx=0, wy=0; unsigned int m=0;
                XQueryPointer(g_dpy, g_root, &rr, &cr, &rx, &ry, &wx, &wy, &m);
                telem("RAIL_LOCAL_MV wid=0x%x start=%d type=%u ptr=(%d,%d) btn1=%d was_local_mv=%d",
                      rw->windowId, ev.is_move_start, ev.move_type, rx, ry,
                      (m & Button1Mask) ? 1 : 0, rw->in_local_move);
                g_drag_watch_until_ms = now_ms() + 1500;
                if (ev.is_move_start) {
                    if (rw->in_local_move) {
                        if (g_held_btns[1]) {
                            send_mouse_event_fast(rx, ry, NT_SHM_MOUSE_UP_NOMOVE, 1);
                            g_held_btns[1] = 0;
                        }
                        break;
                    }
                    if (!(m & Button1Mask)) {
                        telem("RAIL_LOCAL_MV_ABORT_LATE wid=0x%x ptr=(%d,%d) btn1=0", rw->windowId, rx, ry);
                        if (g_held_btns[1]) {
                            send_mouse_event_fast(rx, ry, NT_SHM_MOUSE_UP_NOMOVE, 1);
                            g_held_btns[1] = 0;
                        }
                        push_desired_geom(rw, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->wm_maximized);
                        break;
                    }
                    int dir = rail_wmsz_to_ewmh(ev.move_type);
                    if (dir >= 0) {
                        if (g_held_btns[1]) {
                            send_mouse_event_fast(rx, ry, NT_SHM_MOUSE_UP_NOMOVE, 1);
                            g_held_btns[1] = 0;
                        }
                        rw->in_local_move = 1;
                        start_ewmh_moveresize(rw, dir);
                    }
                } else {
                    if (!rw->in_local_move &&
                        (rw->vis_x != rw->x11_x || rw->vis_y != rw->x11_y ||
                         rw->vis_w != rw->x11_w || rw->vis_h != rw->x11_h)) {
                        push_desired_geom(rw, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->wm_maximized);
                    }
                }
                break;
            }

            case QEVT_MINMAX_INFO: {
                RailWin *rw = find_by_wid(ev.windowId);
                if (!rw || !rw->xwin || rw->is_popup) break;
                XSizeHints *sh = XAllocSizeHints();
                if (sh) {
                    long supplied = 0;
                    XGetWMNormalHints(g_dpy, rw->xwin, sh, &supplied);
                    /* Always preserve USPosition | PPosition so KWin honors restored placement on deferred map! */
                    sh->flags |= USPosition | PPosition | USSize;
                    sh->x = rw->x11_x;
                    sh->y = rw->x11_y;
                    sh->width = rw->x11_w;
                    sh->height = rw->x11_h;
                    int minw = ev.min_w - rw->margin_l - rw->margin_r;
                    int minh = ev.min_h - rw->margin_t - rw->margin_b;
                    int maxw = ev.max_w - rw->margin_l - rw->margin_r;
                    int maxh = ev.max_h - rw->margin_t - rw->margin_b;
                    if (minw > 0 && minh > 0) {
                        sh->flags |= PMinSize;
                        sh->min_width = minw;
                        sh->min_height = minh;
                    }
                    if (maxw > minw && maxh > minh && maxw < 16384 && maxh < 16384) {
                        sh->flags |= PMaxSize;
                        sh->max_width = maxw;
                        sh->max_height = maxh;
                    }
                    if (sh->flags) XSetWMNormalHints(g_dpy, rw->xwin, sh);
                    XFree(sh);
                    XFlush(g_dpy);
                }
                break;
            }

            case QEVT_MONITORED_DESKTOP: {
                if (g_active_is_rail) {
                    for (int i = (int)ev.num_zorder - 1; i >= 0; i--) {
                        RailWin *rw = find_by_wid(ev.zorder[i]);
                        if (rw && rw->xwin && rw->mapped && rw->is_popup) {
                            XRaiseWindow(g_dpy, rw->xwin);
                        }
                    }
                    XFlush(g_dpy);
                }
                break;
            }

            case QEVT_REPAINT:
                if (!shm_agent_alive()) paint_all_windows();
                break;

            case QEVT_SURF_REPAINT: {
                RailWin *rw = find_by_wid(ev.windowId);
                if (rw && rw->pending_map && rw->xwin && !rw->mapped) {
                    map_rail_win_now(rw);
                    paint_rail_win(rw);
                    XFlush(g_dpy);
                } else if (rw && rw->mapped && !(rw->shm_active_ms > 0 && shm_agent_alive())) {
                    paint_rail_win(rw);
                    XFlush(g_dpy);
                }
                break;
            }

            case QEVT_RECONNECTING:
                g_reconnecting_state = 1;
                g_reconnect_prune_at_ms = 0;
                save_geom_cache_if_needed(1);
                for (int i = 0; i < g_win_count; i++) {
                    g_wins[i]->reconnecting = 1;
                }
                break;

            case QEVT_RECONNECTED:
                g_reconnecting_state = 0;
                g_reconnect_prune_at_ms = now_ms() + 3000;
                g_vid_targets_dirty = 1;
                break;

            case QEVT_DISCONNECTED:
                save_geom_cache_if_needed(1);
                g_quit = 1;
                break;
        }
    }
}
