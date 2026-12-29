#include "rail_internal.h"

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
