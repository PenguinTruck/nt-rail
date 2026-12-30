#include "rail_internal.h"

/* ==================== Shared Global State ==================== */

Display *g_dpy = NULL;
int      g_screen = 0;
Window   g_root = 0;
Visual  *g_visual = NULL;
int      g_depth = 24;
Colormap g_colormap = 0;
int      g_has_argb = 0;

Atom     g_wm_delete = 0;
Atom     g_net_wm_name = 0;
Atom     g_utf8_string = 0;
Atom     g_motif_hints = 0;
Atom     g_net_wm_moveresize = 0;
Atom     g_net_wm_icon = 0;
Atom     g_net_workarea = 0;
Atom     g_net_wm_state = 0;
Atom     g_net_wm_state_max_h = 0;
Atom     g_net_wm_state_max_v = 0;
Atom     g_net_wm_state_skip_tb = 0;
Atom     g_net_wm_state_skip_pg = 0;
Atom     g_net_wm_window_type = 0;
Atom     g_net_wm_type_popup = 0;
Atom     g_net_wm_type_utility = 0;
Atom     g_net_wm_type_dialog = 0;
Atom     g_net_active_window = 0;
Atom     g_net_client_list_stacking = 0;
Atom     g_net_wm_sync_request = 0;
Atom     g_net_wm_sync_counter = 0;

Cursor   g_resize_cursors[8];
Cursor   g_std_cursors[NT_CUR_STD_COUNT];
Cursor   g_blank_cursor = None;
Cursor   g_custom_cursor = None;
Cursor   g_win_cursor = None;
uint32_t g_shm_last_cur_seq = 0;

int      g_use_shm = 0;
int      g_shm_evt_base = 0;
int      g_has_xsync = 0;
int      g_enable_wm_snap = 0;
int      g_active_is_rail = 0;

XIM      g_xim = NULL;
XIMStyle g_xim_style = 0;
RailWin *g_focused_rw = NULL;
RailWin *g_hover_rw = NULL;
uint32_t g_shm_last_ime_seq = 0xFFFFFFFFu;
uint32_t g_shm_last_wl_seq = 0xFFFFFFFFu;
uint32_t g_shm_last_icon_seq = 0xFFFFFFFFu;
int      g_allow_all = 0;
int      g_shm_ver_warned = 0;

uint8_t  g_held_keys[512];
uint8_t  g_held_btns[4];

uint32_t g_shm_lock_hwnd = 0;
RailWin *g_ptr_locked_rw = NULL;
int      g_ptr_lock_user_escaped = 0;
int      g_xi_opcode = -1;
double   g_rel_acc_x = 0.0, g_rel_acc_y = 0.0;

int      g_scr_w = 1920, g_scr_h = 1080;
int      g_work_x = 0, g_work_y = 0, g_work_w = 1920, g_work_h = 1040;
uint32_t g_scale_pct = 140;
rdpMonitor g_monitors[16];
int      g_monitor_count = 0;

int      g_cursor_park_mode = NT_PARK_MONITOR;
int      g_park_mon_x = 0, g_park_mon_y = 0, g_park_mon_w = 0, g_park_mon_h = 0;
int      g_park_x = 0, g_park_y = 0;

RailWin  *g_wins[MAX_RAIL_WINS];
int       g_win_count = 0;
HiDefSurf g_surfs[MAX_RAIL_WINS];
pthread_mutex_t g_surf_lock = PTHREAD_MUTEX_INITIALIZER;
volatile int    g_hidef_active = 0;

int             g_enable_vsock_video = 1;
pthread_mutex_t g_vid_send_lock = PTHREAD_MUTEX_INITIALIZER;
int             g_vid_client_fd = -1;
volatile int    g_vid_targets_dirty = 0;
uint32_t        g_last_sent_targets[NT_VIDEO_MAX_TARGETS];
uint32_t        g_last_sent_target_cnt = 0;

int             g_enable_shm_video = 1;
int             g_enable_mic_audin = 0;
char            g_shm_path[256] = NT_SHM_DEFAULT_PATH;
int             g_shm_fd = -1;
uint8_t        *g_shm_base = NULL;
NtShmHeader    *g_shm_hdr = NULL;
uint32_t        g_shm_last_global_seq = 0;
uint32_t        g_shm_last_slot_seq[NT_SHM_MAX_SLOTS];
uint32_t        g_shm_last_target_hwnds[NT_SHM_MAX_SLOTS];
uint32_t        g_shm_last_target_cnt = 0xFFFFFFFFu;
int             g_shm_agent_announced = 0;

int             g_xwin_map_fd = -1;
NtRailXwinMap  *g_xwin_map = NULL;

int             g_ctl_fd = -1;
char            g_ctl_path[108] = "";
ino_t           g_ctl_ino = 0;
char            g_embed_class[64] = "";
Window          g_embed_parent = None;
int             g_embed_w = 0;
int             g_embed_h = 0;

freerdp          *g_rdp = NULL;
NtRailContext    *g_ctx = NULL;
pthread_mutex_t   g_gdi_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_q_lock = PTHREAD_MUTEX_INITIALIZER;
static QueueEvt        g_queue[EVENT_QUEUE_CAP];
static int             g_q_head = 0, g_q_tail = 0, g_q_count = 0;
static volatile int    g_repaint_pending = 0;

int               g_wake_pipe[2] = { -1, -1 };
volatile sig_atomic_t g_quit = 0;
volatile int      g_got_handshake = 0;
volatile int      g_exit_code = 0;
int               g_reconnecting_state = 0;
int64_t           g_reconnect_prune_at_ms = 0;
int               g_shutting_down = 0;
int               g_geom_cache_dirty = 0;
int64_t           g_last_geom_save_ms = 0;

char g_host[128] = "192.168.122.40";
uint32_t g_vsock_cid = 0;
uint32_t g_vsock_port = 3389;
char g_user[128] = "dev";
char g_pass[128] = "dev";
char g_app[512]  = "C:\\Windows\\System32\\mspaint.exe";
char g_cmd[512]  = "";
FILE *g_telem = NULL;
int64_t g_t0_ms = 0;
int64_t g_last_kwin_poll_ms = 0;
int64_t g_drag_watch_until_ms = 0;

/* ==================== Core Helpers ==================== */

int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int64_t epoch_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void telem(const char *fmt, ...) {
    if (!g_telem) return;
    int64_t ep = epoch_ms();
    int64_t dt = now_ms() - g_t0_ms;
    fprintf(g_telem, "[%lld +%6lldms] ", (long long)ep, (long long)dt);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_telem, fmt, ap);
    va_end(ap);
    fputc('\n', g_telem);
    fflush(g_telem);
}

const char *x11_mode_str(int m) {
    switch (m) {
        case NotifyNormal:       return "Normal";
        case NotifyGrab:         return "Grab";
        case NotifyUngrab:       return "Ungrab";
        case NotifyWhileGrabbed: return "WhileGrabbed";
        default:                 return "?";
    }
}

const char *x11_detail_str(int d) {
    switch (d) {
        case NotifyAncestor:         return "Ancestor";
        case NotifyVirtual:          return "Virtual";
        case NotifyInferior:         return "Inferior";
        case NotifyNonlinear:        return "Nonlinear";
        case NotifyNonlinearVirtual: return "NonlinearVirt";
        case NotifyPointer:          return "Pointer";
        case NotifyPointerRoot:      return "PointerRoot";
        case NotifyDetailNone:       return "None";
        default:                     return "?";
    }
}

#ifndef RAIL_UNIT_TEST
static void on_signal(int sig) {
    (void)sig;
    g_quit = 1;
    if (g_wake_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(g_wake_pipe[1], &b, 1);
        (void)r;
    }
}

static int x11_error_handler(Display *dpy, XErrorEvent *ev) {
    char buf[256] = {0};
    XGetErrorText(dpy, ev->error_code, buf, sizeof(buf));
    fprintf(stderr, "[nt-rail] X11 warning: %s (req=%d.%d, res=0x%lx)\n",
            buf, ev->request_code, ev->minor_code, (unsigned long)ev->resourceid);
    return 0;
}
#endif

void enqueue_evt(const QueueEvt *ev) {
    pthread_mutex_lock(&g_q_lock);
    if (ev->type == QEVT_REPAINT) {
        if (g_repaint_pending) {
            pthread_mutex_unlock(&g_q_lock);
            return;
        }
        g_repaint_pending = 1;
    } else if (ev->type == QEVT_SURF_REPAINT) {
        for (int i = 0; i < g_q_count; i++) {
            int idx = (g_q_head + i) % EVENT_QUEUE_CAP;
            if (g_queue[idx].type == QEVT_SURF_REPAINT && g_queue[idx].windowId == ev->windowId) {
                pthread_mutex_unlock(&g_q_lock);
                return;
            }
        }
    }
    if (g_q_count < EVENT_QUEUE_CAP) {
        g_queue[g_q_tail] = *ev;
        g_q_tail = (g_q_tail + 1) % EVENT_QUEUE_CAP;
        g_q_count++;
        if (g_wake_pipe[1] >= 0) {
            char b = 1;
            ssize_t r = write(g_wake_pipe[1], &b, 1);
            (void)r;
        }
    } else if (ev->icon_data) {
        free(ev->icon_data);
    }
    pthread_mutex_unlock(&g_q_lock);
}

int dequeue_evt(QueueEvt *out) {
    pthread_mutex_lock(&g_q_lock);
    if (g_q_count == 0) {
        pthread_mutex_unlock(&g_q_lock);
        return 0;
    }
    *out = g_queue[g_q_head];
    g_q_head = (g_q_head + 1) % EVENT_QUEUE_CAP;
    g_q_count--;
    if (out->type == QEVT_REPAINT) g_repaint_pending = 0;
    pthread_mutex_unlock(&g_q_lock);
    return 1;
}

RailWin *find_by_wid(uint32_t wid) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->windowId == wid) return g_wins[i];
    }
    return NULL;
}

RailWin *find_by_xwin(Window xwin) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->xwin == xwin) return g_wins[i];
    }
    return NULL;
}

/* ==================== Entry Point ==================== */

#ifndef RAIL_UNIT_TEST
int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) strncpy(g_host, argv[++i], sizeof(g_host) - 1);
        else if (strcmp(argv[i], "--vsock-cid") == 0 && i + 1 < argc) g_vsock_cid = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--vsock-port") == 0 && i + 1 < argc) g_vsock_port = (uint32_t)strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--user") == 0 && i + 1 < argc) strncpy(g_user, argv[++i], sizeof(g_user) - 1);
        else if (strcmp(argv[i], "--pass") == 0 && i + 1 < argc) strncpy(g_pass, argv[++i], sizeof(g_pass) - 1);
        else if (strcmp(argv[i], "--app") == 0 && i + 1 < argc) strncpy(g_app, argv[++i], sizeof(g_app) - 1);
        else if (strcmp(argv[i], "--attach") == 0) { g_app[0] = '\0'; g_cmd[0] = '\0'; }
        else if (strcmp(argv[i], "--cmd") == 0 && i + 1 < argc) strncpy(g_cmd, argv[++i], sizeof(g_cmd) - 1);
        else if (strcmp(argv[i], "--no-vsock-video") == 0) g_enable_vsock_video = 0;
        else if (strcmp(argv[i], "--no-shm") == 0) g_enable_shm_video = 0;
        else if (strcmp(argv[i], "--mic-audin") == 0) g_enable_mic_audin = 1;
        else if (strcmp(argv[i], "--allow-all") == 0) g_allow_all = 1;
        else if (strcmp(argv[i], "--cursor-park") == 0 && i + 1 < argc) {
            const char *pm = argv[++i];
            if (strcmp(pm, "monitor") == 0) g_cursor_park_mode = NT_PARK_MONITOR;
            else if (strcmp(pm, "window") == 0) g_cursor_park_mode = NT_PARK_WINDOW;
            else if (strcmp(pm, "none") == 0) g_cursor_park_mode = NT_PARK_NONE;
        }
        else if (strcmp(argv[i], "--shm") == 0 && i + 1 < argc) strncpy(g_shm_path, argv[++i], sizeof(g_shm_path) - 1);
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [--host IP | --vsock-cid CID [--vsock-port 3389]] [--user U] [--pass P] [--app EXE] [--cmd ARGS] [--shm PATH] [--no-shm] [--no-vsock-video] [--mic-audin] [--cursor-park monitor|window|none]\n", argv[0]);
            return 0;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    g_t0_ms = now_ms();
    g_telem = fopen("/tmp/nt-rail-telemetry.log", "w");
    telem("START app=%s cmd=%s", g_app, g_cmd);

    if (pipe(g_wake_pipe) != 0) { perror("pipe"); return 1; }
    fcntl(g_wake_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(g_wake_pipe[1], F_SETFL, O_NONBLOCK);

    setlocale(LC_ALL, "");
    XSetLocaleModifiers("");

    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy) { fprintf(stderr, "Cannot open X11 DISPLAY\n"); return 1; }
    XSetErrorHandler(x11_error_handler);
    init_xinput2();
    init_xim();
    g_screen = DefaultScreen(g_dpy);
    g_root   = RootWindow(g_dpy, g_screen);
    XVisualInfo vinfo;
    if (XMatchVisualInfo(g_dpy, g_screen, 32, TrueColor, &vinfo)) {
        g_visual   = vinfo.visual;
        g_depth    = 32;
        g_colormap = XCreateColormap(g_dpy, g_root, g_visual, AllocNone);
        g_has_argb = 1;
    } else {
        g_visual   = DefaultVisual(g_dpy, g_screen);
        g_depth    = DefaultDepth(g_dpy, g_screen);
        g_colormap = DefaultColormap(g_dpy, g_screen);
        g_has_argb = 0;
    }
    g_wm_delete            = XInternAtom(g_dpy, "WM_DELETE_WINDOW", False);
    g_net_wm_name          = XInternAtom(g_dpy, "_NET_WM_NAME", False);
    g_utf8_string          = XInternAtom(g_dpy, "UTF8_STRING", False);
    g_motif_hints          = XInternAtom(g_dpy, "_MOTIF_WM_HINTS", False);
    g_net_wm_moveresize    = XInternAtom(g_dpy, "_NET_WM_MOVERESIZE", False);
    g_net_wm_icon          = XInternAtom(g_dpy, "_NET_WM_ICON", False);
    g_net_workarea         = XInternAtom(g_dpy, "_NET_WORKAREA", False);
    g_net_wm_state         = XInternAtom(g_dpy, "_NET_WM_STATE", False);
    g_net_wm_state_max_h   = XInternAtom(g_dpy, "_NET_WM_STATE_MAXIMIZED_HORZ", False);
    g_net_wm_state_max_v   = XInternAtom(g_dpy, "_NET_WM_STATE_MAXIMIZED_VERT", False);
    g_net_wm_state_skip_tb = XInternAtom(g_dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    g_net_wm_state_skip_pg = XInternAtom(g_dpy, "_NET_WM_STATE_SKIP_PAGER", False);
    g_net_wm_window_type   = XInternAtom(g_dpy, "_NET_WM_WINDOW_TYPE", False);
    g_net_wm_type_popup    = XInternAtom(g_dpy, "_NET_WM_WINDOW_TYPE_POPUP_MENU", False);
    g_net_wm_type_utility  = XInternAtom(g_dpy, "_NET_WM_WINDOW_TYPE_UTILITY", False);
    g_net_wm_type_dialog   = XInternAtom(g_dpy, "_NET_WM_WINDOW_TYPE_DIALOG", False);
    g_net_active_window    = XInternAtom(g_dpy, "_NET_ACTIVE_WINDOW", False);
    g_net_client_list_stacking = XInternAtom(g_dpy, "_NET_CLIENT_LIST_STACKING", False);
    g_net_wm_sync_request  = XInternAtom(g_dpy, "_NET_WM_SYNC_REQUEST", False);
    g_net_wm_sync_counter  = XInternAtom(g_dpy, "_NET_WM_SYNC_REQUEST_COUNTER", False);
    {
        int se = 0, serr = 0, smaj = 0, smin = 0;
        if (XSyncQueryExtension(g_dpy, &se, &serr) && XSyncInitialize(g_dpy, &smaj, &smin)) {
            g_has_xsync = 1;
        }
    }
    XSelectInput(g_dpy, g_root, PropertyChangeMask);
    init_xcursors();
    nt_clip_init(g_dpy, g_root, g_wake_pipe[1]);
    rail_xdnd_init(g_dpy);
    nt_clip_set_drop_paste_cb(rail_xdnd_trigger_paste_on_win);
    g_xwin_map_fd = open(NT_XWIN_MAP_PATH, O_CREAT | O_RDWR, 0666);
    if (g_xwin_map_fd >= 0 && ftruncate(g_xwin_map_fd, (off_t)sizeof(NtRailXwinMap)) == 0) {
        void *p = mmap(NULL, sizeof(NtRailXwinMap), PROT_READ | PROT_WRITE, MAP_SHARED, g_xwin_map_fd, 0);
        if (p != MAP_FAILED) {
            g_xwin_map = (NtRailXwinMap *)p;
            memset(g_xwin_map, 0, sizeof(*g_xwin_map));
            __atomic_store_n(&g_xwin_map->magic, NT_XWIN_MAP_MAGIC, __ATOMIC_RELEASE);
        }
    }
    g_use_shm = XShmQueryExtension(g_dpy) ? 1 : 0;
    if (g_use_shm) g_shm_evt_base = XShmGetEventBase(g_dpy);
    g_enable_wm_snap = (getenv("NT_RAIL_WM_SNAP") != NULL);
    if (getenv("NT_RAIL_ALLOW_ALL") != NULL) g_allow_all = 1;

    detect_host_display_metrics();

    RDP_CLIENT_ENTRY_POINTS ep;
    memset(&ep, 0, sizeof(ep));
    ep.Size        = sizeof(ep);
    ep.Version     = RDP_CLIENT_INTERFACE_VERSION;
    ep.ContextSize = sizeof(NtRailContext);
    ep.ClientNew   = nt_client_new;
    ep.ClientFree  = nt_client_free;

    rdpContext *rctx = freerdp_client_context_new(&ep);
    if (!rctx) { fprintf(stderr, "[nt-rail] freerdp_client_context_new failed\n"); return 1; }
    g_ctx = (NtRailContext *)rctx;
    g_rdp = rctx->instance;

    rdpSettings *s = rctx->settings;
    if (g_vsock_cid > 0) {
        uint16_t bridge_port = 0;
        if (!start_vsock_rdp_bridge(g_vsock_cid, g_vsock_port, &bridge_port)) {
            fprintf(stderr, "[nt-rail] Failed to start AF_VSOCK RDP bridge for cid=%u port=%u\n",
                    g_vsock_cid, g_vsock_port);
            freerdp_client_context_free(rctx);
            return 1;
        }
        freerdp_settings_set_string(s, FreeRDP_ServerHostname, "127.0.0.1");
        freerdp_settings_set_uint32(s, FreeRDP_ServerPort, (UINT32)bridge_port);
        printf("[nt-rail] RDP transport: AF_VSOCK (cid=%u, port=%u) via local bridge 127.0.0.1:%u\n",
               g_vsock_cid, g_vsock_port, (unsigned)bridge_port);
        fflush(stdout);
    } else {
        freerdp_settings_set_string(s, FreeRDP_ServerHostname, g_host);
    }
    freerdp_settings_set_string(s, FreeRDP_Username, g_user);
    freerdp_settings_set_string(s, FreeRDP_Password, g_pass);
    freerdp_settings_set_bool(s, FreeRDP_IgnoreCertificate, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_AutoReconnectionEnabled, TRUE);
    freerdp_settings_set_uint32(s, FreeRDP_AutoReconnectMaxRetries, 20);
    freerdp_settings_set_bool(s, FreeRDP_TcpKeepAlive, TRUE);
    freerdp_settings_set_uint32(s, FreeRDP_TcpKeepAliveDelay, 15);
    freerdp_settings_set_uint32(s, FreeRDP_TcpKeepAliveInterval, 5);
    freerdp_settings_set_uint32(s, FreeRDP_TcpKeepAliveRetries, 3);
    freerdp_settings_set_uint32(s, FreeRDP_DesktopWidth, (UINT32)g_scr_w);
    freerdp_settings_set_uint32(s, FreeRDP_DesktopHeight, (UINT32)g_scr_h);
    freerdp_settings_set_uint32(s, FreeRDP_DesktopScaleFactor, g_scale_pct);
    freerdp_settings_set_uint32(s, FreeRDP_DeviceScaleFactor, g_scale_pct);
    freerdp_settings_set_bool(s, FreeRDP_RemoteApplicationMode, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_HiDefRemoteApp, TRUE);
    freerdp_settings_set_uint32(s, FreeRDP_RemoteApplicationSupportLevel,
        RAIL_LEVEL_SUPPORTED |
        RAIL_LEVEL_SHELL_INTEGRATION_SUPPORTED |
        RAIL_LEVEL_HIDE_MINIMIZED_APPS_SUPPORTED |
        RAIL_LEVEL_WINDOW_CLOAKING_SUPPORTED |
        RAIL_LEVEL_HANDSHAKE_EX_SUPPORTED);
    freerdp_settings_set_bool(s, FreeRDP_SupportGraphicsPipeline, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_SupportDynamicChannels, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_RedirectClipboard, TRUE);
    /* Keep Windows playback on the local HDA endpoint so IVSHMEM WASAPI loopback captures all apps */
    freerdp_settings_set_bool(s, FreeRDP_RemoteConsoleAudio, TRUE);
    if (g_enable_mic_audin) {
        /* Optional driverless mic redirection (safe for strict anti-cheat games) */
        freerdp_settings_set_bool(s, FreeRDP_AudioCapture, TRUE);
        const char *audin_params[] = { "audin" };
        (void)freerdp_client_add_dynamic_channel(s, 1, audin_params);
        printf("[nt-rail] Enabled driverless FreeRDP AUDIN microphone redirection\n");
        fflush(stdout);
    }
    freerdp_settings_set_uint32(s, FreeRDP_ColorDepth, 32);
    freerdp_settings_set_bool(s, FreeRDP_GfxH264, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_GfxAVC444, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_GfxAVC444v2, TRUE);
    freerdp_settings_set_bool(s, FreeRDP_GfxProgressive, FALSE);
    freerdp_settings_set_bool(s, FreeRDP_GfxProgressiveV2, FALSE);
    freerdp_settings_set_bool(s, FreeRDP_GfxSmallCache, FALSE);
    freerdp_settings_set_bool(s, FreeRDP_AllowFontSmoothing, TRUE);
    freerdp_settings_set_string(s, FreeRDP_RemoteApplicationProgram, g_app);
    if (g_cmd[0]) freerdp_settings_set_string(s, FreeRDP_RemoteApplicationCmdLine, g_cmd);

    if (g_monitor_count > 1) {
        freerdp_settings_set_bool(s, FreeRDP_UseMultimon, TRUE);
        freerdp_settings_set_bool(s, FreeRDP_HasMonitorAttributes, TRUE);
        (void)freerdp_settings_set_monitor_def_array_sorted(s, g_monitors, (size_t)g_monitor_count);
    }

    if (g_enable_shm_video) {
        g_shm_fd = open(g_shm_path, O_RDWR);
        if (g_shm_fd >= 0) {
            struct stat st;
            if (fstat(g_shm_fd, &st) == 0 && (size_t)st.st_size >= NT_SHM_TOTAL_BYTES) {
                void *p = mmap(NULL, NT_SHM_TOTAL_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, g_shm_fd, 0);
                if (p != MAP_FAILED) {
                    g_shm_base = (uint8_t *)p;
                    g_shm_hdr  = (NtShmHeader *)p;
                    printf("[nt-rail] Mapped IVSHMEM zero-copy render plane: %s (%.0f MB)\n",
                           g_shm_path, (double)NT_SHM_TOTAL_BYTES / (1024.0 * 1024.0));
                    fflush(stdout);
                    whitelist_register_exe(g_app);
                    load_geom_cache_for_host();
                }
            }
            if (!g_shm_hdr) { close(g_shm_fd); g_shm_fd = -1; }
        }
    }

    pthread_t vid_th;
    int vid_started = 0;
    if (g_enable_vsock_video && !g_shm_hdr) {
        if (pthread_create(&vid_th, NULL, vsock_video_thread_proc, NULL) == 0) vid_started = 1;
    }

    pthread_t rdp_th;
    pthread_create(&rdp_th, NULL, rdp_thread_proc, NULL);
    init_rail_ctl_socket();
    start_portal_vsock_listener();

    int x11_fd = ConnectionNumber(g_dpy);
    int64_t  last_frame_ms  = now_ms();
    int64_t  last_input_ms  = last_frame_ms;
    uint32_t prev_gseq      = g_shm_hdr ? __atomic_load_n(&g_shm_hdr->global_frame_seq, __ATOMIC_RELAXED) : 0u;
    uint32_t prev_host_act  = 0xFFFFFFFFu;
    while (!g_quit) {
        int64_t t0 = now_ms();
        int had_x11 = 0;
        if (XPending(g_dpy) > 0) {
            process_x11_events();
            had_x11 = 1;
        }
        int64_t t1 = now_ms();
        uint32_t host_act = (g_focused_rw != NULL || g_hover_rw != NULL) ? 1u : 0u;
        if (g_shm_hdr && host_act != prev_host_act) {
            __atomic_store_n(&g_shm_hdr->host_win_active, host_act, __ATOMIC_RELEASE);
            if (host_act) last_input_ms = t1;
            prev_host_act = host_act;
        }
        if (had_x11) last_input_ms = t1;

        struct pollfd pfds[3] = {
            { .fd = x11_fd, .events = POLLIN },
            { .fd = g_wake_pipe[0], .events = POLLIN },
            { .fd = g_ctl_fd, .events = POLLIN }
        };
        int npfds = (g_ctl_fd >= 0) ? 3 : 2;
        int timeout_ms = 25;
        if (g_shm_hdr) {
            int64_t f_idle = t1 - last_frame_ms;
            int64_t i_idle = t1 - last_input_ms;
            uint32_t max_fps = __atomic_load_n(&g_shm_hdr->max_fps, __ATOMIC_RELAXED);
            int cap_ms = (max_fps > 0 && max_fps <= 240) ? (int)(1000u / max_fps) : 1;
            if (cap_ms < 1) cap_ms = 1;
            if (cap_ms > 333) cap_ms = 333;
            if (!host_act && f_idle >= 2000 && i_idle >= 2000) {
                timeout_ms = 200; /* 5 Hz background deep sleep; X11 events wake poll() in 0ms */
            } else if (f_idle >= 100 && i_idle >= 500) {
                timeout_ms = (cap_ms > 16) ? cap_ms : 16; /* idle: never faster than user FPS cap */
            } else {
                timeout_ms = cap_ms;
            }
        }
        if (poll(pfds, npfds, timeout_ms) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        int64_t t2 = now_ms();
        if (npfds == 3 && (pfds[2].revents & POLLIN)) {
            poll_rail_ctl_socket();
            last_input_ms = t2;
        }
        if (pfds[1].revents & POLLIN) {
            char drain[64];
            while (read(g_wake_pipe[0], drain, sizeof(drain)) > 0) {}
            apply_queued_events();
            nt_clip_process_queue();
            last_frame_ms = t2;
        }
        int64_t t3 = now_ms();
        if ((pfds[0].revents & POLLIN) || XPending(g_dpy) > 0) {
            process_x11_events();
            last_input_ms = t3;
        }
        int64_t t4 = now_ms();
        sync_video_targets_if_needed();
        poll_shm_frames();
        if (g_shm_hdr) {
            uint32_t gseq = __atomic_load_n(&g_shm_hdr->global_frame_seq, __ATOMIC_RELAXED);
            if (gseq != prev_gseq) {
                prev_gseq = gseq;
                last_frame_ms = t4;
            }
        }
        flush_pending_maps();
        prune_stale_reconnecting_wins();
        save_geom_cache_if_needed(0);
        poll_shm_ime();
        poll_shm_whitelist();
        poll_shm_icons();
        poll_shm_cursor();
        int64_t t5 = now_ms();
        if (XPending(g_dpy) > 0) {
            process_x11_events();
        }
        flush_pending_window_moves();
        rail_xdnd_poll();
        int64_t t6 = now_ms();
        if (t6 - t0 >= 25) {
            telem("MAIN_STALL total=%lldms preX=%lld poll=%lld q=%lld x11=%lld shm=%lld flush=%lld",
                  (long long)(t6 - t0), (long long)(t1 - t0), (long long)(t2 - t1),
                  (long long)(t3 - t2), (long long)(t4 - t3), (long long)(t5 - t4), (long long)(t6 - t5));
        }
    }

    g_quit = 1;
    g_shutting_down = 1;
    save_geom_cache_if_needed(1);
    if (g_ctl_fd >= 0) { close(g_ctl_fd); g_ctl_fd = -1; }
    if (g_ctl_path[0]) {
        struct stat st;
        if (stat(g_ctl_path, &st) == 0 && st.st_ino == g_ctl_ino) unlink(g_ctl_path);
        g_ctl_path[0] = '\0';
    }
    pthread_mutex_lock(&g_vid_send_lock);
    if (g_vid_client_fd >= 0) shutdown(g_vid_client_fd, SHUT_RDWR);
    pthread_mutex_unlock(&g_vid_send_lock);
    pthread_join(rdp_th, NULL);
    stop_portal_vsock_listener();
    stop_vsock_rdp_bridge();
    if (vid_started) pthread_join(vid_th, NULL);
    while (g_win_count > 0) destroy_rail_win(g_wins[0]->windowId);
    nt_clip_cleanup();
    if (g_shm_base) { munmap(g_shm_base, NT_SHM_TOTAL_BYTES); g_shm_base = NULL; g_shm_hdr = NULL; }
    if (g_shm_fd >= 0) { close(g_shm_fd); g_shm_fd = -1; }
    if (g_xwin_map) { munmap(g_xwin_map, sizeof(NtRailXwinMap)); g_xwin_map = NULL; }
    if (g_xwin_map_fd >= 0) { close(g_xwin_map_fd); g_xwin_map_fd = -1; }
    freerdp_client_context_free(rctx);
    if (g_xim) { XCloseIM(g_xim); g_xim = NULL; }
    XCloseDisplay(g_dpy);
    return g_exit_code;
}
#endif /* RAIL_UNIT_TEST */
