#include "rail_internal.h"

/* ==================== FreeRDP 3 RAIL & Window Callbacks ==================== */

static void utf16_to_utf8(const RAIL_UNICODE_STRING *u, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!u || !u->string || u->length == 0) return;
    char *s = NULL;
    size_t len = 0;
    s = ConvertWCharNToUtf8Alloc(u->string, u->length / 2, &len);
    if (s) {
        strncpy(out, s, out_sz - 1);
        out[out_sz - 1] = '\0';
        free(s);
    }
}

static BOOL on_window_create_or_update(rdpContext *context, const WINDOW_ORDER_INFO *orderInfo,
                                       const WINDOW_STATE_ORDER *ws) {
    (void)context;
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_WIN_CREATE_UPDATE;
    ev.windowId = orderInfo->windowId;
    ev.fieldFlags = orderInfo->fieldFlags;
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_OWNER) ev.ownerWindowId = ws->ownerWindowId;
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_STYLE) {
        ev.style = ws->style;
        ev.exStyle = ws->extendedStyle;
    }
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_SHOW) ev.showState = ws->showState;
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_TITLE) utf16_to_utf8(&ws->titleInfo, ev.title, sizeof(ev.title));
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_WND_OFFSET) {
        ev.win_x = ws->windowOffsetX;
        ev.win_y = ws->windowOffsetY;
    }
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_WND_SIZE) {
        ev.win_w = (int)ws->windowWidth;
        ev.win_h = (int)ws->windowHeight;
    }
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_RESIZE_MARGIN_X) {
        ev.has_margins_x = 1;
        ev.margin_l = (int)ws->resizeMarginLeft;
        ev.margin_r = (int)ws->resizeMarginRight;
    }
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_RESIZE_MARGIN_Y) {
        ev.has_margins_y = 1;
        ev.margin_t = (int)ws->resizeMarginTop;
        ev.margin_b = (int)ws->resizeMarginBottom;
    }
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_VISIBILITY) {
        ev.has_vis_info = 1;
        ev.num_vis_rects = ws->numVisibilityRects;
    }
    enqueue_evt(&ev);
    return TRUE;
}

static BOOL on_window_delete(rdpContext *context, const WINDOW_ORDER_INFO *orderInfo) {
    (void)context;
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_WIN_DELETE;
    ev.windowId = orderInfo->windowId;
    enqueue_evt(&ev);
    return TRUE;
}

#define RAIL_ICON_CACHE_SIZE 256

typedef struct {
    int used;
    uint32_t cache_id;
    uint32_t cache_entry;
    unsigned long *argb;
    size_t count;
} RailIconCacheEntry;

static RailIconCacheEntry s_icon_cache[RAIL_ICON_CACHE_SIZE];
static size_t s_icon_cache_rr = 0;

void rail_icon_cache_put(uint32_t cache_id, uint32_t cache_entry,
                         const unsigned long *argb, size_t count) {
    if (!argb || count <= 2) return;
    size_t bytes = count * sizeof(unsigned long);
    unsigned long *copy = (unsigned long *)malloc(bytes);
    if (!copy) return;
    memcpy(copy, argb, bytes);

    int slot = -1;
    int free_slot = -1;
    for (int i = 0; i < RAIL_ICON_CACHE_SIZE; i++) {
        if (s_icon_cache[i].used &&
            s_icon_cache[i].cache_id == cache_id &&
            s_icon_cache[i].cache_entry == cache_entry) {
            slot = i;
            break;
        }
        if (!s_icon_cache[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (slot < 0) {
        if (free_slot >= 0) {
            slot = free_slot;
        } else {
            slot = (int)(s_icon_cache_rr % RAIL_ICON_CACHE_SIZE);
            s_icon_cache_rr++;
        }
    }
    free(s_icon_cache[slot].argb);
    s_icon_cache[slot].used = 1;
    s_icon_cache[slot].cache_id = cache_id;
    s_icon_cache[slot].cache_entry = cache_entry;
    s_icon_cache[slot].argb = copy;
    s_icon_cache[slot].count = count;
}

unsigned long *rail_icon_cache_get(uint32_t cache_id, uint32_t cache_entry,
                                   size_t *out_count) {
    if (out_count) *out_count = 0;
    for (int i = 0; i < RAIL_ICON_CACHE_SIZE; i++) {
        if (s_icon_cache[i].used &&
            s_icon_cache[i].cache_id == cache_id &&
            s_icon_cache[i].cache_entry == cache_entry &&
            s_icon_cache[i].argb &&
            s_icon_cache[i].count > 2) {
            size_t bytes = s_icon_cache[i].count * sizeof(unsigned long);
            unsigned long *copy = (unsigned long *)malloc(bytes);
            if (!copy) return NULL;
            memcpy(copy, s_icon_cache[i].argb, bytes);
            if (out_count) *out_count = s_icon_cache[i].count;
            return copy;
        }
    }
    return NULL;
}

void rail_icon_cache_clear(void) {
    for (int i = 0; i < RAIL_ICON_CACHE_SIZE; i++) {
        free(s_icon_cache[i].argb);
    }
    memset(s_icon_cache, 0, sizeof(s_icon_cache));
    s_icon_cache_rr = 0;
}

static BOOL on_window_icon(rdpContext *context, const WINDOW_ORDER_INFO *orderInfo,
                           const WINDOW_ICON_ORDER *wi) {
    (void)context;
    if (!wi || !wi->iconInfo || !wi->iconInfo->bitsColor) return TRUE;
    const ICON_INFO *ic = wi->iconInfo;
    if (ic->width == 0 || ic->height == 0 || ic->width > 128 || ic->height > 128) return TRUE;
    if (ic->bpp != 32 && ic->bpp != 24) return TRUE;

    size_t bpp_bytes = (size_t)(ic->bpp / 8);
    size_t min_stride = (size_t)ic->width * bpp_bytes;
    if (ic->cbBitsColor < min_stride * (size_t)ic->height) return TRUE;
    size_t color_stride = (size_t)ic->cbBitsColor / (size_t)ic->height;
    if (color_stride < min_stride) return TRUE;

    int has_mask = (ic->bitsMask && ic->cbBitsMask > 0);
    size_t mask_stride = has_mask ? ((size_t)ic->cbBitsMask / (size_t)ic->height) : 0;
    if (mask_stride == 0) has_mask = 0;

    size_t count = 2 + (size_t)ic->width * (size_t)ic->height;
    unsigned long *argb = (unsigned long *)malloc(count * sizeof(unsigned long));
    if (!argb) return TRUE;
    argb[0] = ic->width;
    argb[1] = ic->height;

    int any_alpha_nonzero = 0;
    for (uint32_t y = 0; y < ic->height; y++) {
        size_t src_y = (size_t)(ic->height - 1 - y);
        const uint8_t *row = ic->bitsColor + src_y * color_stride;
        const uint8_t *mrow = has_mask ? (ic->bitsMask + src_y * mask_stride) : NULL;
        for (uint32_t x = 0; x < ic->width; x++) {
            uint8_t b = row[x * bpp_bytes + 0];
            uint8_t g = row[x * bpp_bytes + 1];
            uint8_t r = row[x * bpp_bytes + 2];
            uint8_t a;
            if (ic->bpp == 32) {
                a = row[x * bpp_bytes + 3];
                if (a != 0) any_alpha_nonzero = 1;
            } else {
                if (mrow && (size_t)(x >> 3) < mask_stride) {
                    a = (mrow[x >> 3] & (0x80u >> (x & 7))) ? 0x00u : 0xFFu;
                } else {
                    a = 0xFFu;
                }
            }
            argb[2 + (size_t)y * ic->width + x] =
                ((unsigned long)a << 24) | ((unsigned long)r << 16) | ((unsigned long)g << 8) | b;
        }
    }

    if (ic->bpp == 32 && !any_alpha_nonzero && has_mask) {
        for (uint32_t y = 0; y < ic->height; y++) {
            size_t src_y = (size_t)(ic->height - 1 - y);
            const uint8_t *mrow = ic->bitsMask + src_y * mask_stride;
            for (uint32_t x = 0; x < ic->width; x++) {
                uint8_t a = ((size_t)(x >> 3) < mask_stride &&
                             (mrow[x >> 3] & (0x80u >> (x & 7)))) ? 0x00u : 0xFFu;
                size_t idx = 2 + (size_t)y * ic->width + x;
                argb[idx] = (argb[idx] & 0x00FFFFFFul) | ((unsigned long)a << 24);
            }
        }
    }

    if (ic->cacheId != 0xFFFFu) {
        rail_icon_cache_put(ic->cacheId, ic->cacheEntry, argb, count);
    }

    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_WIN_ICON;
    ev.windowId = orderInfo->windowId;
    ev.icon_data = argb;
    ev.icon_len = count;
    enqueue_evt(&ev);
    return TRUE;
}

static BOOL on_window_cached_icon(rdpContext *context, const WINDOW_ORDER_INFO *orderInfo,
                                  const WINDOW_CACHED_ICON_ORDER *wci) {
    (void)context;
    if (!wci) return TRUE;
    size_t count = 0;
    unsigned long *argb = rail_icon_cache_get(wci->cachedIcon.cacheId,
                                              wci->cachedIcon.cacheEntry, &count);
    if (!argb) return TRUE;

    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_WIN_ICON;
    ev.windowId = orderInfo->windowId;
    ev.icon_data = argb;
    ev.icon_len = count;
    enqueue_evt(&ev);
    return TRUE;
}

static BOOL on_monitored_desktop(rdpContext *context, const WINDOW_ORDER_INFO *orderInfo,
                                 const MONITORED_DESKTOP_ORDER *md) {
    (void)context;
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_MONITORED_DESKTOP;
    ev.fieldFlags = orderInfo->fieldFlags;
    if (orderInfo->fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_ACTIVE_WND) {
        ev.active_wnd = md->activeWindowId;
    }
    if ((orderInfo->fieldFlags & WINDOW_ORDER_FIELD_DESKTOP_ZORDER) && md->windowIds) {
        ev.num_zorder = md->numWindowIds < 64 ? md->numWindowIds : 64;
        for (uint32_t i = 0; i < ev.num_zorder; i++) ev.zorder[i] = md->windowIds[i];
    }
    enqueue_evt(&ev);
    return TRUE;
}

static int g_ever_connected = 0;
static int g_is_reconnect   = 0;

static UINT send_rail_init_sequence(RailClientContext *rail) {
    RAIL_HANDSHAKE_ORDER hs = { .buildNumber = 0x00001DB0 };
    UINT rc = rail->ClientHandshake(rail, &hs);
    if (rc != CHANNEL_RC_OK) return rc;

    RAIL_CLIENT_STATUS_ORDER cs;
    memset(&cs, 0, sizeof(cs));
    cs.flags = TS_RAIL_CLIENTSTATUS_ALLOWLOCALMOVESIZE |
               TS_RAIL_CLIENTSTATUS_AUTORECONNECT |
               TS_RAIL_CLIENTSTATUS_ZORDER_SYNC |
               TS_RAIL_CLIENTSTATUS_WINDOW_RESIZE_MARGIN_SUPPORTED |
               TS_RAIL_CLIENTSTATUS_HIGH_DPI_ICONS_SUPPORTED;
    rc = rail->ClientInformation(rail, &cs);
    if (rc != CHANNEL_RC_OK) return rc;

    RAIL_SYSPARAM_ORDER sp;
    memset(&sp, 0, sizeof(sp));
    sp.params = SPI_MASK_SET_WORK_AREA | SPI_MASK_SET_DRAG_FULL_WINDOWS;
    sp.dragFullWindows = TRUE;
    sp.workArea.left   = (UINT16)g_work_x;
    sp.workArea.top    = (UINT16)g_work_y;
    sp.workArea.right  = (UINT16)(g_work_x + g_work_w);
    sp.workArea.bottom = (UINT16)(g_work_y + g_work_h);
    rc = rail->ClientSystemParam(rail, &sp);
    if (rc != CHANNEL_RC_OK) return rc;

    g_got_handshake = 1;
    if (g_is_reconnect || !g_app[0]) {
        printf("[nt-rail] %s handshake OK -> attaching to existing Windows session\n",
               g_is_reconnect ? "Reconnect" : "Attach");
        fflush(stdout);
        if (g_is_reconnect) {
            QueueEvt ev;
            memset(&ev, 0, sizeof(ev));
            ev.type = QEVT_RECONNECTED;
            enqueue_evt(&ev);
        }
        return CHANNEL_RC_OK;
    }

    RAIL_EXEC_ORDER exec;
    memset(&exec, 0, sizeof(exec));
    exec.flags = TS_RAIL_EXEC_FLAG_EXPAND_WORKINGDIRECTORY | TS_RAIL_EXEC_FLAG_EXPAND_ARGUMENTS;
    exec.RemoteApplicationProgram = g_app;
    exec.RemoteApplicationArguments = g_cmd[0] ? g_cmd : NULL;
    printf("[nt-rail] Handshake OK -> launching RemoteApp: %s %s\n", g_app, g_cmd);
    fflush(stdout);
    return rail->ClientExecute(rail, &exec);
}

static UINT on_rail_handshake(RailClientContext *rail, const RAIL_HANDSHAKE_ORDER *hs) {
    (void)hs;
    return send_rail_init_sequence(rail);
}

static UINT on_rail_handshake_ex(RailClientContext *rail, const RAIL_HANDSHAKE_EX_ORDER *hs) {
    (void)hs;
    return send_rail_init_sequence(rail);
}

static UINT on_rail_exec_result(RailClientContext *rail, const RAIL_EXEC_RESULT_ORDER *res) {
    (void)rail;
    printf("[nt-rail] ServerExecuteResult: execResult=0x%x rawResult=0x%x\n",
           res->execResult, res->rawResult);
    fflush(stdout);
    return CHANNEL_RC_OK;
}

static UINT on_rail_local_movesize(RailClientContext *rail, const RAIL_LOCALMOVESIZE_ORDER *lms) {
    (void)rail;
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_LOCAL_MOVESIZE;
    ev.windowId = lms->windowId;
    ev.is_move_start = lms->isMoveSizeStart ? 1 : 0;
    ev.move_type = lms->moveSizeType;
    enqueue_evt(&ev);
    return CHANNEL_RC_OK;
}

static UINT on_rail_minmax_info(RailClientContext *rail, const RAIL_MINMAXINFO_ORDER *mm) {
    (void)rail;
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_MINMAX_INFO;
    ev.windowId = mm->windowId;
    ev.min_w = mm->minTrackWidth;
    ev.min_h = mm->minTrackHeight;
    ev.max_w = mm->maxTrackWidth;
    ev.max_h = mm->maxTrackHeight;
    enqueue_evt(&ev);
    return CHANNEL_RC_OK;
}

static UINT on_rail_noop_sysparam(RailClientContext *rail, const RAIL_SYSPARAM_ORDER *sp) {
    (void)rail; (void)sp; return CHANNEL_RC_OK;
}
static UINT on_rail_noop_langbar(RailClientContext *rail, const RAIL_LANGBAR_INFO_ORDER *lb) {
    (void)rail; (void)lb; return CHANNEL_RC_OK;
}
static UINT on_rail_noop_zorder(RailClientContext *rail, const RAIL_ZORDER_SYNC *z) {
    (void)rail; (void)z; return CHANNEL_RC_OK;
}

static BOOL on_begin_paint(rdpContext *context) {
    (void)context;
    pthread_mutex_lock(&g_gdi_lock);
    return TRUE;
}

static BOOL on_end_paint(rdpContext *context) {
    (void)context;
    pthread_mutex_unlock(&g_gdi_lock);
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_REPAINT;
    enqueue_evt(&ev);
    return TRUE;
}

static void copy_gfx_surface_locked(HiDefSurf *sb, const gdiGfxSurface *surf) {
    if (!surf || !surf->data || surf->width == 0 || surf->height == 0) return;
    int w = (int)(surf->mappedWidth > 0 && surf->mappedWidth <= surf->width ? surf->mappedWidth : surf->width);
    int h = (int)(surf->mappedHeight > 0 && surf->mappedHeight <= surf->height ? surf->mappedHeight : surf->height);
    size_t need = (size_t)w * (size_t)h * 4;
    if (sb->cap < need) {
        uint8_t *np = (uint8_t *)realloc(sb->pixels, need);
        if (!np) return;
        sb->pixels = np;
        sb->cap = need;
    }
    sb->w = w;
    sb->h = h;
    sb->format = surf->format;
    for (int y = 0; y < h; y++) {
        memcpy(sb->pixels + (size_t)y * (size_t)w * 4,
               surf->data + (size_t)y * (size_t)surf->scanline,
               (size_t)w * 4);
    }
}

static int has_fresh_vsock_surf_locked(uint32_t windowId) {
    int64_t now = now_ms();
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (g_surfs[i].in_use && g_surfs[i].windowId == windowId &&
            g_surfs[i].from_vsock && (now - g_surfs[i].last_vsock_ms < 2000)) {
            return 1;
        }
    }
    return 0;
}

static HiDefSurf *bind_hidef_surf_locked(uint16_t surfaceId, uint32_t windowId, int from_vsock) {
    HiDefSurf *sb = NULL;
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (!g_surfs[i].in_use) continue;
        if (from_vsock && g_surfs[i].from_vsock && g_surfs[i].windowId == windowId) {
            sb = &g_surfs[i];
        } else if (!from_vsock && !g_surfs[i].from_vsock && g_surfs[i].surfaceId == surfaceId) {
            sb = &g_surfs[i];
        } else if (windowId != 0 && g_surfs[i].windowId == windowId) {
            free(g_surfs[i].pixels);
            memset(&g_surfs[i], 0, sizeof(g_surfs[i]));
        }
    }
    if (!sb) {
        for (int i = 0; i < MAX_RAIL_WINS; i++) {
            if (!g_surfs[i].in_use) { sb = &g_surfs[i]; break; }
        }
    }
    if (sb) {
        if (!sb->in_use || sb->windowId != windowId || sb->from_vsock != from_vsock) sb->logged_once = 0;
        sb->in_use = 1;
        sb->surfaceId = surfaceId;
        sb->windowId = windowId;
        sb->from_vsock = from_vsock;
    }
    return sb;
}

static UINT on_gfx_map_window(RdpgfxClientContext *gfx, UINT16 surfaceId, UINT64 windowId) {
    g_hidef_active = 1;
    if (shm_agent_alive()) return CHANNEL_RC_OK;
    gdiGfxSurface *surf = (gdiGfxSurface *)gfx->GetSurfaceData(gfx, surfaceId);
    pthread_mutex_lock(&g_surf_lock);
    if (has_fresh_vsock_surf_locked((uint32_t)windowId)) {
        pthread_mutex_unlock(&g_surf_lock);
        return CHANNEL_RC_OK;
    }
    HiDefSurf *sb = bind_hidef_surf_locked(surfaceId, (uint32_t)windowId, 0);
    if (sb && surf) copy_gfx_surface_locked(sb, surf);
    pthread_mutex_unlock(&g_surf_lock);
    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_SURF_REPAINT;
    ev.windowId = (uint32_t)windowId;
    enqueue_evt(&ev);
    return CHANNEL_RC_OK;
}

static UINT on_gfx_unmap_window(RdpgfxClientContext *gfx, UINT64 windowId) {
    (void)gfx;
    pthread_mutex_lock(&g_surf_lock);
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (g_surfs[i].in_use && !g_surfs[i].from_vsock && g_surfs[i].windowId == (uint32_t)windowId) {
            free(g_surfs[i].pixels);
            memset(&g_surfs[i], 0, sizeof(g_surfs[i]));
        }
    }
    pthread_mutex_unlock(&g_surf_lock);
    return CHANNEL_RC_OK;
}

static UINT on_gfx_update_surface_area(RdpgfxClientContext *gfx, UINT16 surfaceId,
                                       UINT32 nrRects, const RECTANGLE_16 *rects) {
    (void)nrRects; (void)rects;
    if (shm_agent_alive()) return CHANNEL_RC_OK;
    gdiGfxSurface *surf = (gdiGfxSurface *)gfx->GetSurfaceData(gfx, surfaceId);
    if (!surf || !surf->windowMapped || !surf->data) return CHANNEL_RC_OK;
    uint32_t wid = (uint32_t)surf->windowId;

    pthread_mutex_lock(&g_surf_lock);
    if (has_fresh_vsock_surf_locked(wid)) {
        pthread_mutex_unlock(&g_surf_lock);
        return CHANNEL_RC_OK;
    }
    HiDefSurf *sb = bind_hidef_surf_locked(surfaceId, wid, 0);
    if (sb) copy_gfx_surface_locked(sb, surf);
    pthread_mutex_unlock(&g_surf_lock);

    QueueEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = QEVT_SURF_REPAINT;
    ev.windowId = wid;
    enqueue_evt(&ev);
    return CHANNEL_RC_OK;
}

/* ==================== Decoupled AF_VSOCK Video Plane (port 5556) ==================== */

static int vsock_write_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int vsock_read_all(int fd, void *buf, size_t len) {
    uint8_t *p = (uint8_t *)buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

void sync_video_targets_if_needed(void) {
    if (!g_vid_targets_dirty) return;
    g_vid_targets_dirty = 0;

    VidCmdTargets cmd;
    memset(&cmd, 0, sizeof(cmd));
    for (int i = 0; i < g_win_count && cmd.count < NT_VIDEO_MAX_TARGETS; i++) {
        if ((g_wins[i]->mapped || g_wins[i]->pending_map) &&
            g_wins[i]->showState != WINDOW_SHOW_MINIMIZED) {
            cmd.hwnds[cmd.count++] = g_wins[i]->windowId;
        }
    }

    if (g_shm_hdr) {
        uint32_t scnt = cmd.count < NT_SHM_MAX_SLOTS ? cmd.count : NT_SHM_MAX_SLOTS;
        int ssame = (scnt == g_shm_last_target_cnt &&
                     memcmp(cmd.hwnds, g_shm_last_target_hwnds, scnt * sizeof(uint32_t)) == 0);
        if (!ssame) {
            for (uint32_t i = 0; i < scnt; i++) {
                __atomic_store_n(&g_shm_hdr->target_hwnds[i], cmd.hwnds[i], __ATOMIC_RELAXED);
            }
            __atomic_store_n(&g_shm_hdr->target_count, scnt, __ATOMIC_RELEASE);
            __atomic_add_fetch(&g_shm_hdr->target_seq, 1u, __ATOMIC_RELEASE);
            g_shm_last_target_cnt = scnt;
            memcpy(g_shm_last_target_hwnds, cmd.hwnds, scnt * sizeof(uint32_t));
        }
    }

    pthread_mutex_lock(&g_vid_send_lock);
    int fd = g_vid_client_fd;
    if (fd >= 0) {
        int same = (cmd.count == g_last_sent_target_cnt &&
                    memcmp(cmd.hwnds, g_last_sent_targets, cmd.count * sizeof(uint32_t)) == 0);
        if (!same) {
            VidHeader hdr = {
                .type = VID_CMD_SET_TARGETS,
                .length = (uint32_t)(sizeof(uint32_t) + cmd.count * sizeof(uint32_t))
            };
            if (vsock_write_all(fd, &hdr, sizeof(hdr)) == 0 &&
                vsock_write_all(fd, &cmd, hdr.length) == 0) {
                g_last_sent_target_cnt = cmd.count;
                memcpy(g_last_sent_targets, cmd.hwnds, cmd.count * sizeof(uint32_t));
            }
        }
    }
    pthread_mutex_unlock(&g_vid_send_lock);
}

void *vsock_video_thread_proc(void *arg) {
    (void)arg;
    int srv = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (srv < 0) {
        fprintf(stderr, "[nt-rail] AF_VSOCK unavailable (%s), staying on RDPGFX\n", strerror(errno));
        return NULL;
    }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_vm sa;
    memset(&sa, 0, sizeof(sa));
    sa.svm_family = AF_VSOCK;
    sa.svm_cid = VMADDR_CID_ANY;
    sa.svm_port = NT_VIDEO_VSOCK_PORT;
    if (bind(srv, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(srv, 4) < 0) {
        fprintf(stderr, "[nt-rail] AF_VSOCK bind/listen port %d failed (%s), staying on RDPGFX\n",
                NT_VIDEO_VSOCK_PORT, strerror(errno));
        close(srv);
        return NULL;
    }
    printf("[nt-rail] Video plane listening on AF_VSOCK port %d\n", NT_VIDEO_VSOCK_PORT);
    fflush(stdout);

    uint8_t *rx_buf = NULL;
    size_t   rx_cap = 0;

    while (!g_quit) {
        struct pollfd pfd = { .fd = srv, .events = POLLIN };
        int pr = poll(&pfd, 1, 200);
        if (pr <= 0) continue;

        int cfd = accept(srv, NULL, NULL);
        if (cfd < 0) continue;

        printf("[nt-rail] Video plane connected via AF_VSOCK (port %d)!\n", NT_VIDEO_VSOCK_PORT);
        fflush(stdout);

        pthread_mutex_lock(&g_vid_send_lock);
        g_vid_client_fd = cfd;
        g_last_sent_target_cnt = 0xFFFFFFFFu;
        pthread_mutex_unlock(&g_vid_send_lock);
        g_vid_targets_dirty = 1;
        { char b = 1; ssize_t r = write(g_wake_pipe[1], &b, 1); (void)r; }

        while (!g_quit) {
            VidHeader hdr;
            if (vsock_read_all(cfd, &hdr, sizeof(hdr)) < 0) break;
            if (hdr.length > 64 * 1024 * 1024) break;
            if (hdr.length > rx_cap) {
                uint8_t *nb = (uint8_t *)realloc(rx_buf, hdr.length);
                if (!nb) break;
                rx_buf = nb;
                rx_cap = hdr.length;
            }
            if (hdr.length > 0 && vsock_read_all(cfd, rx_buf, hdr.length) < 0) break;

            if (hdr.type == VID_MSG_FRAME && hdr.length >= sizeof(VidMsgFrame)) {
                const VidMsgFrame *fm = (const VidMsgFrame *)rx_buf;
                const uint8_t *px = rx_buf + sizeof(VidMsgFrame);
                size_t px_len = hdr.length - sizeof(VidMsgFrame);
                if (fm->w > 0 && fm->h > 0 && fm->w <= 4096 && fm->h <= 4096 &&
                    fm->stride >= fm->w * 4 && px_len >= (size_t)fm->h * (size_t)fm->stride) {
                    pthread_mutex_lock(&g_surf_lock);
                    HiDefSurf *sb = bind_hidef_surf_locked(0xFFFF, fm->hwnd, 1);
                    if (sb) {
                        size_t need = (size_t)fm->w * (size_t)fm->h * 4;
                        if (sb->cap < need) {
                            uint8_t *np = (uint8_t *)realloc(sb->pixels, need);
                            if (np) { sb->pixels = np; sb->cap = need; }
                        }
                        if (sb->cap >= need) {
                            sb->win_x = fm->x;
                            sb->win_y = fm->y;
                            sb->w = (int)fm->w;
                            sb->h = (int)fm->h;
                            sb->format = PIXEL_FORMAT_BGRX32;
                            sb->last_vsock_ms = now_ms();
                            for (uint32_t y = 0; y < fm->h; y++) {
                                memcpy(sb->pixels + (size_t)y * fm->w * 4,
                                       px + (size_t)y * fm->stride,
                                       (size_t)fm->w * 4);
                            }
                        }
                    }
                    pthread_mutex_unlock(&g_surf_lock);

                    QueueEvt ev;
                    memset(&ev, 0, sizeof(ev));
                    ev.type = QEVT_SURF_REPAINT;
                    ev.windowId = fm->hwnd;
                    enqueue_evt(&ev);
                }
            }
        }

        pthread_mutex_lock(&g_vid_send_lock);
        g_vid_client_fd = -1;
        pthread_mutex_unlock(&g_vid_send_lock);
        close(cfd);

        pthread_mutex_lock(&g_surf_lock);
        for (int i = 0; i < MAX_RAIL_WINS; i++) {
            if (g_surfs[i].in_use && g_surfs[i].from_vsock) g_surfs[i].from_vsock = 0;
        }
        pthread_mutex_unlock(&g_surf_lock);
        printf("[nt-rail] Video plane disconnected (RDPGFX fallback active)\n");
        fflush(stdout);
    }

    free(rx_buf);
    close(srv);
    return NULL;
}

static void on_channel_connected(void *context, const ChannelConnectedEventArgs *e) {
    NtRailContext *ntc = (NtRailContext *)context;
    if (strcmp(e->name, RAIL_SVC_CHANNEL_NAME) == 0) {
        RailClientContext *rail = (RailClientContext *)e->pInterface;
        ntc->rail = rail;
        rail->custom = ntc;
        rail->ServerHandshake = on_rail_handshake;
        rail->ServerHandshakeEx = on_rail_handshake_ex;
        rail->ServerExecuteResult = on_rail_exec_result;
        rail->ServerLocalMoveSize = on_rail_local_movesize;
        rail->ServerMinMaxInfo = on_rail_minmax_info;
        rail->ServerSystemParam = on_rail_noop_sysparam;
        rail->ServerLanguageBarInfo = on_rail_noop_langbar;
        rail->ServerZOrderSync = on_rail_noop_zorder;
        printf("[nt-rail] RAIL virtual channel connected!\n");
        fflush(stdout);
    } else if (strcmp(e->name, RDPGFX_DVC_CHANNEL_NAME) == 0) {
        ntc->gfx = (RdpgfxClientContext *)e->pInterface;
        gdi_graphics_pipeline_init_ex(ntc->common.context.gdi, ntc->gfx,
                                      on_gfx_map_window,
                                      on_gfx_unmap_window,
                                      on_gfx_update_surface_area);
        printf("[nt-rail] RDPGFX HiDef per-window pipeline attached!\n");
        fflush(stdout);
    } else if (strcmp(e->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        nt_clip_attach((CliprdrClientContext *)e->pInterface);
    }
}

static BOOL on_pre_connect(freerdp *instance) {
    PubSub_SubscribeChannelConnected(instance->context->pubSub, on_channel_connected);
    return TRUE;
}

static BOOL on_desktop_resize(rdpContext *context) {
    rdpSettings *s = context->settings;
    UINT32 w = freerdp_settings_get_uint32(s, FreeRDP_DesktopWidth);
    UINT32 h = freerdp_settings_get_uint32(s, FreeRDP_DesktopHeight);
    pthread_mutex_lock(&g_gdi_lock);
    BOOL ok = gdi_resize(context->gdi, w, h);
    pthread_mutex_unlock(&g_gdi_lock);
    printf("[nt-rail] DesktopResize -> %ux%u (ok=%d)\n", w, h, ok);
    fflush(stdout);
    return ok;
}

static BOOL on_post_connect(freerdp *instance) {
    if (!gdi_init(instance, PIXEL_FORMAT_BGRA32)) {
        fprintf(stderr, "[nt-rail] gdi_init failed\n");
        return FALSE;
    }
    rdpUpdate *u = instance->context->update;
    u->BeginPaint    = on_begin_paint;
    u->EndPaint      = on_end_paint;
    u->DesktopResize = on_desktop_resize;

    rdpWindowUpdate *wu = u->window;
    wu->WindowCreate     = on_window_create_or_update;
    wu->WindowUpdate     = on_window_create_or_update;
    wu->WindowDelete     = on_window_delete;
    wu->WindowIcon       = on_window_icon;
    wu->WindowCachedIcon = on_window_cached_icon;
    wu->MonitoredDesktop = on_monitored_desktop;

    printf("[nt-rail] PostConnect OK (%ux%u BGRA32)\n",
           instance->context->gdi->width, instance->context->gdi->height);
    fflush(stdout);
    return TRUE;
}

static void on_post_disconnect(freerdp *instance) {
    NtRailContext *ntc = (NtRailContext *)instance->context;
    PubSub_UnsubscribeChannelConnected(instance->context->pubSub, on_channel_connected);
    nt_clip_detach();
    rail_icon_cache_clear();
    ntc->rail = NULL;
    if (ntc->gfx && instance->context->gdi) {
        gdi_graphics_pipeline_uninit(instance->context->gdi, ntc->gfx);
        ntc->gfx = NULL;
    }
    pthread_mutex_lock(&g_surf_lock);
    for (int i = 0; i < MAX_RAIL_WINS; i++) {
        if (g_surfs[i].in_use && !g_surfs[i].from_vsock) {
            free(g_surfs[i].pixels);
            memset(&g_surfs[i], 0, sizeof(g_surfs[i]));
        }
    }
    pthread_mutex_unlock(&g_surf_lock);
    gdi_free(instance);
}

BOOL nt_client_new(freerdp *instance, rdpContext *context) {
    (void)context;
    instance->PreConnect     = on_pre_connect;
    instance->PostConnect    = on_post_connect;
    instance->PostDisconnect = on_post_disconnect;
    return TRUE;
}

void nt_client_free(freerdp *instance, rdpContext *context) {
    (void)instance; (void)context;
}

int rail_should_auto_reconnect(UINT32 err, int ever_connected, int got_handshake) {
    if (!ever_connected || !got_handshake) return 0;
    UINT32 code = err & 0xFFFFu;
    if (err == ERRINFO_RPC_INITIATED_DISCONNECT || code == ERRINFO_RPC_INITIATED_DISCONNECT) return 0;
    if (err == ERRINFO_LOGOFF_BY_USER || code == ERRINFO_LOGOFF_BY_USER) return 0;
    if (err == ERRINFO_RPC_INITIATED_LOGOFF || code == ERRINFO_RPC_INITIATED_LOGOFF) return 0;
    if (err == ERRINFO_RPC_INITIATED_DISCONNECT_BY_USER || code == ERRINFO_RPC_INITIATED_DISCONNECT_BY_USER) return 0;
    if (err == ERRINFO_DISCONNECTED_BY_OTHER_CONNECTION || code == ERRINFO_DISCONNECTED_BY_OTHER_CONNECTION) return 0;
    return 1;
}

static void sleep_interruptible_ms(int ms) {
    int slept = 0;
    while (!g_quit && slept < ms) {
        int step = (ms - slept > 100) ? 100 : (ms - slept);
        usleep((useconds_t)step * 1000u);
        slept += step;
    }
}

void *rdp_thread_proc(void *arg) {
    (void)arg;
    g_ever_connected = 0;
    g_is_reconnect = 0;

    if (!freerdp_connect(g_rdp)) {
        fprintf(stderr, "[nt-rail] freerdp_connect failed (err=0x%08x)\n",
                freerdp_get_last_error(g_rdp->context));
        QueueEvt ev = { .type = QEVT_DISCONNECTED };
        enqueue_evt(&ev);
        return NULL;
    }
    g_ever_connected = 1;

    for (;;) {
        HANDLE handles[64];
        while (!g_quit && !freerdp_shall_disconnect_context(g_rdp->context)) {
            DWORD n = freerdp_get_event_handles(g_rdp->context, handles, 64);
            if (n == 0) break;
            DWORD status = WaitForMultipleObjects(n, handles, FALSE, 100);
            if (status == WAIT_FAILED) break;
            if (!freerdp_check_event_handles(g_rdp->context)) break;
        }

        UINT32 err = freerdp_get_last_error(g_rdp->context);
        if (g_quit || !rail_should_auto_reconnect(err, g_ever_connected, g_got_handshake)) {
            if (!g_quit && !g_got_handshake) {
                if (err == ERRINFO_LOGOFF_BY_USER || err == 0x0001000C) {
                    g_exit_code = 12;
                }
            }
            break;
        }

        fprintf(stderr, "[nt-rail] RDP transport dropped (err=0x%08x, e.g. host suspend/resume) -> preserving windows & auto-reconnecting...\n",
                err);
        fflush(stderr);
        QueueEvt rev = { .type = QEVT_RECONNECTING };
        enqueue_evt(&rev);

        freerdp_disconnect_before_reconnect_context(g_rdp->context);
        g_is_reconnect = 1;

        int reconnected = 0;
        char target_key[48];
        rail_session_key(target_key, sizeof(target_key));
        for (int attempt = 1; attempt <= 30 && !g_quit; attempt++) {
            int delay_ms = (attempt == 1) ? 400 : (attempt <= 4 ? 1000 : 2000);
            sleep_interruptible_ms(delay_ms);
            if (g_quit) break;
            fprintf(stderr, "[nt-rail] Auto-reconnect attempt %d/30 to %s...\n", attempt, target_key);
            fflush(stderr);
            if (freerdp_reconnect(g_rdp)) {
                reconnected = 1;
                fprintf(stderr, "[nt-rail] Auto-reconnect succeeded on attempt %d!\n", attempt);
                fflush(stderr);
                break;
            }
        }
        if (!reconnected) {
            fprintf(stderr, "[nt-rail] Auto-reconnect exhausted; exiting.\n");
            fflush(stderr);
            break;
        }
    }

    freerdp_disconnect(g_rdp);
    QueueEvt ev = { .type = QEVT_DISCONNECTED };
    enqueue_evt(&ev);
    return NULL;
}

/* ==================== Zero-Flash Multi-App Unix Control Socket ==================== */

int parse_rail_ctl_exec(char *buf, char **out_exe, char **out_args) {
    if (out_exe) *out_exe = NULL;
    if (out_args) *out_args = NULL;
    if (!buf) return 0;
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    if (strncmp(buf, "EXEC\t", 5) != 0) return 0;
    char *exe = buf + 5;
    char *tab = strchr(exe, '\t');
    char *args = NULL;
    if (tab) {
        *tab = '\0';
        args = tab + 1;
        if (!args[0]) args = NULL;
    }
    if (!exe[0]) return 0;
    if (out_exe) *out_exe = exe;
    if (out_args) *out_args = args;
    return 1;
}

void rail_session_key(char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (g_vsock_cid > 0) {
        snprintf(out, out_sz, "vsock-%u", g_vsock_cid);
    } else {
        snprintf(out, out_sz, "%.40s", g_host[0] ? g_host : "default");
    }
}

/* ==================== Built-in Local Loopback <-> AF_VSOCK RDP Bridge ==================== */

typedef struct {
    int      tcp_fd;
    uint32_t cid;
    uint32_t port;
} VsockBridgeConn;

static int       g_bridge_srv_fd = -1;
static int       g_bridge_running = 0;
static uint32_t  g_bridge_cid = 0;
static uint32_t  g_bridge_port = 3389;
static pthread_t g_bridge_th;

static int write_all_fd(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd pfd = { .fd = fd, .events = POLLOUT };
                if (poll(&pfd, 1, 2000) <= 0) return -1;
                continue;
            }
            return -1;
        }
        if (n == 0) return -1;
        off += (size_t)n;
    }
    return 0;
}

static void *vsock_bridge_conn_proc(void *arg) {
    VsockBridgeConn *c = (VsockBridgeConn *)arg;
    int tfd = c->tcp_fd;
    uint32_t cid = c->cid;
    uint32_t port = c->port;
    free(c);

    int one = 1;
    setsockopt(tfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    int vfd = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (vfd < 0) {
        close(tfd);
        return NULL;
    }
    struct timeval tv = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(vfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_vm svm;
    memset(&svm, 0, sizeof(svm));
    svm.svm_family = AF_VSOCK;
    svm.svm_cid    = cid;
    svm.svm_port   = port;
    if (connect(vfd, (struct sockaddr *)&svm, sizeof(svm)) != 0) {
        fprintf(stderr, "[nt-rail] AF_VSOCK connect(cid=%u, port=%u) failed: %s\n",
                cid, port, strerror(errno));
        fflush(stderr);
        close(vfd);
        close(tfd);
        return NULL;
    }
    /* Clear connect timeout so idle RDP sessions never time out prematurely */
    tv.tv_sec = 0; tv.tv_usec = 0;
    setsockopt(vfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint8_t *buf = (uint8_t *)malloc(65536);
    if (buf) {
        int tcp_eof = 0, vsock_eof = 0;
        while (!g_quit && g_bridge_running && !(tcp_eof && vsock_eof)) {
            struct pollfd pfds[2];
            int n = 0;
            int idx_t = -1, idx_v = -1;
            if (!tcp_eof)   { idx_t = n; pfds[n].fd = tfd; pfds[n].events = POLLIN; n++; }
            if (!vsock_eof) { idx_v = n; pfds[n].fd = vfd; pfds[n].events = POLLIN; n++; }
            int pr = poll(pfds, (nfds_t)n, 200);
            if (pr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pr == 0) continue;
            if (idx_t >= 0 && (pfds[idx_t].revents & (POLLIN | POLLHUP | POLLERR))) {
                ssize_t r = recv(tfd, buf, 65536, 0);
                if (r > 0) {
                    if (write_all_fd(vfd, buf, (size_t)r) != 0) break;
                } else if (r == 0 || (errno != EINTR && errno != EAGAIN)) {
                    tcp_eof = 1;
                    shutdown(vfd, SHUT_WR);
                }
            }
            if (idx_v >= 0 && (pfds[idx_v].revents & (POLLIN | POLLHUP | POLLERR))) {
                ssize_t r = recv(vfd, buf, 65536, 0);
                if (r > 0) {
                    if (write_all_fd(tfd, buf, (size_t)r) != 0) break;
                } else if (r == 0 || (errno != EINTR && errno != EAGAIN)) {
                    vsock_eof = 1;
                    shutdown(tfd, SHUT_WR);
                }
            }
        }
        free(buf);
    }
    shutdown(vfd, SHUT_RDWR);
    shutdown(tfd, SHUT_RDWR);
    close(vfd);
    close(tfd);
    return NULL;
}

static void *vsock_bridge_accept_proc(void *arg) {
    (void)arg;
    while (!g_quit && g_bridge_running && g_bridge_srv_fd >= 0) {
        struct pollfd pfd = { .fd = g_bridge_srv_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 200);
        if (pr <= 0) continue;
        int cfd = accept4(g_bridge_srv_fd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) continue;
        VsockBridgeConn *c = (VsockBridgeConn *)malloc(sizeof(VsockBridgeConn));
        if (!c) { close(cfd); continue; }
        c->tcp_fd = cfd;
        c->cid    = g_bridge_cid;
        c->port   = g_bridge_port;
        pthread_t th;
        if (pthread_create(&th, NULL, vsock_bridge_conn_proc, c) == 0) {
            pthread_detach(th);
        } else {
            free(c);
            close(cfd);
        }
    }
    return NULL;
}

int start_vsock_rdp_bridge(uint32_t cid, uint32_t port, uint16_t *out_local_port) {
    if (cid == 0 || port == 0 || !out_local_port) return 0;
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return 0;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0; /* ephemeral port */
    if (bind(s, (struct sockaddr *)&sin, sizeof(sin)) != 0 || listen(s, 8) != 0) {
        close(s);
        return 0;
    }
    socklen_t slen = sizeof(sin);
    if (getsockname(s, (struct sockaddr *)&sin, &slen) != 0) {
        close(s);
        return 0;
    }
    g_bridge_srv_fd  = s;
    g_bridge_cid     = cid;
    g_bridge_port    = port;
    g_bridge_running = 1;
    if (pthread_create(&g_bridge_th, NULL, vsock_bridge_accept_proc, NULL) != 0) {
        g_bridge_running = 0;
        close(s);
        g_bridge_srv_fd = -1;
        return 0;
    }
    *out_local_port = ntohs(sin.sin_port);
    return 1;
}

void stop_vsock_rdp_bridge(void) {
    if (!g_bridge_running) return;
    g_bridge_running = 0;
    if (g_bridge_srv_fd >= 0) {
        shutdown(g_bridge_srv_fd, SHUT_RDWR);
        close(g_bridge_srv_fd);
        g_bridge_srv_fd = -1;
    }
    pthread_join(g_bridge_th, NULL);
}

/* ==================== AF_VSOCK OpenURI Portal (Windows -> Linux Default Browser) ==================== */

#define NT_PORTAL_VSOCK_PORT 5680u
#define NT_PORTAL_MAX_URL    4096

static int       g_portal_srv_fd  = -1;
static int       g_portal_running = 0;
static pthread_t g_portal_th;

static int portal_has_prefix_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
        s++;
        prefix++;
    }
    return 1;
}

int rail_validate_open_url(const char *url) {
    if (!url || !url[0] || url[0] == '-') return 0;
    size_t len = strlen(url);
    if (len == 0 || len > NT_PORTAL_MAX_URL) return 0;
    if (!portal_has_prefix_ci(url, "http://") &&
        !portal_has_prefix_ci(url, "https://") &&
        !portal_has_prefix_ci(url, "mailto:")) {
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c < 0x20 || c == 0x7F) return 0;
    }
    return 1;
}

int parse_portal_open_url(char *buf, char **out_url) {
    if (out_url) *out_url = NULL;
    if (!buf) return 0;
    size_t n = strlen(buf);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
    if (strncmp(buf, "OPEN_URL\t", 9) != 0) return 0;
    char *url = buf + 9;
    if (!rail_validate_open_url(url)) return 0;
    if (out_url) *out_url = url;
    return 1;
}

static int spawn_linux_browser_url(const char *url) {
    if (!rail_validate_open_url(url)) return 0;
    /* Double-fork so xdg-open / browser never leaves zombies and never invokes a shell */
    pid_t p1 = fork();
    if (p1 < 0) return 0;
    if (p1 == 0) {
        setsid();
        pid_t p2 = fork();
        if (p2 == 0) {
            int devnull = open("/dev/null", O_RDWR);
            if (devnull >= 0) {
                dup2(devnull, STDIN_FILENO);
                dup2(devnull, STDOUT_FILENO);
                dup2(devnull, STDERR_FILENO);
                if (devnull > 2) close(devnull);
            }
            char *const argv[] = { "xdg-open", (char *)url, NULL };
            execvp("xdg-open", argv);
            _exit(127);
        }
        _exit(0);
    }
    int st = 0;
    (void)waitpid(p1, &st, 0);
    return 1;
}

static void *portal_vsock_thread_proc(void *arg) {
    (void)arg;
    while (!g_quit && g_portal_running && g_portal_srv_fd >= 0) {
        struct pollfd pfd = { .fd = g_portal_srv_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;
        struct sockaddr_vm peer;
        socklen_t plen = sizeof(peer);
        int cfd = accept4(g_portal_srv_fd, (struct sockaddr *)&peer, &plen, SOCK_CLOEXEC);
        if (cfd < 0) continue;

        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        char buf[NT_PORTAL_MAX_URL + 64];
        size_t tot = 0;
        while (tot + 1 < sizeof(buf)) {
            ssize_t r = recv(cfd, buf + tot, sizeof(buf) - 1 - tot, 0);
            if (r <= 0) break;
            tot += (size_t)r;
            if (memchr(buf, '\n', tot) != NULL) break;
        }
        buf[tot] = '\0';

        const char *reply = "ERR\n";
        char *url = NULL;
        if (parse_portal_open_url(buf, &url)) {
            printf("[nt-portal] Opening Windows URL in Linux browser (cid=%u): %s\n",
                   peer.svm_cid, url);
            fflush(stdout);
            if (spawn_linux_browser_url(url)) {
                reply = "OK\n";
            }
        } else if (tot > 0) {
            fprintf(stderr, "[nt-portal] Rejected disallowed URL request from cid=%u\n",
                    peer.svm_cid);
            fflush(stderr);
        }
        (void)send(cfd, reply, strlen(reply), MSG_NOSIGNAL);
        close(cfd);
    }
    return NULL;
}

void start_portal_vsock_listener(void) {
    int s = socket(AF_VSOCK, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_vm sa;
    memset(&sa, 0, sizeof(sa));
    sa.svm_family = AF_VSOCK;
    sa.svm_cid    = VMADDR_CID_ANY;
    sa.svm_port   = NT_PORTAL_VSOCK_PORT;
    if (bind(s, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(s, 8) != 0) {
        /* If another nt-rail-client already owns port 5680 on this host, that's fine */
        close(s);
        return;
    }
    g_portal_srv_fd  = s;
    g_portal_running = 1;
    if (pthread_create(&g_portal_th, NULL, portal_vsock_thread_proc, NULL) != 0) {
        g_portal_running = 0;
        close(s);
        g_portal_srv_fd = -1;
        return;
    }
    printf("[nt-portal] OpenURI listener active on AF_VSOCK port %u (http/https/mailto -> xdg-open)\n",
           NT_PORTAL_VSOCK_PORT);
    fflush(stdout);
}

void stop_portal_vsock_listener(void) {
    if (!g_portal_running) return;
    g_portal_running = 0;
    if (g_portal_srv_fd >= 0) {
        shutdown(g_portal_srv_fd, SHUT_RDWR);
        close(g_portal_srv_fd);
        g_portal_srv_fd = -1;
    }
    pthread_join(g_portal_th, NULL);
}

void init_rail_ctl_socket(void) {
    const char *rdir = getenv("XDG_RUNTIME_DIR");
    if (!rdir || !rdir[0]) rdir = "/tmp";
    char key[48];
    rail_session_key(key, sizeof(key));
    int n = snprintf(g_ctl_path, sizeof(g_ctl_path), "%.48s/nt-rail-%.40s.sock", rdir, key);
    if (n < 0 || (size_t)n >= sizeof(g_ctl_path)) {
        g_ctl_path[0] = '\0';
        return;
    }
    unlink(g_ctl_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    struct sockaddr_un sa;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    memcpy(sa.sun_path, g_ctl_path, (size_t)n + 1);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0 && listen(fd, 8) == 0) {
        chmod(g_ctl_path, 0600);
        struct stat st;
        g_ctl_ino = (stat(g_ctl_path, &st) == 0) ? st.st_ino : 0;
        g_ctl_fd = fd;
    } else {
        close(fd);
        g_ctl_path[0] = '\0';
    }
}

int parse_rail_ctl_embed(const char *buf, char *cls_out, size_t cls_sz,
                         unsigned long *parent_out, int *w_out, int *h_out) {
    if (!buf || strncmp(buf, "EMBED\t", 6) != 0 || !cls_out || cls_sz < 2 || !parent_out || !w_out || !h_out)
        return 0;
    const char *p = buf + 6;
    const char *t1 = strchr(p, '\t');
    if (!t1 || t1 == p) return 0;
    size_t clen = (size_t)(t1 - p);
    if (clen >= cls_sz) clen = cls_sz - 1;
    memcpy(cls_out, p, clen);
    cls_out[clen] = '\0';
    unsigned long xid = 0;
    int w = 0, h = 0;
    if (sscanf(t1 + 1, "%lx\t%d\t%d", &xid, &w, &h) != 3) return 0;
    if (xid == 0 || w < 64 || h < 64 || w > 8192 || h > 8192) return 0;
    *parent_out = xid;
    *w_out = w;
    *h_out = h;
    return 1;
}

int parse_rail_ctl_embed_resize(const char *buf, unsigned long *parent_out, int *w_out, int *h_out) {
    if (!buf || strncmp(buf, "EMBED_RESIZE\t", 13) != 0 || !parent_out || !w_out || !h_out)
        return 0;
    unsigned long xid = 0;
    int w = 0, h = 0;
    if (sscanf(buf + 13, "%lx\t%d\t%d", &xid, &w, &h) != 3) return 0;
    if (xid == 0 || w < 64 || h < 64 || w > 8192 || h > 8192) return 0;
    *parent_out = xid;
    *w_out = w;
    *h_out = h;
    return 1;
}

int parse_rail_ctl_unembed(const char *buf, unsigned long *parent_out) {
    if (!buf || strncmp(buf, "UNEMBED\t", 8) != 0 || !parent_out) return 0;
    unsigned long xid = 0;
    if (sscanf(buf + 8, "%lx", &xid) != 1 || xid == 0) return 0;
    *parent_out = xid;
    return 1;
}

void poll_rail_ctl_socket(void) {
    if (g_ctl_fd < 0) return;
    for (;;) {
        int cfd = accept4(g_ctl_fd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) break;
        struct timeval tv = { .tv_sec = 0, .tv_usec = 300000 };
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        char buf[2048];
        ssize_t n = read(cfd, buf, sizeof(buf) - 1);
        const char *reply = "ERR\n";
        if (n > 0) {
            buf[n] = '\0';
            char emb_cls[64];
            unsigned long emb_xid = 0;
            int emb_w = 0, emb_h = 0;
            char *exe = NULL, *args = NULL;
            if (parse_rail_ctl_embed(buf, emb_cls, sizeof(emb_cls), &emb_xid, &emb_w, &emb_h)) {
                if (rail_embed_register(emb_cls, (Window)emb_xid, emb_w, emb_h)) reply = "OK\n";
            } else if (parse_rail_ctl_embed_resize(buf, &emb_xid, &emb_w, &emb_h)) {
                if (rail_embed_resize((Window)emb_xid, emb_w, emb_h)) reply = "OK\n";
            } else if (parse_rail_ctl_unembed(buf, &emb_xid)) {
                if (rail_embed_release((Window)emb_xid)) reply = "OK\n";
            } else if (parse_rail_ctl_exec(buf, &exe, &args) && g_got_handshake &&
                g_ctx && g_ctx->rail && g_ctx->rail->ClientExecute) {
                whitelist_register_exe(exe);
                RAIL_EXEC_ORDER exec;
                memset(&exec, 0, sizeof(exec));
                exec.flags = TS_RAIL_EXEC_FLAG_EXPAND_WORKINGDIRECTORY | TS_RAIL_EXEC_FLAG_EXPAND_ARGUMENTS;
                exec.RemoteApplicationProgram = exe;
                exec.RemoteApplicationArguments = args;
                printf("[nt-rail] Live RAIL ClientExecute -> %s %s\n", exe, args ? args : "");
                fflush(stdout);
                if (g_ctx->rail->ClientExecute(g_ctx->rail, &exec) == CHANNEL_RC_OK) {
                    reply = "OK\n";
                }
            }
        }
        ssize_t wr = write(cfd, reply, strlen(reply));
        (void)wr;
        close(cfd);
    }
}
