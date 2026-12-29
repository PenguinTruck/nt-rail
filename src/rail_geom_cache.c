#include "rail_internal.h"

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
