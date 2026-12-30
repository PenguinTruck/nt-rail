#ifndef NT_RAIL_INTERNAL_H
#define NT_RAIL_INTERNAL_H

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <pthread.h>
#include <time.h>
#include <locale.h>
#include <ctype.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <linux/vm_sockets.h>

#include "../common/video_protocol.h"
#include "../common/shm_video.h"
#include "../common/vk_protocol.h"
#include "nt_clip.h"
#include "rail_xdnd.h"

#include <png.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/sync.h>
#include <X11/extensions/XInput2.h>

#include <winpr/crt.h>
#include <winpr/synch.h>
#include <winpr/string.h>
#include <freerdp/freerdp.h>
#include <freerdp/client.h>
#include <freerdp/constants.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/gdi/gfx.h>
#include <freerdp/input.h>
#include <freerdp/window.h>
#include <freerdp/rail.h>
#include <freerdp/channels/rail.h>
#include <freerdp/channels/rdpgfx.h>
#include <freerdp/client/rail.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cmdline.h>
#include <freerdp/addin.h>
#include <freerdp/event.h>

#define MAX_RAIL_WINS 128
#define EVENT_QUEUE_CAP 512

typedef struct {
    uint32_t windowId;
    uint32_t ownerWindowId;
    uint32_t style;
    uint32_t exStyle;
    uint32_t showState;
    int      win_x, win_y, win_w, win_h;
    int      margin_l, margin_t, margin_r, margin_b;
    int      norm_ml, norm_mt, norm_mr, norm_mb;
    int      has_norm_margins;
    int      vis_x, vis_y, vis_w, vis_h;
    int      x11_x, x11_y, x11_w, x11_h;
    int      is_popup;
    int      is_child_overlay;     /* Native X11 child of owner->xwin (zero drag lag, zero KWin clamp) */
    int      awaiting_owner;       /* Wait for owner->xwin before materializing owned layered overlay */
    int      rel_x, rel_y;         /* Position relative to parent_xwin when is_child_overlay == 1 */
    Window   parent_xwin;          /* Owner's X11 Window when is_child_overlay == 1 */
    Window   embed_parent;         /* External host widget XID (e.g. Qt QWidget) when natively embedded */
    int      embed_w, embed_h;     /* Host container physical size while embedded */
    int      is_resizable;
    int      mapped;
    int      reconnecting;         /* Preserved across RDP transport reconnect (host suspend/resume) */
    int      pending_map;          /* Defer XMapWindow until first real WGC/HiDef frame arrives */
    int      pending_map_activate; /* Send _NET_ACTIVE_WINDOW once deferred map fires */
    int64_t  pending_map_since_ms; /* Fallback timeout anchor */
    /* Single-Master atomic state (ZERO ms timers!) */
    int      in_local_move;        /* 1 while Host WM owns _NET_WM_MOVERESIZE */
    int      in_wm_grab;           /* 1 while Host WM holds passive pointer grab (e.g. Super+Drag) */
    int      grab_lx, grab_ly;     /* Window-local pointer anchor captured at WM grab start */
    int      local_move_dir;       /* EWMH direction (0..8) while in_local_move */
    int64_t  last_cfg_ms;          /* Timestamp of latest ConfigureNotify */
    int64_t  last_ptr_poll_ms;     /* Rate-limit fallback XQueryPointer during idle local_move */
    int      wm_maximized;         /* 1 if Host WM has _NET_WM_STATE_MAXIMIZED_HORZ+VERT */
    int      desired_maximized;    /* Maximized state associated with desired_gen */
    uint32_t desired_gen;          /* Monotonic gen pushed to Windows via IVSHMEM */
    uint32_t acked_gen;            /* Latest applied_gen committed back by Windows */
    int      btn1_is_down;
    int      btn1_down_rx, btn1_down_ry;
    int      btn1_down_lx, btn1_down_ly;
    int      drag_off_x, drag_off_y; /* Constant (vis - x11) snapshot on ButtonPress; prevents feedback loop! */
    uint32_t btn1_down_seq;        /* g_shm_hdr->last_down_seq snapshot before sending DOWN */
    int      cur_cursor_dir;
    int64_t  shm_active_ms;
    int      shm_logged;
    uint32_t num_vis_rects;
    int      has_vis_info;
    char     title[512];

    Window   xwin;
    GC       gc;
    XImage  *ximg[2];
    XShmSegmentInfo shminfo[2];
    int      shm_attached[2];
    int      shm_busy[2];
    int      cur_buf;
    int      num_bufs;
    int      img_w, img_h;
    int      cap_w, cap_h;
    uint32_t last_shm_seq;
    int      last_shm_w, last_shm_h;
    /* EWMH _NET_WM_SYNC_REQUEST atomic compositor resize sync */
    XSyncCounter sync_counter;
    XSyncValue   sync_val;
    int          sync_pending;
    uint32_t     sync_gen;
    /* Zero-timer echo filter for app-driven XMoveWindow/XMoveResizeWindow */
    int          srv_hist_x[16], srv_hist_y[16], srv_hist_w[16], srv_hist_h[16];
    int          srv_hist_head;
    int          srv_hist_count;
    int          srv_echo_pending;
    int          wm_x, wm_y;       /* Latest actual position reported by Host WM */
    /* Standard X11 XIM (fcitx5 / IBus / etc.) <-> Windows TSF bridge */
    XIC          xic;
    uint32_t     preedit_cp[NT_IME_MAX_CHARS];
    int          preedit_len;
    int          preedit_caret;
    int          spot_x, spot_y;
    /* Process-tree whitelist state (replaces size heuristics) */
    int            wl_pending;
    int            wl_blocked;
    int            wl_blocked_logged;
    char           app_class[64];
    char           desktop_id[64];
    char           display_name[64];
    unsigned long *icon_data;
    size_t         icon_len;
    int            icon_from_shm;
    uint32_t       icon_shm_hash;
    int            desktop_hint_sent;
} RailWin;

/* Thread-safe event queue from RDP/RAIL thread -> X11 main thread */
enum {
    QEVT_WIN_CREATE_UPDATE = 1,
    QEVT_WIN_DELETE        = 2,
    QEVT_WIN_ICON          = 3,
    QEVT_LOCAL_MOVESIZE    = 4,
    QEVT_MINMAX_INFO       = 5,
    QEVT_MONITORED_DESKTOP = 6,
    QEVT_REPAINT           = 7,
    QEVT_SURF_REPAINT      = 8,
    QEVT_DISCONNECTED      = 9,
    QEVT_RECONNECTING      = 10,
    QEVT_RECONNECTED       = 11
};

typedef struct {
    uint32_t hwnd;
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    int32_t  maximized;
    int32_t  valid;
} SavedWinGeom;

typedef struct {
    int      type;
    uint32_t windowId;
    uint32_t fieldFlags;
    /* WindowCreate / WindowUpdate snapshot */
    uint32_t ownerWindowId;
    uint32_t style;
    uint32_t exStyle;
    uint32_t showState;
    int      win_x, win_y, win_w, win_h;
    int      margin_l, margin_t, margin_r, margin_b;
    int      has_margins_x, has_margins_y;
    uint32_t num_vis_rects;
    int      has_vis_info;
    char     title[512];
    /* LocalMoveSize */
    int      is_move_start;
    uint16_t move_type;
    /* MinMaxInfo */
    int      min_w, min_h, max_w, max_h;
    /* MonitoredDesktop */
    uint32_t active_wnd;
    uint32_t num_zorder;
    uint32_t zorder[64];
    /* Icon ARGB32 (heap-allocated, freed by X11 thread) */
    unsigned long *icon_data;
    size_t   icon_len;
} QueueEvt;

typedef struct {
    rdpClientContext common;
    RailClientContext *rail;
    RdpgfxClientContext *gfx;
} NtRailContext;

typedef struct {
    int      in_use;
    uint16_t surfaceId;
    uint32_t windowId;
    int      win_x, win_y;
    int      w, h;
    uint32_t format;
    int      from_vsock;
    int64_t  last_vsock_ms;
    int      logged_once;
    uint8_t *pixels;
    size_t   cap;
} HiDefSurf;

/* ==================== Shared Globals (defined in nt_rail_client.c) ==================== */

extern Display *g_dpy;
extern int      g_screen;
extern Window   g_root;
extern Visual  *g_visual;
extern int      g_depth;
extern Colormap g_colormap;
extern int      g_has_argb;

extern Atom     g_wm_delete;
extern Atom     g_net_wm_name;
extern Atom     g_utf8_string;
extern Atom     g_motif_hints;
extern Atom     g_net_wm_moveresize;
extern Atom     g_net_wm_icon;
extern Atom     g_net_workarea;
extern Atom     g_net_wm_state;
extern Atom     g_net_wm_state_max_h;
extern Atom     g_net_wm_state_max_v;
extern Atom     g_net_wm_state_skip_tb;
extern Atom     g_net_wm_state_skip_pg;
extern Atom     g_net_wm_window_type;
extern Atom     g_net_wm_type_popup;
extern Atom     g_net_wm_type_utility;
extern Atom     g_net_wm_type_dialog;
extern Atom     g_net_active_window;
extern Atom     g_net_client_list_stacking;
extern Atom     g_net_wm_sync_request;
extern Atom     g_net_wm_sync_counter;

extern Cursor   g_resize_cursors[8];
extern Cursor   g_std_cursors[NT_CUR_STD_COUNT];
extern Cursor   g_blank_cursor;
extern Cursor   g_custom_cursor;
extern Cursor   g_win_cursor;
extern uint32_t g_shm_last_cur_seq;

extern int      g_use_shm;
extern int      g_shm_evt_base;
extern int      g_has_xsync;
extern int      g_enable_wm_snap;
extern int      g_active_is_rail;

extern XIM      g_xim;
extern XIMStyle g_xim_style;
extern RailWin *g_focused_rw;
extern RailWin *g_hover_rw;
extern uint32_t g_shm_last_ime_seq;
extern uint32_t g_shm_last_wl_seq;
extern uint32_t g_shm_last_icon_seq;
extern int      g_allow_all;
extern int      g_shm_ver_warned;

extern uint8_t  g_held_keys[512];
extern uint8_t  g_held_btns[4];

extern uint32_t g_shm_lock_hwnd;
extern RailWin *g_ptr_locked_rw;
extern int      g_ptr_lock_user_escaped;
extern int      g_xi_opcode;
extern double   g_rel_acc_x, g_rel_acc_y;

extern int      g_scr_w, g_scr_h;
extern int      g_work_x, g_work_y, g_work_w, g_work_h;
extern uint32_t g_scale_pct;
extern rdpMonitor g_monitors[16];
extern int      g_monitor_count;

enum {
    NT_PARK_NONE    = 0,
    NT_PARK_MONITOR = 1,
    NT_PARK_WINDOW  = 2
};
extern int      g_cursor_park_mode;
extern int      g_park_mon_x, g_park_mon_y, g_park_mon_w, g_park_mon_h;
extern int      g_park_x, g_park_y;

extern RailWin  *g_wins[MAX_RAIL_WINS];
extern int       g_win_count;
extern HiDefSurf g_surfs[MAX_RAIL_WINS];
extern pthread_mutex_t g_surf_lock;
extern volatile int    g_hidef_active;

extern int             g_enable_vsock_video;
extern pthread_mutex_t g_vid_send_lock;
extern int             g_vid_client_fd;
extern volatile int    g_vid_targets_dirty;
extern uint32_t        g_last_sent_targets[NT_VIDEO_MAX_TARGETS];
extern uint32_t        g_last_sent_target_cnt;

extern int             g_enable_shm_video;
extern char            g_shm_path[256];
extern int             g_shm_fd;
extern uint8_t        *g_shm_base;
extern NtShmHeader    *g_shm_hdr;
extern uint32_t        g_shm_last_global_seq;
extern uint32_t        g_shm_last_slot_seq[NT_SHM_MAX_SLOTS];
extern uint32_t        g_shm_last_target_hwnds[NT_SHM_MAX_SLOTS];
extern uint32_t        g_shm_last_target_cnt;
extern int             g_shm_agent_announced;

extern int             g_xwin_map_fd;
extern NtRailXwinMap  *g_xwin_map;

extern int             g_ctl_fd;
extern char            g_ctl_path[108];
extern ino_t           g_ctl_ino;
extern char            g_embed_class[64];
extern Window          g_embed_parent;
extern int             g_embed_w;
extern int             g_embed_h;

extern freerdp          *g_rdp;
extern NtRailContext    *g_ctx;
extern pthread_mutex_t   g_gdi_lock;
extern int               g_wake_pipe[2];
extern volatile sig_atomic_t g_quit;
extern volatile int      g_got_handshake;
extern volatile int      g_exit_code;
extern int               g_reconnecting_state;
extern int64_t           g_reconnect_prune_at_ms;
extern int               g_shutting_down;
extern int               g_geom_cache_dirty;
extern int64_t           g_last_geom_save_ms;

extern char g_host[128];
extern uint32_t g_vsock_cid;
extern uint32_t g_vsock_port;
extern char g_user[128];
extern char g_pass[128];
extern char g_app[512];
extern char g_cmd[512];
extern FILE *g_telem;
extern int64_t g_t0_ms;
extern int64_t g_last_kwin_poll_ms;
extern int64_t g_drag_watch_until_ms;

/* ==================== Core Helpers (nt_rail_client.c) ==================== */
int64_t now_ms(void);
int64_t epoch_ms(void);
void    telem(const char *fmt, ...);
const char *x11_mode_str(int m);
const char *x11_detail_str(int d);
void    enqueue_evt(const QueueEvt *ev);
int     dequeue_evt(QueueEvt *out);
RailWin *find_by_wid(uint32_t wid);
RailWin *find_by_xwin(Window xwin);

/* ==================== IVSHMEM & Whitelist (rail_shm.c) ==================== */
int  shm_agent_alive(void);
void sync_xwin_map(void);
void blend_premul_bgra_over_bgrx(uint8_t *dst_base, int dst_stride, int dst_w, int dst_h,
                                 const uint8_t *src_base, int src_stride, int src_w, int src_h,
                                 int off_x, int off_y);
int  paint_rail_win_from_shm(RailWin *rw, int slot_idx, int force_full);
int  repaint_win_from_shm(RailWin *rw);
void poll_shm_frames(void);
void push_desired_geom(RailWin *rw, int x, int y, int w, int h, int maximized);
void poll_shm_cursor(void);
void whitelist_register_exe(const char *app_path);
void lookup_hwnd_app_name(uint32_t wid, char *out, size_t cap);
int  whitelist_check_hwnd(const RailWin *rw);
void poll_shm_whitelist(void);
void poll_shm_icons(void);

/* ==================== X11 Window, Icon, EWMH & Paint (rail_win.c) ==================== */
void detect_host_display_metrics(void);
void init_xcursors(void);
void apply_win_cursor_to_all(void);
void free_win_image(RailWin *rw);
int  ensure_win_image(RailWin *rw, int w, int h);
void paint_rail_win(RailWin *rw);
void paint_all_windows(void);
void record_srv_move(RailWin *rw, int x, int y, int w, int h);
int  match_srv_move_hist(const RailWin *rw, int x, int y, int w, int h, int *is_latest);
void clear_srv_move_hist(RailWin *rw);
void send_ewmh_maximized(RailWin *rw, int maximize);
void log_wm_state_prop(RailWin *rw);
void log_root_active_window(void);
void sync_rail_zorder_from_wm(void);
void start_ewmh_moveresize(RailWin *rw, int direction);
int  border_resize_dir(const RailWin *rw, int x, int y);
int  rail_wmsz_to_ewmh(uint16_t type);
void sanitize_app_stem(const char *exe, char *stem, size_t stem_cap);
int  save_win_icon_png(const char *desktop_id, const unsigned long *icon_data,
                       size_t icon_len, char *out_path, size_t out_cap);
int  resolve_penguin_provider_bin(char *out, size_t out_sz);
void dispatch_penguin_window_hint(Window xwin, const char *app_id, const char *display_name,
                                  const char *icon_path, int force);
void sync_win_icon_and_desktop(RailWin *rw, int force_desktop);
void apply_win_app_class(RailWin *rw);
void rail_icon_cache_put(uint32_t cache_id, uint32_t cache_entry,
                         const unsigned long *argb, size_t count);
unsigned long *rail_icon_cache_get(uint32_t cache_id, uint32_t cache_entry,
                                   size_t *out_count);
void rail_icon_cache_clear(void);
void destroy_rail_win(uint32_t wid);
void map_rail_win_now(RailWin *rw);
void flush_pending_maps(void);
void sync_child_overlays_pos(RailWin *ow);
int  should_be_child_overlay(const RailWin *rw, const RailWin *ow);
void snapshot_live_win_geoms(void);
int  save_geom_cache_to_path(const char *path, uint32_t agent_pid);
int  load_geom_cache_from_path(const char *path, uint32_t expected_agent_pid);
void save_geom_cache_if_needed(int force);
void load_geom_cache_for_host(void);
int  take_saved_win_geom(uint32_t hwnd, int *x, int *y, int *w, int *h, int *maximized);
void prune_stale_reconnecting_wins(void);
void apply_win_create_update(const QueueEvt *ev);
void materialize_and_sync_win(RailWin *rw, int is_new, uint32_t fieldFlags);
void apply_queued_events(void);

/* ==================== Input, XInput2 & XIM/TSF IME (rail_input.c) ==================== */
void init_xinput2(void);
void update_pointer_lock(void);
void init_xim(void);
void create_xic_for_win(RailWin *rw);
void update_xic_spot(RailWin *rw, int sx, int sy);
void poll_shm_ime(void);
int  utf8_to_cp(const char *s, int nbytes, uint32_t *out, int max_cp);
uint32_t cp_to_utf16(const uint32_t *cp, int ncp, int caret_cp,
                     uint16_t *out, uint32_t max_u16, uint32_t *out_caret);
void push_ime_cmd(uint32_t kind, const uint16_t *u16, uint32_t len, uint32_t caret);
void sync_kbd_locks(rdpInput *input, int force);
int  evdev_to_rdp_scancode(int evdev, uint32_t *out_code);
void release_all_held_inputs(rdpInput *input);
void send_mouse_event_fast(int gx, int gy, uint16_t kind, int16_t data);
void park_windows_cursor(void);
void send_rail_window_move(RailWin *rw);
void send_rail_syscommand(uint32_t wid, uint16_t cmd);
void finish_local_move(RailWin *rw);
void flush_pending_window_moves(void);
void process_x11_events(void);

/* ==================== FreeRDP 3, VSOCK & Control Socket (rail_rdp.c) ==================== */
void  sync_video_targets_if_needed(void);
void *vsock_video_thread_proc(void *arg);
BOOL  nt_client_new(freerdp *instance, rdpContext *context);
void  nt_client_free(freerdp *instance, rdpContext *context);
int   rail_should_auto_reconnect(UINT32 err, int ever_connected, int got_handshake);
void *rdp_thread_proc(void *arg);
int   parse_rail_ctl_exec(char *buf, char **out_exe, char **out_args);
int   parse_rail_ctl_embed(const char *buf, char *cls_out, size_t cls_sz, unsigned long *parent_out, int *w_out, int *h_out);
int   parse_rail_ctl_embed_resize(const char *buf, unsigned long *parent_out, int *w_out, int *h_out);
int   parse_rail_ctl_unembed(const char *buf, unsigned long *parent_out);
int   rail_embed_register(const char *wm_class, Window parent_xid, int w, int h);
int   rail_embed_resize(Window parent_xid, int w, int h);
int   rail_embed_release(Window parent_xid);
int   maybe_attach_rail_embed(RailWin *rw);
void  init_rail_ctl_socket(void);
void  poll_rail_ctl_socket(void);
void  rail_session_key(char *out, size_t out_sz);
int   start_vsock_rdp_bridge(uint32_t cid, uint32_t port, uint16_t *out_local_port);
void  stop_vsock_rdp_bridge(void);
int   rail_validate_open_url(const char *url);
int   parse_portal_open_url(char *buf, char **out_url);
void  start_portal_vsock_listener(void);
void  stop_portal_vsock_listener(void);

#endif /* NT_RAIL_INTERNAL_H */
