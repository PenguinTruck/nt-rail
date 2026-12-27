#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <linux/vm_sockets.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xresource.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XShm.h>

#include "../common/protocol.h"

#define MAX_WINDOWS 128

typedef struct {
    uint64_t hwnd;
    uint64_t owner_hwnd;
    Window   xwin;
    GC       gc;
    XImage  *ximg;
    XShmSegmentInfo shminfo;
    int      shm_attached;
    int      img_w, img_h;
    int      win_x, win_y;     /* Windows screen coords */
    int      win_w, win_h;     /* Last size reported by Windows */
    int      x11_x, x11_y;     /* Linux root coords */
    int      w, h;             /* Current X11 window size */
    int      is_popup;
    int      has_frame;
    int      last_btn_root_x, last_btn_root_y;
    int      cur_cursor_dir;
} RemoteWin;

static Display   *g_dpy = NULL;
static int        g_screen = 0;
static Window     g_root = 0;
static Atom       g_wm_delete = 0;
static Atom       g_net_wm_name = 0;
static Atom       g_utf8_string = 0;
static Atom       g_motif_hints = 0;
static Atom       g_net_wm_moveresize = 0;
static Atom       g_res_mgr = 0;
static Cursor     g_resize_cursors[8];
static int        g_use_shm = 0;
static int        g_borderless = 1;
static uint32_t   g_override_dpi = 0;
static uint32_t   g_last_sent_w = 0, g_last_sent_h = 0, g_last_sent_dpi = 0;
static int        g_last_sent_dark = -1;
static volatile sig_atomic_t g_quit = 0;

static RemoteWin *g_wins[MAX_WINDOWS];
static int        g_win_count = 0;
static int        g_client_fd = -1;

static int x11_error_handler(Display *dpy, XErrorEvent *ev) {
    char buf[256] = {0};
    XGetErrorText(dpy, ev->error_code, buf, sizeof(buf));
    fprintf(stderr, "[nt-x11] X11 warning: %s (req=%d.%d, res=0x%lx)\n",
            buf, ev->request_code, ev->minor_code, (unsigned long)ev->resourceid);
    return 0;
}

/* Dynamic receive buffer for framed socket messages */
static uint8_t   *g_rx_buf = NULL;
static size_t     g_rx_len = 0;
static size_t     g_rx_cap = 0;

static void on_signal(int sig) { (void)sig; g_quit = 1; }

static int process_rx_data(void);

static int send_all(int fd, const void *buf, size_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                /* Drain incoming frames while waiting for peer to consume our send */
                struct pollfd pfd = { .fd = fd, .events = POLLOUT | POLLIN };
                if (poll(&pfd, 1, 200) > 0 && (pfd.revents & POLLIN)) {
                    if (process_rx_data() < 0) return -1;
                }
                continue;
            }
            fprintf(stderr, "[nt-x11] send failed: %s\n", strerror(errno));
            return -1;
        }
        if (n == 0) return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static void send_msg(uint32_t type, const void *body, size_t body_len) {
    if (g_client_fd < 0) return;
    MsgHeader mh = { .type = type, .length = (uint32_t)body_len };
    if (send_all(g_client_fd, &mh, sizeof(mh)) < 0 ||
        (body_len > 0 && send_all(g_client_fd, body, body_len) < 0)) {
        close(g_client_fd);
        g_client_fd = -1;
    }
}

static RemoteWin *find_by_hwnd(uint64_t hwnd) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->hwnd == hwnd) return g_wins[i];
    }
    return NULL;
}

static RemoteWin *find_by_xwin(Window xwin) {
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->xwin == xwin) return g_wins[i];
    }
    return NULL;
}

static void free_win_image(RemoteWin *rw) {
    if (rw->ximg) {
        if (rw->shm_attached) {
            XShmDetach(g_dpy, &rw->shminfo);
            shmdt(rw->shminfo.shmaddr);
            shmctl(rw->shminfo.shmid, IPC_RMID, 0);
            rw->shm_attached = 0;
        }
        XDestroyImage(rw->ximg);
        rw->ximg = NULL;
    }
    rw->img_w = rw->img_h = 0;
}

static int ensure_win_image(RemoteWin *rw, int w, int h) {
    if (rw->ximg && rw->img_w == w && rw->img_h == h) return 0;
    free_win_image(rw);

    Visual *vis = DefaultVisual(g_dpy, g_screen);
    int depth = DefaultDepth(g_dpy, g_screen);

    if (g_use_shm) {
        XImage *im = XShmCreateImage(g_dpy, vis, (unsigned)depth, ZPixmap, NULL,
                                     &rw->shminfo, (unsigned)w, (unsigned)h);
        if (im) {
            rw->shminfo.shmid = shmget(IPC_PRIVATE, (size_t)im->bytes_per_line * (size_t)im->height,
                                       IPC_CREAT | 0600);
            if (rw->shminfo.shmid >= 0) {
                rw->shminfo.shmaddr = im->data = (char *)shmat(rw->shminfo.shmid, 0, 0);
                if (rw->shminfo.shmaddr != (char *)-1) {
                    rw->shminfo.readOnly = False;
                    if (XShmAttach(g_dpy, &rw->shminfo)) {
                        XSync(g_dpy, False);
                        shmctl(rw->shminfo.shmid, IPC_RMID, 0);
                        rw->ximg = im;
                        rw->shm_attached = 1;
                        rw->img_w = w;
                        rw->img_h = h;
                        return 0;
                    }
                    shmdt(rw->shminfo.shmaddr);
                }
                shmctl(rw->shminfo.shmid, IPC_RMID, 0);
            }
            im->data = NULL;
            XDestroyImage(im);
        }
    }

    char *buf = (char *)calloc((size_t)w * (size_t)h, 4);
    if (!buf) return -1;
    rw->ximg = XCreateImage(g_dpy, vis, (unsigned)depth, ZPixmap, 0, buf,
                            (unsigned)w, (unsigned)h, 32, w * 4);
    if (!rw->ximg) {
        free(buf);
        return -1;
    }
    rw->img_w = w;
    rw->img_h = h;
    return 0;
}

static void destroy_remote_win(int idx) {
    RemoteWin *rw = g_wins[idx];
    free_win_image(rw);
    if (rw->gc) XFreeGC(g_dpy, rw->gc);
    if (rw->xwin) XDestroyWindow(g_dpy, rw->xwin);
    free(rw);
    for (int i = idx; i < g_win_count - 1; i++) g_wins[i] = g_wins[i + 1];
    g_win_count--;
}

static void destroy_all_windows(void) {
    while (g_win_count > 0) destroy_remote_win(g_win_count - 1);
    XFlush(g_dpy);
}

static void set_window_title(Window w, const char *title) {
    XStoreName(g_dpy, w, title);
    XChangeProperty(g_dpy, w, g_net_wm_name, g_utf8_string, 8, PropModeReplace,
                    (const unsigned char *)title, (int)strlen(title));
}

static void set_borderless(Window w) {
    struct {
        unsigned long flags;
        unsigned long functions;
        unsigned long decorations;
        long          input_mode;
        unsigned long status;
    } hints = { 2, 0, 0, 0, 0 }; /* MWM_HINTS_DECORATIONS = 2 */
    XChangeProperty(g_dpy, w, g_motif_hints, g_motif_hints, 32, PropModeReplace,
                    (const unsigned char *)&hints, 5);
}

static void update_x11_root_pos(RemoteWin *rw) {
    Window child;
    int rx = 0, ry = 0;
    if (XTranslateCoordinates(g_dpy, rw->xwin, g_root, 0, 0, &rx, &ry, &child)) {
        rw->x11_x = rx;
        rw->x11_y = ry;
    }
}

static void paint_win(RemoteWin *rw) {
    if (!rw->ximg || !rw->has_frame) return;
    if (rw->shm_attached) {
        XShmPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg, 0, 0, 0, 0,
                     (unsigned)rw->img_w, (unsigned)rw->img_h, False);
    } else {
        XPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg, 0, 0, 0, 0,
                  (unsigned)rw->img_w, (unsigned)rw->img_h);
    }
}

static void handle_win_info(const uint8_t *payload, size_t len) {
    if (len < sizeof(MsgWinInfo)) return;
    const MsgWinInfo *info = (const MsgWinInfo *)payload;
    char title[256] = {0};
    size_t tlen = info->title_len;
    if (tlen > sizeof(title) - 1) tlen = sizeof(title) - 1;
    if (sizeof(MsgWinInfo) + tlen <= len && tlen > 0) {
        memcpy(title, payload + sizeof(MsgWinInfo), tlen);
    }
    if (!title[0]) strcpy(title, "Windows App");

    int is_popup = (info->flags & WIN_FLAG_POPUP) ? 1 : 0;
    RemoteWin *rw = find_by_hwnd(info->hwnd);

    if (!rw) {
        if (g_win_count >= MAX_WINDOWS) return;
        rw = (RemoteWin *)calloc(1, sizeof(RemoteWin));
        if (!rw) return;
        g_wins[g_win_count++] = rw;
        rw->hwnd = info->hwnd;
        rw->cur_cursor_dir = -1;
        rw->owner_hwnd = info->owner_hwnd;
        rw->is_popup = is_popup;
        rw->win_x = info->x;
        rw->win_y = info->y;
        rw->win_w = info->w;
        rw->win_h = info->h;
        rw->w = info->w;
        rw->h = info->h;

        int init_x = 120 + (g_win_count * 30) % 300;
        int init_y = 100 + (g_win_count * 30) % 200;
        if (is_popup && info->owner_hwnd) {
            RemoteWin *owner = find_by_hwnd(info->owner_hwnd);
            if (owner) {
                update_x11_root_pos(owner);
                init_x = owner->x11_x + (info->x - owner->win_x);
                init_y = owner->x11_y + (info->y - owner->win_y);
            }
        }

        XSetWindowAttributes swa;
        memset(&swa, 0, sizeof(swa));
        swa.event_mask = ExposureMask | StructureNotifyMask |
                         PointerMotionMask | ButtonPressMask | ButtonReleaseMask |
                         KeyPressMask | KeyReleaseMask | FocusChangeMask;
        swa.override_redirect = is_popup ? True : False;
        swa.background_pixel = BlackPixel(g_dpy, g_screen);

        unsigned long mask = CWEventMask | CWBackPixel | (is_popup ? CWOverrideRedirect : 0);
        rw->xwin = XCreateWindow(g_dpy, g_root, init_x, init_y,
                                 (unsigned)info->w, (unsigned)info->h, 0,
                                 DefaultDepth(g_dpy, g_screen), InputOutput,
                                 DefaultVisual(g_dpy, g_screen), mask, &swa);
        rw->gc = XCreateGC(g_dpy, rw->xwin, 0, NULL);

        if (!is_popup) {
            XSetWMProtocols(g_dpy, rw->xwin, &g_wm_delete, 1);
            XClassHint ch = { .res_name = "nt-seamless", .res_class = "NTSeamless" };
            XSetClassHint(g_dpy, rw->xwin, &ch);
            set_window_title(rw->xwin, title);
            if (g_borderless) set_borderless(rw->xwin);
        }

        XMapWindow(g_dpy, rw->xwin);
        if (is_popup) XRaiseWindow(g_dpy, rw->xwin);
        update_x11_root_pos(rw);
        printf("[nt-x11] +Window hwnd=0x%lx %dx%d %s '%s'\n",
               (unsigned long)info->hwnd, info->w, info->h,
               is_popup ? "(popup)" : "", title);
    } else {
        rw->owner_hwnd = info->owner_hwnd;
        rw->win_x = info->x;
        rw->win_y = info->y;
        if (!is_popup) set_window_title(rw->xwin, title);
        if (is_popup && info->owner_hwnd) {
            RemoteWin *owner = find_by_hwnd(info->owner_hwnd);
            if (owner) {
                update_x11_root_pos(owner);
                int nx = owner->x11_x + (info->x - owner->win_x);
                int ny = owner->x11_y + (info->y - owner->win_y);
                XMoveResizeWindow(g_dpy, rw->xwin, nx, ny, (unsigned)info->w, (unsigned)info->h);
                rw->win_w = rw->w = info->w;
                rw->win_h = rw->h = info->h;
            }
        } else if (info->w != rw->win_w || info->h != rw->win_h) {
            rw->win_w = info->w;
            rw->win_h = info->h;
            if (rw->w != info->w || rw->h != info->h) {
                rw->w = info->w;
                rw->h = info->h;
                XResizeWindow(g_dpy, rw->xwin, (unsigned)info->w, (unsigned)info->h);
            }
        }
    }
    XFlush(g_dpy);
}

static void handle_win_destroy(const uint8_t *payload, size_t len) {
    if (len < sizeof(MsgWinDestroy)) return;
    const MsgWinDestroy *d = (const MsgWinDestroy *)payload;
    for (int i = 0; i < g_win_count; i++) {
        if (g_wins[i]->hwnd == d->hwnd) {
            printf("[nt-x11] -Window hwnd=0x%lx\n", (unsigned long)d->hwnd);
            destroy_remote_win(i);
            XFlush(g_dpy);
            return;
        }
    }
}

static void handle_win_frame(const uint8_t *payload, size_t len) {
    if (len < sizeof(MsgWinFrame)) return;
    const MsgWinFrame *f = (const MsgWinFrame *)payload;
    size_t expected = (size_t)f->h * (size_t)f->stride;
    if (sizeof(MsgWinFrame) + expected > len) return;

    RemoteWin *rw = find_by_hwnd(f->hwnd);
    if (!rw || f->w == 0 || f->h == 0) return;

    if (ensure_win_image(rw, (int)f->w, (int)f->h) < 0) return;

    const uint8_t *src = payload + sizeof(MsgWinFrame);
    uint8_t *dst = (uint8_t *)rw->ximg->data;
    int dst_stride = rw->ximg->bytes_per_line;
    size_t copy_bytes = (size_t)f->w * 4;
    if ((size_t)dst_stride < copy_bytes) copy_bytes = (size_t)dst_stride;

    for (uint32_t y = 0; y < f->h; y++) {
        memcpy(dst + (size_t)y * (size_t)dst_stride, src + (size_t)y * (size_t)f->stride, copy_bytes);
    }

    rw->has_frame = 1;
    paint_win(rw);
    XFlush(g_dpy);
}

static void start_ewmh_moveresize(RemoteWin *rw, int root_x, int root_y, int direction) {
    XUngrabPointer(g_dpy, CurrentTime);
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = rw->xwin;
    ev.xclient.message_type = g_net_wm_moveresize;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = root_x;
    ev.xclient.data.l[1] = root_y;
    ev.xclient.data.l[2] = (long)direction;
    ev.xclient.data.l[3] = 1; /* Button1 */
    ev.xclient.data.l[4] = 1; /* normal application */
    XSendEvent(g_dpy, g_root, False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    XFlush(g_dpy);
}

static int border_resize_dir(const RemoteWin *rw, int x, int y) {
    if (!g_borderless || rw->is_popup) return -1;
    const int E = 6;
    int L = (x < E);
    int R = (x >= rw->w - E);
    int T = (y < E);
    int B = (y >= rw->h - E);
    if (T && L) return 0; /* TOPLEFT */
    if (T && R) return 2; /* TOPRIGHT */
    if (B && R) return 4; /* BOTTOMRIGHT */
    if (B && L) return 6; /* BOTTOMLEFT */
    if (T)      return 1; /* TOP */
    if (R)      return 3; /* RIGHT */
    if (B)      return 5; /* BOTTOM */
    if (L)      return 7; /* LEFT */
    return -1;
}

static void handle_wm_moveresize(const uint8_t *payload, size_t len) {
    if (len < sizeof(MsgWmMoveResize)) return;
    const MsgWmMoveResize *mr = (const MsgWmMoveResize *)payload;
    RemoteWin *rw = find_by_hwnd(mr->hwnd);
    if (!rw || rw->is_popup) return;
    Window rret, cret;
    int rx = rw->last_btn_root_x, ry = rw->last_btn_root_y, wx = 0, wy = 0;
    unsigned int mask = 0;
    XQueryPointer(g_dpy, g_root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);
    start_ewmh_moveresize(rw, rx, ry, (int)mr->direction);
}

/* Convert Linux evdev keycode (X11 keycode - 8) to Windows PS/2 Set-1 scancode */
static int evdev_to_win_scancode(int evdev, uint16_t *out_scan, uint16_t *out_flags) {
    *out_flags = 0;
    if (evdev >= 1 && evdev <= 88) {
        *out_scan = (uint16_t)evdev;
        return 1;
    }
    switch (evdev) {
        case 96:  *out_scan = 0x1C; *out_flags = KEY_FLAG_EXTENDED; return 1; /* KP_Enter */
        case 97:  *out_scan = 0x1D; *out_flags = KEY_FLAG_EXTENDED; return 1; /* RCtrl */
        case 98:  *out_scan = 0x35; *out_flags = KEY_FLAG_EXTENDED; return 1; /* KP_Slash */
        case 99:  *out_scan = 0x37; *out_flags = KEY_FLAG_EXTENDED; return 1; /* PrintScreen */
        case 100: *out_scan = 0x38; *out_flags = KEY_FLAG_EXTENDED; return 1; /* RAlt */
        case 102: *out_scan = 0x47; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Home */
        case 103: *out_scan = 0x48; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Up */
        case 104: *out_scan = 0x49; *out_flags = KEY_FLAG_EXTENDED; return 1; /* PageUp */
        case 105: *out_scan = 0x4B; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Left */
        case 106: *out_scan = 0x4D; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Right */
        case 107: *out_scan = 0x4F; *out_flags = KEY_FLAG_EXTENDED; return 1; /* End */
        case 108: *out_scan = 0x50; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Down */
        case 109: *out_scan = 0x51; *out_flags = KEY_FLAG_EXTENDED; return 1; /* PageDown */
        case 110: *out_scan = 0x52; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Insert */
        case 111: *out_scan = 0x53; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Delete */
        case 125: *out_scan = 0x5B; *out_flags = KEY_FLAG_EXTENDED; return 1; /* LWin */
        case 126: *out_scan = 0x5C; *out_flags = KEY_FLAG_EXTENDED; return 1; /* RWin */
        case 127: *out_scan = 0x5D; *out_flags = KEY_FLAG_EXTENDED; return 1; /* Menu */
        default: return 0;
    }
}

static uint32_t detect_x11_dpi(void) {
    if (g_override_dpi > 0) return g_override_dpi;
    /* Read fresh RESOURCE_MANAGER root property (XResourceManagerString caches on open) */
    Atom actual_type;
    int actual_fmt;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    uint32_t dpi = 0;
    if (XGetWindowProperty(g_dpy, g_root, g_res_mgr, 0, 65536, False, XA_STRING,
                           &actual_type, &actual_fmt, &nitems, &bytes_after, &prop) == Success && prop) {
        const char *p = strstr((const char *)prop, "Xft.dpi:");
        if (p) {
            double v = atof(p + 8);
            if (v >= 72.0 && v <= 480.0) dpi = (uint32_t)(v + 0.5);
        }
        XFree(prop);
    }
    if (dpi == 0) {
        int mm = DisplayWidthMM(g_dpy, g_screen);
        int px = DisplayWidth(g_dpy, g_screen);
        if (mm > 0 && px > 0) dpi = (uint32_t)((px * 25.4 / mm) + 0.5);
        else dpi = 96;
    }
    return dpi;
}

static uint32_t detect_portal_dark_mode(void) {
    FILE *fp = popen(
        "gdbus call --session --dest org.freedesktop.portal.Desktop "
        "--object-path /org/freedesktop/portal/desktop "
        "--method org.freedesktop.portal.Settings.Read "
        "org.freedesktop.appearance color-scheme 2>/dev/null", "r");
    if (!fp) return 0;
    char buf[256] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    pclose(fp);
    buf[n] = '\0';
    /* Freedesktop portal color-scheme: 1 = prefer dark, 2 = prefer light, 0 = no pref */
    if (strstr(buf, "uint32 1") != NULL) return 1;
    return 0;
}

static void send_display_config(int force) {
    if (g_client_fd < 0) return;
    XWindowAttributes wa;
    uint32_t w = (uint32_t)DisplayWidth(g_dpy, g_screen);
    uint32_t h = (uint32_t)DisplayHeight(g_dpy, g_screen);
    if (XGetWindowAttributes(g_dpy, g_root, &wa)) {
        w = (uint32_t)wa.width;
        h = (uint32_t)wa.height;
    }
    uint32_t dpi = detect_x11_dpi();
    uint32_t dark = detect_portal_dark_mode();
    if (!force && w == g_last_sent_w && h == g_last_sent_h &&
        dpi == g_last_sent_dpi && (int)dark == g_last_sent_dark) return;
    g_last_sent_w = w; g_last_sent_h = h; g_last_sent_dpi = dpi; g_last_sent_dark = (int)dark;
    MsgDisplayConfig cfg = { .width = w, .height = h, .dpi = dpi, .dark_mode = dark };
    send_msg(MSG_DISPLAY_CONFIG, &cfg, sizeof(cfg));
    printf("[nt-x11] Synced host display config -> Windows: %ux%u @ %u DPI, %s mode\n",
           w, h, dpi, dark ? "Dark" : "Light");
    fflush(stdout);
}

static void process_x11_events(void) {
    while (XPending(g_dpy) > 0) {
        XEvent ev;
        XNextEvent(g_dpy, &ev);

        if (ev.xany.window == g_root) {
            if ((ev.type == PropertyNotify && ev.xproperty.atom == g_res_mgr) ||
                ev.type == ConfigureNotify) {
                send_display_config(0);
            }
            continue;
        }

        RemoteWin *rw = find_by_xwin(ev.xany.window);
        if (!rw) continue;

        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) {
                    paint_win(rw);
                    XFlush(g_dpy);
                }
                break;

            case ConfigureNotify: {
                /* Coalesce queued ConfigureNotify events for the same window */
                XEvent next;
                while (XPending(g_dpy) > 0) {
                    XPeekEvent(g_dpy, &next);
                    if (next.type == ConfigureNotify && next.xconfigure.window == ev.xconfigure.window) {
                        XNextEvent(g_dpy, &ev);
                    } else {
                        break;
                    }
                }
                update_x11_root_pos(rw);
                if (!rw->is_popup &&
                    (ev.xconfigure.width != rw->w || ev.xconfigure.height != rw->h)) {
                    rw->w = ev.xconfigure.width;
                    rw->h = ev.xconfigure.height;
                    if (rw->w != rw->win_w || rw->h != rw->win_h) {
                        MsgWinResize r = { .hwnd = rw->hwnd, .w = rw->w, .h = rw->h };
                        send_msg(MSG_WIN_RESIZE, &r, sizeof(r));
                    }
                }
                break;
            }

            case MotionNotify: {
                /* Coalesce queued motion events for the same window */
                XEvent next;
                while (XPending(g_dpy) > 0) {
                    XPeekEvent(g_dpy, &next);
                    if (next.type == MotionNotify && next.xmotion.window == ev.xmotion.window) {
                        XNextEvent(g_dpy, &ev);
                    } else {
                        break;
                    }
                }
                int dir = border_resize_dir(rw, ev.xmotion.x, ev.xmotion.y);
                if (dir != rw->cur_cursor_dir) {
                    rw->cur_cursor_dir = dir;
                    if (dir >= 0) XDefineCursor(g_dpy, rw->xwin, g_resize_cursors[dir]);
                    else XUndefineCursor(g_dpy, rw->xwin);
                    XFlush(g_dpy);
                }
                MsgMouse m = {
                    .hwnd = rw->hwnd,
                    .x = ev.xmotion.x,
                    .y = ev.xmotion.y,
                    .event = MOUSE_EVT_MOVE,
                    .button = 0
                };
                send_msg(MSG_MOUSE, &m, sizeof(m));
                break;
            }

            case ButtonPress:
            case ButtonRelease: {
                int btn = (int)ev.xbutton.button;
                if (btn == 4 || btn == 5) {
                    if (ev.type == ButtonPress) {
                        MsgMouse m = {
                            .hwnd = rw->hwnd,
                            .x = ev.xbutton.x,
                            .y = ev.xbutton.y,
                            .event = MOUSE_EVT_WHEEL,
                            .button = (btn == 4) ? 120 : -120
                        };
                        send_msg(MSG_MOUSE, &m, sizeof(m));
                    }
                } else if (btn >= 1 && btn <= 3) {
                    if (ev.type == ButtonPress && btn == 1) {
                        int dir = border_resize_dir(rw, ev.xbutton.x, ev.xbutton.y);
                        if (dir >= 0) {
                            start_ewmh_moveresize(rw, ev.xbutton.x_root, ev.xbutton.y_root, dir);
                            break;
                        }
                        rw->last_btn_root_x = ev.xbutton.x_root;
                        rw->last_btn_root_y = ev.xbutton.y_root;
                    }
                    MsgMouse m = {
                        .hwnd = rw->hwnd,
                        .x = ev.xbutton.x,
                        .y = ev.xbutton.y,
                        .event = (ev.type == ButtonPress) ? MOUSE_EVT_DOWN : MOUSE_EVT_UP,
                        .button = btn
                    };
                    send_msg(MSG_MOUSE, &m, sizeof(m));
                }
                break;
            }

            case KeyPress:
            case KeyRelease: {
                int evdev = (int)ev.xkey.keycode - 8;
                uint16_t scan = 0, flags = 0;
                if (evdev_to_win_scancode(evdev, &scan, &flags)) {
                    if (ev.type == KeyRelease) flags |= KEY_FLAG_UP;
                    MsgKey k = { .hwnd = rw->hwnd, .scancode = scan, .flags = flags };
                    send_msg(MSG_KEY, &k, sizeof(k));
                }
                break;
            }

            case FocusIn:
                if (!rw->is_popup && ev.xfocus.mode == NotifyNormal) {
                    MsgWinFocus f = { .hwnd = rw->hwnd };
                    send_msg(MSG_WIN_FOCUS, &f, sizeof(f));
                }
                break;

            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == g_wm_delete) {
                    MsgWinClose c = { .hwnd = rw->hwnd };
                    send_msg(MSG_WIN_CLOSE, &c, sizeof(c));
                }
                break;
        }
    }
}

static int process_rx_data(void) {
    for (;;) {
        if (g_rx_cap - g_rx_len < 262144) {
            size_t new_cap = g_rx_cap ? g_rx_cap * 2 : 4 * 1024 * 1024;
            while (new_cap - g_rx_len < 262144) new_cap *= 2;
            uint8_t *nb = (uint8_t *)realloc(g_rx_buf, new_cap);
            if (!nb) return -1;
            g_rx_buf = nb;
            g_rx_cap = new_cap;
        }

        ssize_t n = recv(g_client_fd, g_rx_buf + g_rx_len, g_rx_cap - g_rx_len, 0);
        if (n == 0) {
            fprintf(stderr, "[nt-x11] recv EOF\n");
            return -1;
        }
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EINTR) continue;
            fprintf(stderr, "[nt-x11] recv error: %s\n", strerror(errno));
            return -1;
        }
        g_rx_len += (size_t)n;
        if (g_rx_len > 16 * 1024 * 1024) break; /* parse before growing further */
    }

    size_t pos = 0;
    while (g_rx_len - pos >= sizeof(MsgHeader)) {
        MsgHeader mh;
        memcpy(&mh, g_rx_buf + pos, sizeof(mh));
        if (mh.length > 64u * 1024u * 1024u) {
            fprintf(stderr, "[nt-x11] invalid msg length: %u\n", mh.length);
            return -1;
        }
        if (g_rx_len - pos < sizeof(MsgHeader) + mh.length) break;

        const uint8_t *payload = g_rx_buf + pos + sizeof(MsgHeader);
        switch (mh.type) {
            case MSG_WIN_INFO:      handle_win_info(payload, mh.length); break;
            case MSG_WIN_DESTROY:   handle_win_destroy(payload, mh.length); break;
            case MSG_WIN_FRAME:     handle_win_frame(payload, mh.length); break;
            case MSG_WM_MOVERESIZE: handle_wm_moveresize(payload, mh.length); break;
            default: break;
        }
        pos += sizeof(MsgHeader) + mh.length;
    }

    if (pos > 0) {
        if (pos < g_rx_len) memmove(g_rx_buf, g_rx_buf + pos, g_rx_len - pos);
        g_rx_len -= pos;
    }
    return 0;
}

static int make_listen_vsock(int port) {
    int fd = socket(AF_VSOCK, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket(AF_VSOCK)"); return -1; }
    struct sockaddr_vm addr;
    memset(&addr, 0, sizeof(addr));
    addr.svm_family = AF_VSOCK;
    addr.svm_cid = VMADDR_CID_ANY;
    addr.svm_port = (unsigned int)port;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind(AF_VSOCK)");
        close(fd);
        return -1;
    }
    if (listen(fd, 4) < 0) { perror("listen"); close(fd); return -1; }
    return fd;
}

static int make_listen_tcp(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { perror("socket(AF_INET)"); return -1; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind(AF_INET)");
        close(fd);
        return -1;
    }
    if (listen(fd, 4) < 0) { perror("listen"); close(fd); return -1; }
    return fd;
}

int main(int argc, char **argv) {
    int use_tcp = 0;
    int port = NT_SEAMLESS_PORT;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--tcp") == 0) use_tcp = 1;
        else if (strcmp(argv[i], "--borderless") == 0) g_borderless = 1;
        else if (strcmp(argv[i], "--decorated") == 0) g_borderless = 0;
        else if (strcmp(argv[i], "--dpi") == 0 && i + 1 < argc) g_override_dpi = (uint32_t)atoi(argv[++i]);
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: %s [--tcp] [--borderless|--decorated] [--dpi N] [--port PORT]\n", argv[0]);
            return 0;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    g_dpy = XOpenDisplay(NULL);
    if (!g_dpy) {
        fprintf(stderr, "Cannot open X11 DISPLAY\n");
        return 1;
    }
    XSetErrorHandler(x11_error_handler);
    g_screen = DefaultScreen(g_dpy);
    g_root = RootWindow(g_dpy, g_screen);
    g_wm_delete = XInternAtom(g_dpy, "WM_DELETE_WINDOW", False);
    g_net_wm_name = XInternAtom(g_dpy, "_NET_WM_NAME", False);
    g_utf8_string = XInternAtom(g_dpy, "UTF8_STRING", False);
    g_motif_hints = XInternAtom(g_dpy, "_MOTIF_WM_HINTS", False);
    g_net_wm_moveresize = XInternAtom(g_dpy, "_NET_WM_MOVERESIZE", False);
    g_res_mgr = XInternAtom(g_dpy, "RESOURCE_MANAGER", False);
    XSelectInput(g_dpy, g_root, PropertyChangeMask | StructureNotifyMask);
    g_resize_cursors[0] = XCreateFontCursor(g_dpy, XC_top_left_corner);
    g_resize_cursors[1] = XCreateFontCursor(g_dpy, XC_top_side);
    g_resize_cursors[2] = XCreateFontCursor(g_dpy, XC_top_right_corner);
    g_resize_cursors[3] = XCreateFontCursor(g_dpy, XC_right_side);
    g_resize_cursors[4] = XCreateFontCursor(g_dpy, XC_bottom_right_corner);
    g_resize_cursors[5] = XCreateFontCursor(g_dpy, XC_bottom_side);
    g_resize_cursors[6] = XCreateFontCursor(g_dpy, XC_bottom_left_corner);
    g_resize_cursors[7] = XCreateFontCursor(g_dpy, XC_left_side);
    g_use_shm = XShmQueryExtension(g_dpy) ? 1 : 0;

    int listen_fd = use_tcp ? make_listen_tcp(port) : make_listen_vsock(port);
    if (listen_fd < 0) return 1;
    fcntl(listen_fd, F_SETFL, fcntl(listen_fd, F_GETFL, 0) | O_NONBLOCK);

    printf("[nt-x11] Listening on %s port %d (XShm=%d, borderless=%d)\n",
           use_tcp ? "TCP" : "AF_VSOCK", port, g_use_shm, g_borderless);
    fflush(stdout);

    int x11_fd = ConnectionNumber(g_dpy);

    /* Monitor XDG Desktop Portal Settings changes (Dark/Light mode live updates) */
    FILE *portal_mon = popen(
        "gdbus monitor --session --dest org.freedesktop.portal.Desktop "
        "--object-path /org/freedesktop/portal/desktop 2>/dev/null", "r");
    int portal_fd = portal_mon ? fileno(portal_mon) : -1;
    if (portal_fd >= 0) {
        fcntl(portal_fd, F_SETFL, fcntl(portal_fd, F_GETFL, 0) | O_NONBLOCK);
    }

    while (!g_quit) {
        struct pollfd pfds[4];
        int nfds = 0;

        pfds[nfds].fd = x11_fd;
        pfds[nfds].events = POLLIN;
        nfds++;

        pfds[nfds].fd = listen_fd;
        pfds[nfds].events = POLLIN;
        nfds++;

        int client_idx = -1;
        if (g_client_fd >= 0) {
            client_idx = nfds;
            pfds[nfds].fd = g_client_fd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }

        int portal_idx = -1;
        if (portal_fd >= 0) {
            portal_idx = nfds;
            pfds[nfds].fd = portal_fd;
            pfds[nfds].events = POLLIN;
            nfds++;
        }

        if (poll(pfds, (nfds_t)nfds, 100) < 0) {
            if (errno == EINTR) continue;
            break;
        }

        if (pfds[0].revents & POLLIN) {
            process_x11_events();
        }

        if (portal_idx >= 0 && (pfds[portal_idx].revents & POLLIN)) {
            char tmp[2048];
            int saw_color = 0;
            ssize_t n;
            while ((n = read(portal_fd, tmp, sizeof(tmp) - 1)) > 0) {
                tmp[n] = '\0';
                if (strstr(tmp, "color-scheme") != NULL) saw_color = 1;
            }
            if (saw_color) send_display_config(0);
        }

        if (pfds[1].revents & POLLIN) {
            int nfd = accept(listen_fd, NULL, NULL);
            if (nfd >= 0) {
                if (g_client_fd >= 0) {
                    close(g_client_fd);
                    destroy_all_windows();
                }
                g_client_fd = nfd;
                g_rx_len = 0;
                fcntl(g_client_fd, F_SETFL, fcntl(g_client_fd, F_GETFL, 0) | O_NONBLOCK);
                if (use_tcp) {
                    int one = 1;
                    setsockopt(g_client_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
                }
                printf("[nt-x11] Windows nt-agent connected!\n");
                fflush(stdout);
                send_display_config(1);
            }
        }

        if (client_idx >= 0 && (pfds[client_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            if (process_rx_data() < 0) {
                printf("[nt-x11] Windows nt-agent disconnected.\n");
                fflush(stdout);
                close(g_client_fd);
                g_client_fd = -1;
                g_rx_len = 0;
                destroy_all_windows();
            }
        }
    }

    destroy_all_windows();
    if (portal_mon) pclose(portal_mon);
    if (g_client_fd >= 0) close(g_client_fd);
    close(listen_fd);
    free(g_rx_buf);
    XCloseDisplay(g_dpy);
    return 0;
}
