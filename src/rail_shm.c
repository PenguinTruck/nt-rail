#include "rail_internal.h"

int shm_agent_alive(void) {
    if (!g_shm_hdr) return 0;
    if (__atomic_load_n(&g_shm_hdr->magic, __ATOMIC_ACQUIRE) != NT_SHM_MAGIC) return 0;
    uint32_t ver = __atomic_load_n(&g_shm_hdr->version, __ATOMIC_ACQUIRE);
    if (ver != NT_SHM_VERSION) {
        if (!g_shm_ver_warned) {
            g_shm_ver_warned = 1;
            fprintf(stderr, "[nt-rail] WARNING: IVSHMEM version mismatch (agent=v%u, client=v%u) — restart nt-rail-client!\n",
                    ver, NT_SHM_VERSION);
        }
        return 0;
    }
    return (__atomic_load_n(&g_shm_hdr->agent_pid, __ATOMIC_ACQUIRE) != 0);
}

void sync_xwin_map(void) {
    if (!g_xwin_map) return;
    uint32_t n = 0;
    for (int i = 0; i < g_win_count && n < NT_XWIN_MAP_MAX; i++) {
        if (!g_wins[i]->xwin || !g_wins[i]->mapped) continue;
        g_xwin_map->entries[n].hwnd  = g_wins[i]->windowId;
        g_xwin_map->entries[n].xwin  = (uint32_t)g_wins[i]->xwin;
        g_xwin_map->entries[n].x11_w = g_wins[i]->x11_w;
        g_xwin_map->entries[n].x11_h = g_wins[i]->x11_h;
        n++;
    }
    __atomic_store_n(&g_xwin_map->count, n, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_xwin_map->seq, 1u, __ATOMIC_RELEASE);
}

/* Premultiplied BGRA Porter-Duff SRC_OVER blend onto ARGB32 parent XImage */
void blend_premul_bgra_over_bgrx(uint8_t *dst_base, int dst_stride, int dst_w, int dst_h,
                                 const uint8_t *src_base, int src_stride, int src_w, int src_h,
                                 int off_x, int off_y) {
    if (!dst_base || !src_base || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) return;
    int y0 = off_y < 0 ? -off_y : 0;
    int x0 = off_x < 0 ? -off_x : 0;
    int y1 = src_h;
    if (off_y + y1 > dst_h) y1 = dst_h - off_y;
    int x1 = src_w;
    if (off_x + x1 > dst_w) x1 = dst_w - off_x;
    if (x0 >= x1 || y0 >= y1) return;

    for (int sy = y0; sy < y1; sy++) {
        const uint32_t *srow = (const uint32_t *)(src_base + (size_t)sy * (size_t)src_stride);
        uint32_t *drow = (uint32_t *)(dst_base + (size_t)(off_y + sy) * (size_t)dst_stride);
        for (int sx = x0; sx < x1; sx++) {
            uint32_t sp = srow[sx];
            uint32_t sa = sp >> 24;
            if (sa == 0) continue;
            int dx = off_x + sx;
            if (sa == 255u) {
                drow[dx] = sp;
            } else {
                uint32_t inv_a = 255u - sa;
                uint32_t dp = drow[dx];
                uint32_t sb = sp & 0xFFu, sg = (sp >> 8) & 0xFFu, sr = (sp >> 16) & 0xFFu;
                uint32_t db = dp & 0xFFu, dg = (dp >> 8) & 0xFFu, dr = (dp >> 16) & 0xFFu;
                uint32_t da = dp >> 24;
                uint32_t ob = sb + ((db * inv_a + 127u) / 255u);
                uint32_t og = sg + ((dg * inv_a + 127u) / 255u);
                uint32_t or_ = sr + ((dr * inv_a + 127u) / 255u);
                uint32_t oa = sa + ((da * inv_a + 127u) / 255u);
                if (ob > 255u) ob = 255u;
                if (og > 255u) og = 255u;
                if (or_ > 255u) or_ = 255u;
                if (oa > 255u) oa = 255u;
                drow[dx] = (oa << 24) | (or_ << 16) | (og << 8) | ob;
            }
        }
    }
}

static int has_mapped_child_overlays(uint32_t owner_wid) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->is_child_overlay && g_wins[i]->mapped &&
            g_wins[i]->ownerWindowId == owner_wid) {
            return 1;
        }
    }
    return 0;
}

static void composite_child_overlays(const RailWin *ow, int32_t ow_wx, int32_t ow_wy,
                                     uint8_t *dst_base, int dst_stride, int paint_w, int paint_h) {
    for (int i = 0; i < g_win_count; i++) {
        RailWin *c = g_wins[i];
        if (!c->is_child_overlay || !c->mapped || c->ownerWindowId != ow->windowId) continue;
        for (int k = 0; k < (int)NT_SHM_MAX_SLOTS; k++) {
            NtShmSlot *cs = &g_shm_hdr->slots[k];
            if (cs->hwnd != c->windowId) continue;
            for (int tries = 0; tries < 2; tries++) {
                uint32_t s1 = __atomic_load_n(&cs->seq, __ATOMIC_ACQUIRE);
                if (s1 == 0 || (s1 & 1u)) break;
                uint32_t cw = cs->width, ch = cs->height, cstr = cs->stride, coff = cs->data_offset;
                int32_t cwx = cs->win_x, cwy = cs->win_y;
                if (cw == 0 || ch == 0 || cw > 8192 || ch > 8192 ||
                    coff < NT_SHM_HEADER_BYTES || coff + (size_t)ch * cstr > NT_SHM_TOTAL_BYTES) {
                    break;
                }
                int ox = cwx - ow_wx;
                int oy = cwy - ow_wy;
                if (ox < -64 || ox > paint_w + 64 || oy < -64 || oy > paint_h + 64) {
                    ox = c->rel_x;
                    oy = c->rel_y;
                }
                blend_premul_bgra_over_bgrx(dst_base, dst_stride, paint_w, paint_h,
                                            g_shm_base + coff, (int)cstr, (int)cw, (int)ch,
                                            ox, oy);
                uint32_t s2 = __atomic_load_n(&cs->seq, __ATOMIC_ACQUIRE);
                if (s1 == s2) break;
            }
            break;
        }
    }
}

int repaint_win_from_shm(RailWin *rw) {
    if (!rw || !rw->xwin || !rw->mapped || !shm_agent_alive()) return 0;
    for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
        if (g_shm_hdr->slots[i].hwnd == rw->windowId) {
            return paint_rail_win_from_shm(rw, i, 1);
        }
    }
    return 0;
}

int paint_rail_win_from_shm(RailWin *rw, int slot_idx, int force_full) {
    if (!g_shm_hdr || !g_shm_base || !rw->mapped || !rw->xwin) return 0;
    NtShmSlot *slot = &g_shm_hdr->slots[slot_idx];

    for (int tries = 0; tries < 3; tries++) {
        uint32_t s1 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 == 0 || (s1 & 1u)) return 0;
        if (slot->hwnd != rw->windowId) return 0;

        uint32_t sw = slot->width;
        uint32_t sh = slot->height;
        uint32_t sstride = slot->stride;
        uint32_t doff = slot->data_offset;
        int32_t  wx = slot->win_x;
        int32_t  wy = slot->win_y;
        uint32_t dx = slot->dirty_x, dy = slot->dirty_y, dw = slot->dirty_w, dh = slot->dirty_h;

        if (sw == 0 || sh == 0 || sw > 8192 || sh > 8192 ||
            doff < NT_SHM_HEADER_BYTES || doff + (size_t)sh * sstride > NT_SHM_TOTAL_BYTES) {
            return 0;
        }

        uint32_t app_gen = __atomic_load_n(&slot->applied_gen, __ATOMIC_ACQUIRE);
        if (app_gen > rw->acked_gen) {
            rw->acked_gen = app_gen;
            telem("SHM_ACK_GEN wid=0x%x ack=%u/%u shm=(%d,%d %ux%u) x11=(%d,%d %dx%d)",
                  rw->windowId, rw->acked_gen, rw->desired_gen, wx, wy, sw, sh,
                  rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h);
        }

        if (!rw->in_local_move && rw->acked_gen >= rw->desired_gen) {
            if (rw->vis_x != wx || rw->vis_y != wy) {
                telem("SHM_POS wid=0x%x shm=(%d,%d %ux%u) prev_vis=(%d,%d) x11=(%d,%d %dx%d)",
                      rw->windowId, wx, wy, sw, sh, rw->vis_x, rw->vis_y,
                      rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h);
            }
            rw->vis_x = wx;
            rw->vis_y = wy;
        }
        rw->shm_active_ms = now_ms();

        int paint_w = rw->x11_w > 0 ? rw->x11_w : (int)sw;
        int paint_h = rw->x11_h > 0 ? rw->x11_h : (int)sh;

        /* Atomic Frame-to-Geometry Barrier: hold only on discrete maximize/restore
         * transitions or non-interactive sync-blocked resizes; during interactive
         * edge/corner resize, let every incoming WGC frame paint immediately so
         * KWin tracks the pointer at full refresh rate without 50ms freezes. */
        uint32_t wst = __atomic_load_n(&slot->win_state, __ATOMIC_ACQUIRE);
        int shm_max = (wst == NT_SHM_STATE_MAXIMIZED) ? 1 : 0;
        int state_mismatch = (rw->desired_maximized != shm_max);
        int size_mismatch  = (abs((int)sw - paint_w) > 4 || abs((int)sh - paint_h) > 4);
        int interactive_drag = (rw->in_local_move || rw->in_wm_grab);
        if (rw->desired_gen > rw->acked_gen && size_mismatch &&
            (state_mismatch || (!interactive_drag && rw->sync_pending))) {
            return 1;
        }

        /* Under WGC (capture_mode == 2), DWM already composites owned WS_EX_LAYERED
         * overlays (e.g. WMP glass transport bars) into the owner window's capture;
         * re-blending them in rail_shm.c doubles alpha and creates duplicate ghosts on resize. */
        int has_overlays = (!rw->is_popup && g_shm_hdr->capture_mode != 2 &&
                            has_mapped_child_overlays(rw->windowId)) ? 1 : 0;
        int seq_skipped = (rw->last_shm_seq == 0 || s1 != rw->last_shm_seq + 2u);
        int shm_resized = (rw->last_shm_w != (int)sw || rw->last_shm_h != (int)sh);
        int need_full = force_full || has_overlays || size_mismatch || seq_skipped || shm_resized ||
                        (!rw->ximg[0] || rw->img_w != paint_w || rw->img_h != paint_h);
        if (ensure_win_image(rw, paint_w, paint_h) < 0) return 0;

        if (!need_full && (dw == 0 || dh == 0)) {
            uint32_t s2 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
            if (s1 != s2) continue;
            rw->last_shm_seq = s1;
            int app_quiescent = (!rw->is_child_overlay && rw->embed_parent == None && !rw->in_local_move && !rw->in_wm_grab &&
                                 rw->desired_gen == rw->acked_gen && !rw->wm_maximized && shm_max == 0);
            if (app_quiescent && (wx != rw->x11_x || wy != rw->x11_y)) {
                rw->x11_x = wx;
                rw->x11_y = wy;
                if (!rw->is_popup) record_srv_move(rw, wx, wy, rw->x11_w, rw->x11_h);
                XMoveWindow(g_dpy, rw->xwin, wx, wy);
                sync_child_overlays_pos(rw);
                XFlush(g_dpy);
            }
            if (rw->sync_pending && rw->sync_counter && rw->acked_gen >= rw->sync_gen) {
                XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
                rw->sync_pending = 0;
                XFlush(g_dpy);
            }
            return 1;
        }

        /* Double-buffered async XShm: pick a free buffer without XSync! */
        int64_t ts0 = now_ms();
        int b = rw->cur_buf;
        if (rw->shm_attached[b] && rw->shm_busy[b]) {
            if (rw->num_bufs > 1 && rw->shm_attached[b ^ 1] && !rw->shm_busy[b ^ 1]) {
                b ^= 1;
                need_full = 1;
            } else {
                XSync(g_dpy, False);
                rw->shm_busy[0] = rw->shm_busy[1] = 0;
            }
        }
        int64_t ts1 = now_ms();

        int rx0 = need_full ? 0 : (int)dx;
        int ry0 = need_full ? 0 : (int)dy;
        int rx1 = need_full ? paint_w : (int)(dx + dw);
        int ry1 = need_full ? paint_h : (int)(dy + dh);
        if (rx0 < 0) rx0 = 0;
        if (ry0 < 0) ry0 = 0;
        if (rx1 > paint_w) rx1 = paint_w;
        if (ry1 > paint_h) ry1 = paint_h;
        if (rx1 <= rx0 || ry1 <= ry0) {
            rw->last_shm_seq = s1;
            return 1;
        }

        const uint8_t *src_base = g_shm_base + doff;
        uint8_t *dst_base = (uint8_t *)rw->ximg[b]->data;
        int dst_stride = rw->ximg[b]->bytes_per_line;

        /* WGC (capture_mode == 2) outputs real DWM premultiplied ARGB32 alpha for EVERY Win11
         * window: anti-aliased rounded corners + DirectComposition PopupHost context-menu shadows!
         * Guard against malformed non-premultiplied GDI frames (alpha=0 with non-zero RGB). */
        int keep_alpha = 0;
        if (g_has_argb) {
            if (rw->exStyle & 0x00080000u) {
                keep_alpha = 1;
            } else if (g_shm_hdr->capture_mode == 2) {
                uint32_t mid_px = *(const uint32_t *)(src_base + (size_t)(sh / 2u) * (size_t)sstride + (size_t)(sw / 2u) * 4u);
                int bad_zero_alpha = ((mid_px & 0xFF000000u) == 0u && (mid_px & 0x00FFFFFFu) != 0u);
                keep_alpha = bad_zero_alpha ? 0 : 1;
            }
        }
        int ext_sy = ((int)sh > 4) ? ((int)sh - 4) : ((int)sh - 1);
        int ext_sx = ((int)sw > 4) ? ((int)sw - 4) : ((int)sw - 1);
        for (int y = ry0; y < ry1; y++) {
            uint8_t *dst_row = dst_base + (size_t)y * (size_t)dst_stride;
            int sy = (y < (int)sh) ? y : ext_sy;
            const uint32_t *sfull = (const uint32_t *)(src_base + (size_t)sy * (size_t)sstride);
            int cw = rx1 - rx0;
            if (rx0 + cw > (int)sw) cw = (int)sw - rx0;
            uint32_t *drow = (uint32_t *)(dst_row + (size_t)rx0 * 4);
            if (cw > 0) {
                const uint32_t *srow = sfull + rx0;
                if (keep_alpha) {
                    memcpy(drow, srow, (size_t)cw * 4);
                } else {
                    for (int x = 0; x < cw; x++) drow[x] = srow[x] | 0xFF000000u;
                }
            }
            int done_w = cw > 0 ? cw : 0;
            if (rx0 + done_w < rx1) {
                uint32_t edge = (keep_alpha && rw->is_popup) ? 0u
                              : (keep_alpha ? sfull[ext_sx] : (sfull[ext_sx] | 0xFF000000u));
                uint32_t *tail = (uint32_t *)(dst_row + (size_t)(rx0 + done_w) * 4);
                int rem = rx1 - (rx0 + done_w);
                for (int x = 0; x < rem; x++) tail[x] = edge;
            }
        }
        int64_t ts2 = now_ms();

        uint32_t s2 = __atomic_load_n(&slot->seq, __ATOMIC_ACQUIRE);
        if (s1 != s2) continue;

        if (has_overlays) {
            composite_child_overlays(rw, wx, wy, dst_base, dst_stride, paint_w, paint_h);
        }

        rw->cur_buf      = b;
        rw->last_shm_seq = s1;
        rw->last_shm_w   = (int)sw;
        rw->last_shm_h   = (int)sh;

        if (!rw->shm_logged) {
            rw->shm_logged = 1;
            printf("[nt-rail] IVSHMEM zero-copy blit wid=0x%x mode=%s surf=(%ux%u) x11=(%dx%d) bufs=%d\n",
                   rw->windowId, (g_shm_hdr->capture_mode == 2 ? "WGC" : "GDI"),
                   sw, sh, paint_w, paint_h, rw->num_bufs);
            fflush(stdout);
        }

        int app_quiescent = (!rw->is_child_overlay && rw->embed_parent == None && !rw->in_local_move && !rw->in_wm_grab &&
                             rw->desired_gen == rw->acked_gen && !rw->wm_maximized && shm_max == 0);
        if (app_quiescent && (wx != rw->x11_x || wy != rw->x11_y)) {
            rw->x11_x = wx;
            rw->x11_y = wy;
            if (!rw->is_popup) record_srv_move(rw, wx, wy, rw->x11_w, rw->x11_h);
            XMoveWindow(g_dpy, rw->xwin, wx, wy);
            sync_child_overlays_pos(rw);
        }

        if (rw->shm_attached[b]) {
            XShmPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b],
                         rx0, ry0, rx0, ry0, (unsigned)(rx1 - rx0), (unsigned)(ry1 - ry0),
                         (g_shm_evt_base > 0) ? True : False);
            rw->shm_busy[b] = 1;
        } else {
            XPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b],
                      rx0, ry0, rx0, ry0, (unsigned)(rx1 - rx0), (unsigned)(ry1 - ry0));
        }
        if (rw->sync_pending && rw->sync_counter && rw->acked_gen >= rw->sync_gen) {
            XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
            rw->sync_pending = 0;
            telem("XSYNC_ACK wid=0x%x gen=%u/%u shm=(%ux%u)", rw->windowId, rw->acked_gen, rw->sync_gen, sw, sh);
        }
        int64_t ts3 = now_ms();
        if (ts3 - ts0 >= 20) {
            telem("SHM_BLIT_STALL wid=0x%x total=%lldms xsync=%lldms copy=%lldms put=%lldms rect=(%d,%d %dx%d) full=%d",
                  rw->windowId, (long long)(ts3 - ts0), (long long)(ts1 - ts0),
                  (long long)(ts2 - ts1), (long long)(ts3 - ts2),
                  rx0, ry0, rx1 - rx0, ry1 - ry0, need_full);
        }
        return 1;
    }
    return 0;
}

void poll_shm_frames(void) {
    if (g_shm_hdr) {
        if (__atomic_load_n(&g_shm_hdr->magic, __ATOMIC_ACQUIRE) != NT_SHM_MAGIC ||
            __atomic_load_n(&g_shm_hdr->version, __ATOMIC_ACQUIRE) != NT_SHM_VERSION) return;
    } else return;

    __atomic_add_fetch(&g_shm_hdr->client_heartbeat, 1u, __ATOMIC_RELAXED);
    static uint32_t s_last_agent_pid = 0;
    uint32_t cur_apid = __atomic_load_n(&g_shm_hdr->agent_pid, __ATOMIC_ACQUIRE);
    if (!g_shm_agent_announced || (cur_apid != 0 && cur_apid != s_last_agent_pid)) {
        g_shm_agent_announced = 1;
        s_last_agent_pid = cur_apid;
        printf("[nt-rail] IVSHMEM Windows agent detected (pid=%u, mode=%s)!\n",
               cur_apid, g_shm_hdr->capture_mode == 2 ? "WGC+SHM" : "GDI+SHM");
        fflush(stdout);
        whitelist_register_exe(g_app);
        g_shm_last_wl_seq = 0xFFFFFFFFu;
        g_shm_last_icon_seq = 0xFFFFFFFFu;
        g_vid_targets_dirty = 1;
    }

    uint32_t gseq = __atomic_load_n(&g_shm_hdr->global_frame_seq, __ATOMIC_ACQUIRE);
    int has_unpainted = 0;
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->pending_map || (g_wins[i]->mapped && g_wins[i]->shm_active_ms == 0)) {
            has_unpainted = 1;
            break;
        }
    }
    if (gseq == g_shm_last_global_seq && !has_unpainted) return;
    g_shm_last_global_seq = gseq;

    int painted = 0;
    for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
        uint32_t sseq = __atomic_load_n(&g_shm_hdr->slots[i].seq, __ATOMIC_ACQUIRE);
        if (sseq == 0 || (sseq & 1u)) continue;
        uint32_t wid = g_shm_hdr->slots[i].hwnd;
        if (!wid) continue;
        RailWin *rw = find_by_wid(wid);
        if (!rw || (!rw->mapped && !rw->pending_map)) continue;
        int need_initial = (rw->pending_map || rw->shm_active_ms == 0);
        if (!need_initial && sseq == g_shm_last_slot_seq[i]) continue;
        if (rw->is_child_overlay) {
            g_shm_last_slot_seq[i] = sseq;
            rw->shm_active_ms = now_ms();
            if (g_shm_hdr->capture_mode != 2) {
                RailWin *ow = find_by_wid(rw->ownerWindowId);
                if (ow && ow->mapped && repaint_win_from_shm(ow)) {
                    painted = 1;
                }
            }
            continue;
        }
        if (rw->pending_map) {
            if (g_shm_hdr->slots[i].width == 0 || g_shm_hdr->slots[i].height == 0) continue;
            map_rail_win_now(rw);
            if (paint_rail_win_from_shm(rw, i, 1)) {
                g_shm_last_slot_seq[i] = sseq;
                painted = 1;
            }
        } else if (paint_rail_win_from_shm(rw, i, 0)) {
            g_shm_last_slot_seq[i] = sseq;
            painted = 1;
        }
    }
    if (painted) XFlush(g_dpy);
}

void push_desired_geom(RailWin *rw, int x, int y, int w, int h, int maximized) {
    if (!rw || rw->is_popup || w <= 0 || h <= 0) return;
    clear_srv_move_hist(rw);
    rw->desired_maximized = maximized ? 1 : 0;
    rw->vis_x = x;
    rw->vis_y = y;

    if (shm_agent_alive()) {
        int slot = -1;
        for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
            uint32_t dh = g_shm_hdr->desired[i].hwnd;
            if (dh == rw->windowId) { slot = i; break; }
            if (slot < 0 && (dh == 0 || !find_by_wid(dh))) slot = i;
        }
        if (slot >= 0) {
            NtShmDesiredGeom *dg = &g_shm_hdr->desired[slot];
            uint32_t prev_gen = (dg->hwnd == rw->windowId)
                                ? __atomic_load_n(&dg->gen, __ATOMIC_ACQUIRE)
                                : 0u;
            uint32_t next_gen = rw->desired_gen + 1u;
            if (prev_gen >= next_gen) next_gen = prev_gen + 1u;
            if (next_gen == 0) next_gen = 1u;
            dg->hwnd  = rw->windowId;
            dg->x     = x;
            dg->y     = y;
            dg->w     = w;
            dg->h     = h;
            dg->flags = maximized ? NT_SHM_STATE_MAXIMIZED : NT_SHM_STATE_NORMAL;
            rw->desired_gen = next_gen;
            __atomic_store_n(&dg->gen, next_gen, __ATOMIC_RELEASE);
            g_geom_cache_dirty = 1;
            telem("SHM_PUSH_GEN wid=0x%x gen=%u (%d,%d %dx%d) max=%d",
                  rw->windowId, next_gen, x, y, w, h, maximized ? 1 : 0);
            return;
        }
    }

    /* Fallback when running without nt-shm-agent (pure RDP RAIL mode) */
    if (maximized) {
        if (rw->showState != WINDOW_SHOW_MAXIMIZED) send_rail_syscommand(rw->windowId, SC_MAXIMIZE);
    } else {
        if (rw->showState == WINDOW_SHOW_MAXIMIZED) send_rail_syscommand(rw->windowId, SC_RESTORE);
        send_rail_window_move(rw);
    }
}

void poll_shm_cursor(void) {
    if (!shm_agent_alive()) return;
    NtShmCursor *c = &g_shm_hdr->cursor;
    for (int tries = 0; tries < 3; tries++) {
        uint32_t s1 = __atomic_load_n(&c->seq, __ATOMIC_ACQUIRE);
        if (s1 == 0 || (s1 & 1u) || s1 == g_shm_last_cur_seq) return;

        uint32_t kind = c->kind;
        uint32_t cw = c->width, ch = c->height, hx = c->hot_x, hy = c->hot_y;
        uint32_t lock_hwnd = c->lock_hwnd;
        uint32_t px_buf[NT_CUR_MAX_DIM * NT_CUR_MAX_DIM];
        if (kind == NT_CUR_CUSTOM && cw > 0 && ch > 0 && cw <= NT_CUR_MAX_DIM && ch <= NT_CUR_MAX_DIM) {
            memcpy(px_buf, c->pixels, (size_t)cw * (size_t)ch * sizeof(uint32_t));
        }

        uint32_t s2 = __atomic_load_n(&c->seq, __ATOMIC_ACQUIRE);
        if (s1 != s2) continue;
        g_shm_last_cur_seq = s1;
        g_shm_lock_hwnd = lock_hwnd;
        if (lock_hwnd == 0) g_ptr_lock_user_escaped = 0;

        Cursor next_cur = None;
        if (kind == NT_CUR_HIDDEN) {
            next_cur = g_blank_cursor;
        } else if (kind == NT_CUR_ARROW) {
            next_cur = None;
        } else if (kind > NT_CUR_ARROW && kind < NT_CUR_STD_COUNT) {
            next_cur = g_std_cursors[kind];
        } else if (kind == NT_CUR_CUSTOM && cw > 0 && ch > 0 && cw <= NT_CUR_MAX_DIM && ch <= NT_CUR_MAX_DIM) {
            XcursorImage *img = XcursorImageCreate((int)cw, (int)ch);
            if (img) {
                img->xhot = (hx < cw) ? hx : 0;
                img->yhot = (hy < ch) ? hy : 0;
                memcpy(img->pixels, px_buf, (size_t)cw * (size_t)ch * sizeof(uint32_t));
                Cursor created = XcursorImageLoadCursor(g_dpy, img);
                XcursorImageDestroy(img);
                if (created != None) {
                    if (g_custom_cursor != None) XFreeCursor(g_dpy, g_custom_cursor);
                    g_custom_cursor = created;
                    next_cur = created;
                }
            }
        }
        g_win_cursor = next_cur;
        apply_win_cursor_to_all();
        update_pointer_lock();
        return;
    }
}

void whitelist_register_exe(const char *app_path) {
    if (!shm_agent_alive() || !app_path || !app_path[0]) return;
    const char *base = app_path;
    for (const char *p = app_path; *p; p++) {
        if (*p == '\\' || *p == '/') base = p + 1;
    }
    char lower[64];
    size_t i = 0;
    for (; base[i] && i + 1 < sizeof(lower); i++) {
        lower[i] = (char)tolower((unsigned char)base[i]);
    }
    lower[i] = '\0';
    if (!lower[0]) return;

    uint32_t cnt = __atomic_load_n(&g_shm_hdr->whitelist.exe_count, __ATOMIC_ACQUIRE);
    if (cnt > NT_WL_MAX_EXES) cnt = NT_WL_MAX_EXES;
    for (uint32_t k = 0; k < cnt; k++) {
        if (strcmp(g_shm_hdr->whitelist.exe_names[k], lower) == 0) return;
    }
    uint32_t idx = (cnt < NT_WL_MAX_EXES) ? cnt : (NT_WL_MAX_EXES - 1u);
    snprintf(g_shm_hdr->whitelist.exe_names[idx], sizeof(g_shm_hdr->whitelist.exe_names[idx]), "%s", lower);
    if (cnt < NT_WL_MAX_EXES) __atomic_store_n(&g_shm_hdr->whitelist.exe_count, cnt + 1u, __ATOMIC_RELEASE);
    __atomic_add_fetch(&g_shm_hdr->whitelist.exe_seq, 1u, __ATOMIC_RELEASE);
    printf("[nt-rail] Whitelisted RAIL app: %s\n", lower);
    fflush(stdout);
}

void lookup_hwnd_app_name(uint32_t wid, char *out, size_t cap) {
    out[0] = '\0';
    if (shm_agent_alive()) {
        uint32_t acnt = __atomic_load_n(&g_shm_hdr->whitelist.allowed_count, __ATOMIC_ACQUIRE);
        if (acnt > NT_WL_MAX_HWNDS) acnt = NT_WL_MAX_HWNDS;
        for (uint32_t i = 0; i < acnt; i++) {
            if (g_shm_hdr->whitelist.allowed_hwnds[i] == wid && g_shm_hdr->allowed_app_names[i][0]) {
                snprintf(out, cap, "%s", g_shm_hdr->allowed_app_names[i]);
                return;
            }
        }
    }
    const char *base = g_app;
    for (const char *p = g_app; *p; p++) {
        if (*p == '\\' || *p == '/') base = p + 1;
    }
    if (base[0]) {
        size_t i = 0;
        for (; base[i] && i + 1 < cap; i++) out[i] = (char)tolower((unsigned char)base[i]);
        out[i] = '\0';
    }
}

int whitelist_check_hwnd(const RailWin *rw) {
    if (g_allow_all || !shm_agent_alive()) return 1;
    if (rw->ownerWindowId != 0) {
        RailWin *ow = find_by_wid(rw->ownerWindowId);
        if (ow && !ow->wl_blocked && !ow->wl_pending) return 1;
    }
    uint32_t acnt = __atomic_load_n(&g_shm_hdr->whitelist.allowed_count, __ATOMIC_ACQUIRE);
    if (acnt > NT_WL_MAX_HWNDS) acnt = NT_WL_MAX_HWNDS;
    for (uint32_t i = 0; i < acnt; i++) {
        if (g_shm_hdr->whitelist.allowed_hwnds[i] == rw->windowId) return 1;
    }
    uint32_t bcnt = __atomic_load_n(&g_shm_hdr->whitelist.blocked_count, __ATOMIC_ACQUIRE);
    if (bcnt > NT_WL_MAX_HWNDS) bcnt = NT_WL_MAX_HWNDS;
    for (uint32_t i = 0; i < bcnt; i++) {
        if (g_shm_hdr->whitelist.blocked_hwnds[i] == rw->windowId) return -1;
    }
    return 0;
}

void poll_shm_whitelist(void) {
    if (!shm_agent_alive()) return;
    uint32_t vseq = __atomic_load_n(&g_shm_hdr->whitelist.verdict_seq, __ATOMIC_ACQUIRE);
    if (vseq == g_shm_last_wl_seq) return;
    g_shm_last_wl_seq = vseq;

    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (g_allow_all) {
            if (rw->xwin && !rw->is_popup) {
                apply_win_app_class(rw);
            }
            continue;
        }
        int v = whitelist_check_hwnd(rw);
        if (v < 0) {
            rw->wl_pending = 0;
            rw->wl_blocked = 1;
            if (!rw->wl_blocked_logged) {
                rw->wl_blocked_logged = 1;
                if (rw->title[0] != '\0') {
                    printf("[nt-rail] Blocked non-whitelisted window 0x%x '%s'\n", rw->windowId, rw->title);
                    fflush(stdout);
                }
            }
            if (rw->pending_map) {
                rw->pending_map = 0;
                rw->pending_map_since_ms = 0;
                g_vid_targets_dirty = 1;
            }
            if (rw->xwin && rw->mapped) {
                XUnmapWindow(g_dpy, rw->xwin);
                rw->mapped = 0;
                g_vid_targets_dirty = 1;
                XFlush(g_dpy);
            }
        } else if (v > 0 && rw->wl_pending) {
            rw->wl_pending = 0;
            rw->wl_blocked = 0;
            if (rw->showState != WINDOW_HIDE && rw->vis_w >= 2 && rw->vis_h >= 2) {
                materialize_and_sync_win(rw, !rw->xwin, WINDOW_ORDER_FIELD_TITLE | WINDOW_ORDER_FIELD_SHOW);
            }
        } else if (v > 0 && rw->xwin && !rw->is_popup) {
            apply_win_app_class(rw);
        }
    }
}

void poll_shm_icons(void) {
    if (!shm_agent_alive() || !g_shm_base) return;
    const NtShmIconTable *itbl = (const NtShmIconTable *)(g_shm_base + NT_ICON_SHM_OFFSET);
    if (__atomic_load_n(&itbl->magic, __ATOMIC_ACQUIRE) != NT_ICON_MAGIC ||
        __atomic_load_n(&itbl->version, __ATOMIC_ACQUIRE) != NT_ICON_VERSION) {
        return;
    }

    uint32_t gseq = __atomic_load_n(&itbl->global_seq, __ATOMIC_ACQUIRE);
    int any_missing = 0;
    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (rw->xwin && !rw->is_popup && !rw->is_child_overlay && !rw->icon_from_shm) {
            any_missing = 1;
            break;
        }
    }
    if (gseq == g_shm_last_icon_seq && !any_missing) return;
    g_shm_last_icon_seq = gseq;

    int updated = 0;
    for (int i = 0; i < (int)NT_SHM_MAX_SLOTS; i++) {
        const NtShmIconSlot *islot = &itbl->slots[i];
        for (int tries = 0; tries < 3; tries++) {
            uint32_t s1 = __atomic_load_n(&islot->seq, __ATOMIC_ACQUIRE);
            if (s1 == 0 || (s1 & 1u)) break;
            uint32_t wid = islot->hwnd;
            uint32_t w   = islot->width;
            uint32_t h   = islot->height;
            uint32_t hash = islot->hash;
            if (!wid || w == 0 || h == 0 || w > NT_ICON_DIM || h > NT_ICON_DIM) break;

            RailWin *rw = find_by_wid(wid);
            if (!rw || !rw->xwin || rw->is_popup || rw->is_child_overlay) break;
            if (rw->icon_from_shm && rw->icon_shm_hash == hash) break;

            size_t npix = (size_t)w * (size_t)h;
            uint32_t tmp[NT_ICON_MAX_PIXELS];
            memcpy(tmp, islot->pixels, npix * sizeof(uint32_t));
            uint32_t s2 = __atomic_load_n(&islot->seq, __ATOMIC_ACQUIRE);
            if (s1 != s2) continue;

            size_t ilen = 2u + npix;
            unsigned long *buf = (unsigned long *)malloc(ilen * sizeof(unsigned long));
            if (!buf) break;
            buf[0] = (unsigned long)w;
            buf[1] = (unsigned long)h;
            for (size_t p = 0; p < npix; p++) buf[2u + p] = (unsigned long)tmp[p];

            free(rw->icon_data);
            rw->icon_data = buf;
            rw->icon_len = ilen;
            rw->icon_from_shm = 1;
            rw->icon_shm_hash = hash;
            sync_win_icon_and_desktop(rw, 0);
            updated = 1;
            break;
        }
    }
    if (updated) XFlush(g_dpy);
}
