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
