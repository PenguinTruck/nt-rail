#include "rail_internal.h"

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
    static uint32_t s_last_active_rail_wid = 0;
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
    int prev_active_is_rail = g_active_is_rail;
    g_active_is_rail = rw ? 1 : 0;
    if (rw) {
        s_last_active_rail_wid = rw->windowId;
        telem("X11_ROOT_ACTIVE xwin=0x%lx -> RAIL wid=0x%x '%s'", (unsigned long)active, rw->windowId, rw->title);
    } else {
        if (prev_active_is_rail || s_last_active_rail_wid != 0) {
            /* Focus moved to a Linux window or desktop: deactivate Windows foreground window
             * cleanly (MS-RDPERP RAIL_ACTIVATE enabled=FALSE + SHM unfocus) just like native Win. */
            if (s_last_active_rail_wid != 0 && g_ctx && g_ctx->rail && g_ctx->rail->ClientActivate) {
                RAIL_ACTIVATE_ORDER act = { .windowId = s_last_active_rail_wid, .enabled = FALSE };
                (void)g_ctx->rail->ClientActivate(g_ctx->rail, &act);
            }
            send_mouse_event_fast(0, 0, NT_SHM_MOUSE_RAISE, 0);
            s_last_active_rail_wid = 0;
        }
        if (active) {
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
            if (g_hover_rw == rw) g_hover_rw = NULL;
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
    /* MS-RDPERP strips WS_CAPTION (0x00C00000) from Window Information Orders, so standard
     * Win32 MessageBox / #32770 dialogs arrive as WS_POPUP | WS_SYSMENU (0x80080000).
     * Treat WS_CAPTION / WS_SYSMENU / WS_DLGFRAME as real managed dialog chrome unless
     * explicitly marked TOOLWINDOW or NOACTIVATE. */
    int has_dialog_chrome = ((rw->style & WS_CAPTION) == WS_CAPTION) ||
                            ((rw->style & (WS_SYSMENU | WS_DLGFRAME)) != 0);
    return (((rw->style & WS_POPUP) && !has_dialog_chrome) ||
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
    if (((rw->style & WS_CAPTION) == WS_CAPTION || (rw->style & (WS_SYSMENU | WS_DLGFRAME))) &&
        !(rw->exStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return 0;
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
            /* Backfill WM_TRANSIENT_FOR for any owned dialogs that arrived before their owner */
            for (int i = 0; i < g_win_count; i++) {
                RailWin *ch = g_wins[i];
                if (ch && ch != rw && ch->ownerWindowId == rw->windowId &&
                    ch->xwin && !ch->is_popup && !ch->is_child_overlay) {
                    XSetTransientForHint(g_dpy, ch->xwin, rw->xwin);
                }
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
                if (rw && !rw->is_popup && !rw->icon_from_shm && ev.icon_data && ev.icon_len > 2) {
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
