#include "rail_internal.h"

static uint32_t g_last_kbd_sync = 0xFFFFFFFFu;

void init_xinput2(void) {
    int ev, err;
    if (!XQueryExtension(g_dpy, "XInputExtension", &g_xi_opcode, &ev, &err)) {
        g_xi_opcode = -1;
        return;
    }
    int major = 2, minor = 0;
    if (XIQueryVersion(g_dpy, &major, &minor) != Success) {
        g_xi_opcode = -1;
        return;
    }
    unsigned char mask_bytes[XIMaskLen(XI_LASTEVENT)];
    memset(mask_bytes, 0, sizeof(mask_bytes));
    XISetMask(mask_bytes, XI_RawMotion);
    XIEventMask em = { .deviceid = XIAllMasterDevices, .mask_len = (int)sizeof(mask_bytes), .mask = mask_bytes };
    XISelectEvents(g_dpy, DefaultRootWindow(g_dpy), &em, 1);
}

void update_pointer_lock(void) {
    RailWin *want = NULL;
    if (g_focused_rw && !g_focused_rw->is_popup && g_focused_rw->mapped &&
        !g_focused_rw->in_local_move && !g_ptr_lock_user_escaped &&
        g_shm_lock_hwnd != 0 && g_shm_lock_hwnd == g_focused_rw->windowId) {
        want = g_focused_rw;
    }
    if (want == g_ptr_locked_rw) return;

    if (g_ptr_locked_rw && !want) {
        telem("PTR_LOCK OFF wid=0x%x", g_ptr_locked_rw->windowId);
        XUngrabPointer(g_dpy, CurrentTime);
        XFlush(g_dpy);
        g_ptr_locked_rw = NULL;
        g_rel_acc_x = g_rel_acc_y = 0.0;
        return;
    }
    if (want) {
        int rc = XGrabPointer(g_dpy, want->xwin, True,
                              ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                              GrabModeAsync, GrabModeAsync,
                              want->xwin, g_blank_cursor, CurrentTime);
        if (rc == GrabSuccess) {
            g_ptr_locked_rw = want;
            g_rel_acc_x = g_rel_acc_y = 0.0;
            telem("PTR_LOCK ON wid=0x%x", want->windowId);
            XFlush(g_dpy);
        }
    }
}

void release_all_held_inputs(rdpInput *input) {
    if (input) {
        for (uint32_t code = 0; code < 512; code++) {
            if (g_held_keys[code]) {
                freerdp_input_send_keyboard_event_ex(input, FALSE, FALSE, code);
                g_held_keys[code] = 0;
            }
        }
    }
    for (int btn = 1; btn <= 3; btn++) {
        if (g_held_btns[btn]) {
            send_mouse_event_fast(0, 0, NT_SHM_MOUSE_UP_NOMOVE, (int16_t)btn);
            g_held_btns[btn] = 0;
        }
    }
}

void sync_kbd_locks(rdpInput *input, int force) {
    if (!input || !g_dpy) return;
    XkbStateRec xst;
    memset(&xst, 0, sizeof(xst));
    UINT32 flags = 0;
    if (XkbGetState(g_dpy, XkbUseCoreKbd, &xst) == Success) {
        if (xst.locked_mods & LockMask) flags |= KBD_SYNC_CAPS_LOCK;
        if (xst.locked_mods & Mod2Mask) flags |= KBD_SYNC_NUM_LOCK;
    }
    unsigned int ind = 0;
    if (XkbGetIndicatorState(g_dpy, XkbUseCoreKbd, &ind) == Success) {
        if (ind & 1u) flags |= KBD_SYNC_CAPS_LOCK;
        if (ind & 2u) flags |= KBD_SYNC_NUM_LOCK;
        if (ind & 4u) flags |= KBD_SYNC_SCROLL_LOCK;
    }
    if (force || flags != g_last_kbd_sync) {
        g_last_kbd_sync = flags;
        freerdp_input_send_synchronize_event(input, flags);
    }
}

int evdev_to_rdp_scancode(int evdev, uint32_t *out_code) {
    if (evdev >= 1 && evdev <= 88) { *out_code = (uint32_t)evdev; return 1; }
    switch (evdev) {
        case 96:  *out_code = 0x11C; return 1; /* KP_Enter */
        case 97:  *out_code = 0x11D; return 1; /* RCtrl */
        case 98:  *out_code = 0x135; return 1; /* KP_Slash */
        case 99:  *out_code = 0x137; return 1; /* PrintScreen */
        case 100: *out_code = 0x138; return 1; /* RAlt */
        case 102: *out_code = 0x147; return 1; /* Home */
        case 103: *out_code = 0x148; return 1; /* Up */
        case 104: *out_code = 0x149; return 1; /* PageUp */
        case 105: *out_code = 0x14B; return 1; /* Left */
        case 106: *out_code = 0x14D; return 1; /* Right */
        case 107: *out_code = 0x14F; return 1; /* End */
        case 108: *out_code = 0x150; return 1; /* Down */
        case 109: *out_code = 0x151; return 1; /* PageDown */
        case 110: *out_code = 0x152; return 1; /* Insert */
        case 111: *out_code = 0x153; return 1; /* Delete */
        case 125: *out_code = 0x15B; return 1; /* LWin */
        case 126: *out_code = 0x15C; return 1; /* RWin */
        case 127: *out_code = 0x15D; return 1; /* Menu */
        default: return 0;
    }
}

void send_rail_window_move(RailWin *rw) {
    if (!g_ctx || !g_ctx->rail || !g_ctx->rail->ClientWindowMove) return;
    int ml = rw->has_norm_margins ? rw->norm_ml : rw->margin_l;
    int mt = rw->has_norm_margins ? rw->norm_mt : rw->margin_t;
    int mr = rw->has_norm_margins ? rw->norm_mr : rw->margin_r;
    int mb = rw->has_norm_margins ? rw->norm_mb : rw->margin_b;
    RAIL_WINDOW_MOVE_ORDER mv;
    memset(&mv, 0, sizeof(mv));
    mv.windowId = rw->windowId;
    mv.left   = (INT16)(rw->x11_x - ml);
    mv.top    = (INT16)(rw->x11_y - mt);
    mv.right  = (INT16)(rw->x11_x + rw->x11_w + mr);
    mv.bottom = (INT16)(rw->x11_y + rw->x11_h + mb);
    rw->vis_x = rw->x11_x;
    rw->vis_y = rw->x11_y;
    telem("SEND_WIN_MOVE wid=0x%x send=(%d,%d %dx%d) x11=(%d,%d %dx%d) m=(%d,%d,%d,%d)",
          rw->windowId, mv.left, mv.top, mv.right - mv.left, mv.bottom - mv.top,
          rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, ml, mt, mr, mb);
    (void)g_ctx->rail->ClientWindowMove(g_ctx->rail, &mv);
}

/* ==================== Standard X11 XIM <-> IVSHMEM/TSF IME Bridge ==================== */

int utf8_to_cp(const char *s, int nbytes, uint32_t *out, int max_cp) {
    int i = 0, n = 0;
    while (i < nbytes && n < max_cp) {
        unsigned char c = (unsigned char)s[i];
        uint32_t cp = 0;
        int len = 1;
        if (c < 0x80) {
            cp = c; len = 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < nbytes) {
            cp = ((uint32_t)(c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
            len = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < nbytes) {
            cp = ((uint32_t)(c & 0x0F) << 12) |
                 (((uint32_t)((unsigned char)s[i + 1] & 0x3F)) << 6) |
                 ((unsigned char)s[i + 2] & 0x3F);
            len = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < nbytes) {
            cp = ((uint32_t)(c & 0x07) << 18) |
                 (((uint32_t)((unsigned char)s[i + 1] & 0x3F)) << 12) |
                 (((uint32_t)((unsigned char)s[i + 2] & 0x3F)) << 6) |
                 ((unsigned char)s[i + 3] & 0x3F);
            len = 4;
        } else {
            i++;
            continue;
        }
        out[n++] = cp;
        i += len;
    }
    return n;
}

uint32_t cp_to_utf16(const uint32_t *cp, int ncp, int caret_cp,
                     uint16_t *out, uint32_t max_u16, uint32_t *out_caret) {
    uint32_t len = 0;
    uint32_t caret_u16 = 0;
    for (int i = 0; i < ncp; i++) {
        if (i == caret_cp) caret_u16 = len;
        uint32_t v = cp[i];
        if (v <= 0xFFFFu) {
            if (len + 1 > max_u16) break;
            out[len++] = (uint16_t)v;
        } else if (v <= 0x10FFFFu) {
            if (len + 2 > max_u16) break;
            v -= 0x10000u;
            out[len++] = (uint16_t)(0xD800u + (v >> 10));
            out[len++] = (uint16_t)(0xDC00u + (v & 0x3FFu));
        }
    }
    if (caret_cp >= ncp) caret_u16 = len;
    if (out_caret) *out_caret = caret_u16;
    return len;
}

void push_ime_cmd(uint32_t kind, const uint16_t *u16, uint32_t len, uint32_t caret) {
    if (len > NT_IME_MAX_CHARS) len = NT_IME_MAX_CHARS;
    if (caret > len) caret = len;

    if (shm_agent_alive()) {
        uint32_t w = __atomic_load_n(&g_shm_hdr->ime.cmd_write_idx, __ATOMIC_RELAXED);
        uint32_t r = __atomic_load_n(&g_shm_hdr->ime.cmd_read_idx, __ATOMIC_ACQUIRE);
        if ((uint32_t)(w - r) < NT_IME_RING_SZ) {
            NtShmImeCmd *slot = &g_shm_hdr->ime.cmd_ring[w & (NT_IME_RING_SZ - 1u)];
            slot->kind = kind;
            slot->len = len;
            slot->caret = caret;
            slot->seq = 0;
            if (len > 0 && u16) memcpy(slot->text, u16, (size_t)len * sizeof(uint16_t));
            __atomic_store_n(&g_shm_hdr->ime.cmd_write_idx, w + 1u, __ATOMIC_RELEASE);
            return;
        }
    }

    if (kind == NT_IME_CMD_COMMIT && u16 && len > 0 && g_ctx && g_ctx->common.context.input) {
        rdpInput *inp = g_ctx->common.context.input;
        for (uint32_t i = 0; i < len; i++) {
            freerdp_input_send_unicode_keyboard_event(inp, 0, u16[i]);
            freerdp_input_send_unicode_keyboard_event(inp, KBD_FLAGS_RELEASE, u16[i]);
        }
    }
}

static int xim_preedit_start_cb(XIC xic, XPointer client_data, XPointer call_data) {
    (void)xic; (void)call_data;
    RailWin *rw = (RailWin *)client_data;
    if (rw) {
        rw->preedit_len = 0;
        rw->preedit_caret = 0;
    }
    return (int)NT_IME_MAX_CHARS;
}

static void xim_preedit_done_cb(XIC xic, XPointer client_data, XPointer call_data) {
    (void)xic; (void)call_data;
    RailWin *rw = (RailWin *)client_data;
    if (rw && rw->preedit_len > 0) {
        rw->preedit_len = 0;
        rw->preedit_caret = 0;
        push_ime_cmd(NT_IME_CMD_CANCEL, NULL, 0, 0);
    }
}

static void xim_preedit_draw_cb(XIC xic, XPointer client_data, XIMPreeditDrawCallbackStruct *call) {
    (void)xic;
    RailWin *rw = (RailWin *)client_data;
    if (!rw || !call) return;

    int first = call->chg_first;
    int del   = call->chg_length;
    if (first < 0) first = 0;
    if (first > rw->preedit_len) first = rw->preedit_len;
    if (del < 0) del = 0;
    if (first + del > rw->preedit_len) del = rw->preedit_len - first;

    uint32_t ins[NT_IME_MAX_CHARS];
    int ins_len = 0;
    if (call->text && call->text->length > 0) {
        if (call->text->encoding_is_wchar && call->text->string.wide_char) {
            int n = (int)call->text->length;
            if (n > (int)NT_IME_MAX_CHARS) n = (int)NT_IME_MAX_CHARS;
            for (int i = 0; i < n; i++) ins[ins_len++] = (uint32_t)call->text->string.wide_char[i];
        } else if (!call->text->encoding_is_wchar && call->text->string.multi_byte) {
            const char *mb = call->text->string.multi_byte;
            ins_len = utf8_to_cp(mb, (int)strlen(mb), ins, (int)NT_IME_MAX_CHARS);
        }
    }

    int tail_start = first + del;
    int tail_len   = rw->preedit_len - tail_start;
    if (first + ins_len + tail_len > (int)NT_IME_MAX_CHARS) {
        ins_len = (int)NT_IME_MAX_CHARS - first - tail_len;
        if (ins_len < 0) { ins_len = 0; tail_len = (int)NT_IME_MAX_CHARS - first; }
    }
    if (tail_len > 0) {
        memmove(&rw->preedit_cp[first + ins_len], &rw->preedit_cp[tail_start],
                (size_t)tail_len * sizeof(uint32_t));
    }
    if (ins_len > 0) {
        memcpy(&rw->preedit_cp[first], ins, (size_t)ins_len * sizeof(uint32_t));
    }
    rw->preedit_len = first + ins_len + tail_len;
    rw->preedit_caret = call->caret;
    if (rw->preedit_caret < 0) rw->preedit_caret = 0;
    if (rw->preedit_caret > rw->preedit_len) rw->preedit_caret = rw->preedit_len;

    uint16_t u16[NT_IME_MAX_CHARS];
    uint32_t caret_u16 = 0;
    uint32_t u16_len = cp_to_utf16(rw->preedit_cp, rw->preedit_len, rw->preedit_caret,
                                   u16, NT_IME_MAX_CHARS, &caret_u16);
    push_ime_cmd(NT_IME_CMD_PREEDIT, u16, u16_len, caret_u16);
}

static void xim_preedit_caret_cb(XIC xic, XPointer client_data, XIMPreeditCaretCallbackStruct *call) {
    (void)xic;
    RailWin *rw = (RailWin *)client_data;
    if (!rw || !call) return;
    if (call->direction == XIMAbsolutePosition) {
        rw->preedit_caret = call->position;
        if (rw->preedit_caret < 0) rw->preedit_caret = 0;
        if (rw->preedit_caret > rw->preedit_len) rw->preedit_caret = rw->preedit_len;
        call->position = rw->preedit_caret;
        uint16_t u16[NT_IME_MAX_CHARS];
        uint32_t caret_u16 = 0;
        uint32_t u16_len = cp_to_utf16(rw->preedit_cp, rw->preedit_len, rw->preedit_caret,
                                       u16, NT_IME_MAX_CHARS, &caret_u16);
        push_ime_cmd(NT_IME_CMD_PREEDIT, u16, u16_len, caret_u16);
    }
}

void init_xim(void) {
    g_xim = XOpenIM(g_dpy, NULL, NULL, NULL);
    if (!g_xim) {
        fprintf(stderr, "[nt-rail] XOpenIM failed (check XMODIFIERS / locale), IME disabled\n");
        return;
    }
    XIMStyles *styles = NULL;
    XIMStyle best = 0;
    if (XGetIMValues(g_xim, XNQueryInputStyle, &styles, NULL) == NULL && styles) {
        const XIMStyle prefs[] = {
            XIMPreeditCallbacks | XIMStatusNothing,
            XIMPreeditPosition  | XIMStatusNothing,
            XIMPreeditNothing   | XIMStatusNothing,
            XIMPreeditNone      | XIMStatusNothing
        };
        for (size_t p = 0; p < sizeof(prefs) / sizeof(prefs[0]) && !best; p++) {
            for (unsigned short i = 0; i < styles->count_styles; i++) {
                if (styles->supported_styles[i] == prefs[p]) { best = prefs[p]; break; }
            }
        }
        XFree(styles);
    }
    if (!best) best = XIMPreeditNothing | XIMStatusNothing;
    g_xim_style = best;
    printf("[nt-rail] XIM connected (style=0x%lx, inline_preedit=%d)\n",
           (unsigned long)g_xim_style, (g_xim_style & XIMPreeditCallbacks) ? 1 : 0);
    fflush(stdout);
}

void update_xic_spot(RailWin *rw, int sx, int sy) {
    if (!rw || !rw->xic) return;
    if (rw->x11_w > 0) {
        if (sx < 0) sx = 0;
        if (sx > rw->x11_w) sx = rw->x11_w;
    }
    if (rw->x11_h > 0) {
        if (sy < 0) sy = 0;
        if (sy > rw->x11_h) sy = rw->x11_h;
    }
    if (sx == rw->spot_x && sy == rw->spot_y) return;
    XPoint pt = { (short)sx, (short)sy };
    XVaNestedList attr = XVaCreateNestedList(0, XNSpotLocation, &pt, NULL);
    if (attr) {
        XSetICValues(rw->xic, XNPreeditAttributes, attr, NULL);
        XFree(attr);
    }
    rw->spot_x = sx;
    rw->spot_y = sy;
}

void create_xic_for_win(RailWin *rw) {
    if (!g_xim || !rw || rw->is_popup || !rw->xwin || rw->xic) return;
    if (g_xim_style & XIMPreeditCallbacks) {
        XIMCallback cb_start = { (XPointer)rw, (XIMProc)(void *)xim_preedit_start_cb };
        XIMCallback cb_done  = { (XPointer)rw, (XIMProc)(void *)xim_preedit_done_cb };
        XIMCallback cb_draw  = { (XPointer)rw, (XIMProc)(void *)xim_preedit_draw_cb };
        XIMCallback cb_caret = { (XPointer)rw, (XIMProc)(void *)xim_preedit_caret_cb };
        XPoint spot = { 100, 100 };
        XVaNestedList pre = XVaCreateNestedList(
            0,
            XNPreeditStartCallback, &cb_start,
            XNPreeditDoneCallback,  &cb_done,
            XNPreeditDrawCallback,  &cb_draw,
            XNPreeditCaretCallback, &cb_caret,
            XNSpotLocation,         &spot,
            NULL);
        rw->xic = XCreateIC(g_xim,
                            XNInputStyle, g_xim_style,
                            XNClientWindow, rw->xwin,
                            XNFocusWindow, rw->xwin,
                            XNPreeditAttributes, pre,
                            NULL);
        XFree(pre);
        if (!rw->xic) {
            XVaNestedList pre2 = XVaCreateNestedList(
                0,
                XNPreeditStartCallback, &cb_start,
                XNPreeditDoneCallback,  &cb_done,
                XNPreeditDrawCallback,  &cb_draw,
                XNPreeditCaretCallback, &cb_caret,
                NULL);
            rw->xic = XCreateIC(g_xim,
                                XNInputStyle, g_xim_style,
                                XNClientWindow, rw->xwin,
                                XNFocusWindow, rw->xwin,
                                XNPreeditAttributes, pre2,
                                NULL);
            XFree(pre2);
        }
    }
    if (!rw->xic) {
        XPoint spot = { 100, 100 };
        XVaNestedList pre = XVaCreateNestedList(0, XNSpotLocation, &spot, NULL);
        rw->xic = XCreateIC(g_xim,
                            XNInputStyle, XIMPreeditNothing | XIMStatusNothing,
                            XNClientWindow, rw->xwin,
                            XNFocusWindow, rw->xwin,
                            XNPreeditAttributes, pre,
                            NULL);
        XFree(pre);
    }
}

void poll_shm_ime(void) {
    if (!shm_agent_alive()) return;
    uint32_t sseq = __atomic_load_n(&g_shm_hdr->ime.state_seq, __ATOMIC_ACQUIRE);
    if (sseq == g_shm_last_ime_seq) return;
    g_shm_last_ime_seq = sseq;

    if (!g_shm_hdr->ime.caret_valid) return;
    RailWin *rw = find_by_wid(g_shm_hdr->ime.focus_hwnd);
    if (!rw || rw->is_popup || !rw->xic) rw = g_focused_rw;
    if (!rw || !rw->xic) return;

    int sx = g_shm_hdr->ime.caret_x - rw->x11_x;
    int sy = g_shm_hdr->ime.caret_y + g_shm_hdr->ime.caret_h - rw->x11_y;
    update_xic_spot(rw, sx, sy);
}

void send_mouse_event_fast(int gx, int gy, uint16_t kind, int16_t data) {
    if (kind != NT_SHM_MOUSE_REL_MOVE && kind != NT_SHM_MOUSE_RAISE &&
        kind != NT_SHM_MOUSE_PARK && gx != INT32_MIN) {
        if (gx < 0) gx = 0;
        if (gy < 0) gy = 0;
    }

    if (shm_agent_alive()) {
        uint32_t widx = __atomic_load_n(&g_shm_hdr->input_write_idx, __ATOMIC_RELAXED);
        uint32_t ridx = __atomic_load_n(&g_shm_hdr->input_read_idx, __ATOMIC_ACQUIRE);
        if ((widx - ridx) < (NT_SHM_INPUT_RING_SZ - 1u)) {
            NtShmMouseEvt *ev = &g_shm_hdr->input_ring[widx & (NT_SHM_INPUT_RING_SZ - 1u)];
            ev->x = gx;
            ev->y = gy;
            ev->kind = kind;
            ev->data = data;
            __atomic_store_n(&g_shm_hdr->input_write_idx, widx + 1u, __ATOMIC_RELEASE);
            return;
        }
    }

    if (kind == NT_SHM_MOUSE_RAISE || kind == NT_SHM_MOUSE_PARK) return;

    rdpInput *input = g_ctx ? g_ctx->common.context.input : NULL;
    if (!input) return;
    if (kind == NT_SHM_MOUSE_MOVE) {
        freerdp_input_send_mouse_event(input, PTR_FLAGS_MOVE, (UINT16)gx, (UINT16)gy);
    } else if (kind == NT_SHM_MOUSE_WHEEL) {
        UINT16 flags = PTR_FLAGS_WHEEL | (data > 0 ? 0x0078 : (PTR_FLAGS_WHEEL_NEGATIVE | 0x0088));
        freerdp_input_send_mouse_event(input, flags, (UINT16)gx, (UINT16)gy);
    } else {
        UINT16 flags = (kind == NT_SHM_MOUSE_DOWN) ? PTR_FLAGS_DOWN : 0;
        if (data == 1) flags |= PTR_FLAGS_BUTTON1;
        else if (data == 2) flags |= PTR_FLAGS_BUTTON3;
        else if (data == 3) flags |= PTR_FLAGS_BUTTON2;
        else return;
        freerdp_input_send_mouse_event(input, flags, (UINT16)gx, (UINT16)gy);
    }
}

void park_windows_cursor(void) {
    if (g_cursor_park_mode == NT_PARK_MONITOR && g_park_mon_w > 0) {
        send_mouse_event_fast(g_park_x, g_park_y, NT_SHM_MOUSE_MOVE, 0);
    } else if (g_cursor_park_mode == NT_PARK_WINDOW) {
        send_mouse_event_fast(0, 0, NT_SHM_MOUSE_PARK, 1);
    }
}

void finish_local_move(RailWin *rw) {
    Window rret, cret;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    XQueryPointer(g_dpy, g_root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);
    telem("FINISH_LOCAL_MV wid=0x%x x11=(%d,%d %dx%d) wm_max=%d ptr=(%d,%d) btn1=%d",
          rw->windowId, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
          rw->wm_maximized, rx, ry, (mask & Button1Mask) ? 1 : 0);
    rw->in_local_move = 0;
    rw->local_move_dir = -1;
    rw->btn1_is_down = 0;
    /* Only release in Windows if button 1 is still held; sending a redundant second
     * LEFTUP after handoff can trigger a WinUI3/DWM caption button (e.g. X close). */
    if (g_held_btns[1]) {
        send_mouse_event_fast(rx, ry, NT_SHM_MOUSE_UP_NOMOVE, 1);
        g_held_btns[1] = 0;
    }
    push_desired_geom(rw, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h, rw->wm_maximized);
    if (rx >= rw->x11_x && rx < rw->x11_x + rw->x11_w &&
        ry >= rw->x11_y && ry < rw->x11_y + rw->x11_h) {
        send_mouse_event_fast(rx, ry, NT_SHM_MOUSE_MOVE, 0);
    }
}

void flush_pending_window_moves(void) {
    int64_t t = now_ms();
    Window rret, cret;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    int queried = 0;

    for (int i = 0; i < g_win_count; i++) {
        RailWin *rw = g_wins[i];
        if (!rw->in_local_move) continue;
        if (t - rw->last_cfg_ms < 35 || t - rw->last_ptr_poll_ms < 35) continue;
        rw->last_ptr_poll_ms = t;
        if (!queried) {
            XQueryPointer(g_dpy, g_root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);
            queried = 1;
        }
        if (!(mask & Button1Mask)) {
            telem("FLUSH_END_LMV wid=0x%x ptr=(%d,%d) btn1=0", rw->windowId, rx, ry);
            finish_local_move(rw);
        }
    }

    if (g_enable_wm_snap && t < g_drag_watch_until_ms && (t - g_last_kwin_poll_ms >= 60)) {
        g_last_kwin_poll_ms = t;
        if (!queried) XQueryPointer(g_dpy, g_root, &rret, &cret, &rx, &ry, &wx, &wy, &mask);
        for (int i = 0; i < g_win_count; i++) {
            RailWin *rw = g_wins[i];
            if (!rw->mapped || rw->is_popup) continue;
            Window child;
            int ax = 0, ay = 0;
            XTranslateCoordinates(g_dpy, rw->xwin, g_root, 0, 0, &ax, &ay, &child);
            XWindowAttributes wa;
            int aw = 0, ah = 0;
            if (XGetWindowAttributes(g_dpy, rw->xwin, &wa)) { aw = wa.width; ah = wa.height; }
            telem("WM_SNAP wid=0x%x ptr=(%d,%d) btn1=%d wm_pos=(%d,%d %dx%d) x11=(%d,%d %dx%d) vis=(%d,%d) lmv=%d gen=%u/%u",
                  rw->windowId, rx, ry, (mask & Button1Mask) ? 1 : 0,
                  ax, ay, aw, ah, rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
                  rw->vis_x, rw->vis_y, rw->in_local_move, rw->acked_gen, rw->desired_gen);
        }
    }
}

void send_rail_syscommand(uint32_t wid, uint16_t cmd) {
    if (!g_ctx || !g_ctx->rail || !g_ctx->rail->ClientSystemCommand) return;
    RAIL_SYSCOMMAND_ORDER sc = { .windowId = wid, .command = cmd };
    (void)g_ctx->rail->ClientSystemCommand(g_ctx->rail, &sc);
}

void process_x11_events(void) {
    rdpInput *input = g_ctx ? g_ctx->common.context.input : NULL;

    while (XPending(g_dpy) > 0) {
        XEvent ev;
        XNextEvent(g_dpy, &ev);

        if (ev.type == GenericEvent && g_xi_opcode >= 0 && ev.xcookie.extension == g_xi_opcode &&
            XGetEventData(g_dpy, &ev.xcookie)) {
            if (ev.xcookie.evtype == XI_RawMotion && g_ptr_locked_rw) {
                const XIRawEvent *re = (const XIRawEvent *)ev.xcookie.data;
                double dx = 0.0, dy = 0.0;
                const double *vals = re->raw_values;
                int vi = 0;
                for (int k = 0; k < re->valuators.mask_len * 8; k++) {
                    if (XIMaskIsSet(re->valuators.mask, k)) {
                        if (k == 0) dx = vals[vi];
                        else if (k == 1) dy = vals[vi];
                        vi++;
                    }
                }
                g_rel_acc_x += dx;
                g_rel_acc_y += dy;
                int ix = (int)g_rel_acc_x;
                int iy = (int)g_rel_acc_y;
                if (ix != 0 || iy != 0) {
                    g_rel_acc_x -= (double)ix;
                    g_rel_acc_y -= (double)iy;
                    send_mouse_event_fast(ix, iy, NT_SHM_MOUSE_REL_MOVE, 0);
                }
            }
            XFreeEventData(g_dpy, &ev.xcookie);
            continue;
        }

        if (g_xim && XFilterEvent(&ev, None)) {
            continue;
        }

        if (rail_xdnd_handle_x11_event(&ev)) {
            continue;
        }

        if (nt_clip_handle_x11_event(&ev)) {
            continue;
        }

        if (g_shm_evt_base > 0 && ev.type == g_shm_evt_base + ShmCompletion) {
            XShmCompletionEvent *se = (XShmCompletionEvent *)&ev;
            for (int i = 0; i < g_win_count; i++) {
                for (int b = 0; b < 2; b++) {
                    if (g_wins[i]->shm_attached[b] && g_wins[i]->shminfo[b].shmseg == se->shmseg) {
                        g_wins[i]->shm_busy[b] = 0;
                    }
                }
            }
            continue;
        }

        if (ev.xany.window == g_root) {
            if (ev.type == PropertyNotify) {
                if (ev.xproperty.atom == g_net_active_window) {
                    log_root_active_window();
                } else if (ev.xproperty.atom == g_net_client_list_stacking) {
                    sync_rail_zorder_from_wm();
                }
            }
            continue;
        }

        RailWin *rw = find_by_xwin(ev.xany.window);
        if (!rw) continue;

        switch (ev.type) {
            case Expose:
                if (ev.xexpose.count == 0) {
                    int b = rw->cur_buf;
                    if (rw->shm_active_ms > 0 && shm_agent_alive() && rw->ximg[b] && rw->img_w > 0 && rw->img_h > 0) {
                        if (rw->shm_attached[b]) {
                            XShmPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                                         (unsigned)rw->img_w, (unsigned)rw->img_h,
                                         (g_shm_evt_base > 0) ? True : False);
                            rw->shm_busy[b] = 1;
                        } else {
                            XPutImage(g_dpy, rw->xwin, rw->gc, rw->ximg[b], 0, 0, 0, 0,
                                      (unsigned)rw->img_w, (unsigned)rw->img_h);
                        }
                        XFlush(g_dpy);
                    } else {
                        paint_rail_win(rw);
                        XFlush(g_dpy);
                    }
                }
                break;

            case ConfigureNotify: {
                if (rw->embed_parent != None) break;
                XEvent next;
                while (XPending(g_dpy) > 0) {
                    XPeekEvent(g_dpy, &next);
                    if (next.type == ConfigureNotify && next.xconfigure.window == ev.xconfigure.window) {
                        XNextEvent(g_dpy, &ev);
                    } else {
                        break;
                    }
                }
                rw->last_cfg_ms = now_ms();
                int rx = rw->x11_x, ry = rw->x11_y;
                if (ev.xconfigure.send_event) {
                    rx = ev.xconfigure.x;
                    ry = ev.xconfigure.y;
                } else if (rw->in_local_move &&
                           (rw->local_move_dir == 3 || rw->local_move_dir == 4 || rw->local_move_dir == 5)) {
                    rx = rw->x11_x;
                    ry = rw->x11_y;
                } else {
                    Window child;
                    XTranslateCoordinates(g_dpy, rw->xwin, g_root, 0, 0, &rx, &ry, &child);
                }
                int nw = ev.xconfigure.width;
                int nh = ev.xconfigure.height;
                int pos_changed  = (rx != rw->x11_x || ry != rw->x11_y);
                int size_changed = (nw != rw->x11_w || nh != rw->x11_h);
                if (!rw->is_popup && rw->mapped && !rw->in_local_move && !rw->in_wm_grab &&
                    !size_changed && !rw->sync_pending) {
                    if (rx == rw->wm_x && ry == rw->wm_y) {
                        break;
                    }
                    int is_latest = 0;
                    if (match_srv_move_hist(rw, rx, ry, nw, nh, &is_latest)) {
                        rw->wm_x = rx; rw->wm_y = ry;
                        if (is_latest) rw->srv_echo_pending = 0;
                        else if (rw->srv_echo_pending > 0) rw->srv_echo_pending--;
                        break;
                    }
                    if (rw->srv_echo_pending > 0) {
                        rw->wm_x = rx; rw->wm_y = ry;
                        rw->srv_echo_pending--;
                        break;
                    }
                }
                if (!rw->is_popup && rw->mapped && (pos_changed || size_changed)) {
                    g_drag_watch_until_ms = now_ms() + 1000;
                    telem("X11_CFG wid=0x%x send_ev=%d (%d,%d %dx%d)->(%d,%d %dx%d) local_mv=%d wm_max=%d sync=%d",
                          rw->windowId, ev.xconfigure.send_event ? 1 : 0,
                          rw->x11_x, rw->x11_y, rw->x11_w, rw->x11_h,
                          rx, ry, nw, nh, rw->in_local_move, rw->wm_maximized, rw->sync_pending);
                    int old_w = rw->x11_w, old_h = rw->x11_h;
                    rw->x11_x = rx; rw->x11_y = ry;
                    rw->x11_w = nw; rw->x11_h = nh;
                    rw->wm_x  = rx; rw->wm_y  = ry;
                    sync_child_overlays_pos(rw);
                    push_desired_geom(rw, rx, ry, nw, nh, rw->wm_maximized);
                    if (rw->in_wm_grab && pos_changed) {
                        if (size_changed && old_w > 0 && old_h > 0) {
                            rw->grab_lx = (rw->grab_lx * nw) / old_w;
                            rw->grab_ly = (rw->grab_ly * nh) / old_h;
                        }
                        int gx = rx + rw->grab_lx;
                        int gy = ry + rw->grab_ly;
                        if (gx < rx) gx = rx;
                        if (gx >= rx + nw) gx = rx + nw - 1;
                        if (gy < ry) gy = ry;
                        if (gy >= ry + nh) gy = ry + nh - 1;
                        send_mouse_event_fast(gx, gy, NT_SHM_MOUSE_MOVE, 0);
                    }
                    if (rw->sync_pending && rw->sync_counter) {
                        int is_interactive_resize = (size_changed && (rw->in_local_move || rw->in_wm_grab) && !rw->wm_maximized);
                        if (size_changed && !is_interactive_resize && shm_agent_alive() && rw->shm_active_ms > 0) {
                            rw->sync_gen = rw->desired_gen;
                        } else {
                            if (size_changed && shm_agent_alive() && rw->shm_active_ms > 0) {
                                repaint_win_from_shm(rw);
                            }
                            XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
                            rw->sync_pending = 0;
                            XFlush(g_dpy);
                        }
                    }
                } else if (rw->sync_pending && rw->sync_counter) {
                    XSyncSetCounter(g_dpy, rw->sync_counter, rw->sync_val);
                    rw->sync_pending = 0;
                    XFlush(g_dpy);
                }
                break;
            }

            case MotionNotify: {
                if (g_ptr_locked_rw == rw) break;
                if (rw->in_local_move) {
                    if (!(ev.xmotion.state & Button1Mask)) {
                        finish_local_move(rw);
                    }
                    break;
                }
                if (rw->embed_parent != None) {
                    /* Native embedded widget: use local (x, y) relative to rw->xwin so mouse
                     * input stays 100% pixel-exact even as the host Qt window moves with 0 lag. */
                    send_mouse_event_fast(rw->vis_x + ev.xmotion.x, rw->vis_y + ev.xmotion.y,
                                          NT_SHM_MOUSE_MOVE, 0);
                    break;
                }
                if (!rw->is_popup && rw->btn1_is_down && (ev.xmotion.state & Button1Mask)) {
                    int dx = abs(ev.xmotion.x_root - rw->btn1_down_rx);
                    int dy = abs(ev.xmotion.y_root - rw->btn1_down_ry);
                    if (dx >= 3 || dy >= 3) {
                        int is_caption = 0;
                        if (shm_agent_alive()) {
                            uint32_t dseq = __atomic_load_n(&g_shm_hdr->last_down_seq, __ATOMIC_ACQUIRE);
                            if (dseq != rw->btn1_down_seq && g_shm_hdr->last_down_hwnd == rw->windowId &&
                                g_shm_hdr->last_down_ht == 2 /* HTCAPTION */) {
                                is_caption = 1;
                            }
                        }
                        if (!is_caption && (rw->wm_maximized || rw->showState == WINDOW_SHOW_MAXIMIZED) &&
                            rw->btn1_down_ly < 40 && rw->btn1_down_lx < rw->x11_w - 140) {
                            is_caption = 1;
                        }
                        if (is_caption) {
                            Window rr, cr; int rx = 0, ry = 0, wx = 0, wy = 0; unsigned int m = 0;
                            XQueryPointer(g_dpy, g_root, &rr, &cr, &rx, &ry, &wx, &wy, &m);
                            if (!(m & Button1Mask)) {
                                rw->btn1_is_down = 0;
                                break;
                            }
                            telem("SHM_CAPTION_DRAG_HANDOFF wid=0x%x down=(%d,%d) cur=(%d,%d) wm_max=%d show=%u",
                                  rw->windowId, rw->btn1_down_rx, rw->btn1_down_ry,
                                  ev.xmotion.x_root, ev.xmotion.y_root, rw->wm_maximized, rw->showState);
                            send_mouse_event_fast(ev.xmotion.x_root, ev.xmotion.y_root, NT_SHM_MOUSE_UP_NOMOVE, 1);
                            g_held_btns[1] = 0;
                            rw->in_local_move = 1;
                            start_ewmh_moveresize(rw, 8);
                            break;
                        }
                    }
                }
                int dir = border_resize_dir(rw, ev.xmotion.x, ev.xmotion.y);
                if (dir != rw->cur_cursor_dir) {
                    rw->cur_cursor_dir = dir;
                    if (dir >= 0) XDefineCursor(g_dpy, rw->xwin, g_resize_cursors[dir]);
                    else if (g_win_cursor != None) XDefineCursor(g_dpy, rw->xwin, g_win_cursor);
                    else XUndefineCursor(g_dpy, rw->xwin);
                    XFlush(g_dpy);
                }
                if (!rw->in_local_move) {
                    int any_btn = (ev.xmotion.state & (Button1Mask | Button2Mask | Button3Mask)) ? 1 : 0;
                    int gx = any_btn ? (ev.xmotion.x_root + rw->drag_off_x) : (rw->vis_x + ev.xmotion.x);
                    int gy = any_btn ? (ev.xmotion.y_root + rw->drag_off_y) : (rw->vis_y + ev.xmotion.y);
                    send_mouse_event_fast(gx, gy, NT_SHM_MOUSE_MOVE, 0);
                }
                break;
            }

            case ButtonPress:
            case ButtonRelease: {
                int btn = (int)ev.xbutton.button;
                if (ev.type == ButtonPress && g_ptr_lock_user_escaped && g_focused_rw == rw) {
                    g_ptr_lock_user_escaped = 0;
                    update_pointer_lock();
                }
                if (g_ptr_locked_rw == rw) {
                    if (btn == 4 || btn == 5) {
                        if (ev.type == ButtonPress) {
                            send_mouse_event_fast(INT32_MIN, INT32_MIN, NT_SHM_MOUSE_WHEEL, btn == 4 ? 120 : -120);
                        }
                    } else if (btn >= 1 && btn <= 3) {
                        g_held_btns[btn] = (ev.type == ButtonPress) ? 1 : 0;
                        send_mouse_event_fast(INT32_MIN, INT32_MIN,
                                              (ev.type == ButtonPress) ? NT_SHM_MOUSE_DOWN : NT_SHM_MOUSE_UP,
                                              (int16_t)btn);
                    }
                    break;
                }
                if (btn >= 1 && btn <= 3) {
                    g_drag_watch_until_ms = now_ms() + 1500;
                    telem("X11_BTN %s wid=0x%x btn=%d state=0x%x local=(%d,%d) root=(%d,%d) vis=(%d,%d) x11=(%d,%d) local_mv=%d",
                          ev.type == ButtonPress ? "DOWN" : "UP", rw->windowId, btn, ev.xbutton.state,
                          ev.xbutton.x, ev.xbutton.y, ev.xbutton.x_root, ev.xbutton.y_root,
                          rw->vis_x, rw->vis_y, rw->x11_x, rw->x11_y, rw->in_local_move);
                }
                if (rw->embed_parent != None) {
                    int egx = rw->vis_x + ev.xbutton.x;
                    int egy = rw->vis_y + ev.xbutton.y;
                    if (btn == 4 || btn == 5) {
                        if (ev.type == ButtonPress) {
                            send_mouse_event_fast(egx, egy, NT_SHM_MOUSE_WHEEL, btn == 4 ? 120 : -120);
                        }
                    } else if (btn >= 1 && btn <= 3) {
                        if (ev.type == ButtonPress) {
                            XSetInputFocus(g_dpy, rw->xwin, RevertToParent, CurrentTime);
                            send_mouse_event_fast((int)(int32_t)rw->windowId, 0, NT_SHM_MOUSE_RAISE, 1);
                        }
                        g_held_btns[btn] = (ev.type == ButtonPress) ? 1 : 0;
                        send_mouse_event_fast(egx, egy,
                                              (ev.type == ButtonPress) ? NT_SHM_MOUSE_DOWN : NT_SHM_MOUSE_UP,
                                              (int16_t)btn);
                    }
                    break;
                }
                if (ev.type == ButtonPress && btn >= 1 && btn <= 3) {
                    rw->drag_off_x = rw->vis_x - rw->x11_x;
                    rw->drag_off_y = rw->vis_y - rw->x11_y;
                }
                if (ev.type == ButtonPress && btn == 1) {
                    rw->in_local_move = 0;
                    rw->btn1_is_down = 1;
                    rw->btn1_down_rx = ev.xbutton.x_root;
                    rw->btn1_down_ry = ev.xbutton.y_root;
                    rw->btn1_down_lx = ev.xbutton.x;
                    rw->btn1_down_ly = ev.xbutton.y;
                    rw->btn1_down_seq = shm_agent_alive() ? __atomic_load_n(&g_shm_hdr->last_down_seq, __ATOMIC_ACQUIRE) : 0;
                    int dir = border_resize_dir(rw, ev.xbutton.x, ev.xbutton.y);
                    if (dir >= 0) {
                        rw->in_local_move = 1;
                        start_ewmh_moveresize(rw, dir);
                        break;
                    }
                } else if (ev.type == ButtonRelease && btn == 1) {
                    rw->btn1_is_down = 0;
                }
                int gx = (btn >= 1 && btn <= 3) ? (ev.xbutton.x_root + rw->drag_off_x) : (rw->vis_x + ev.xbutton.x);
                int gy = (btn >= 1 && btn <= 3) ? (ev.xbutton.y_root + rw->drag_off_y) : (rw->vis_y + ev.xbutton.y);
                if (btn == 4 || btn == 5) {
                    if (ev.type == ButtonPress) {
                        send_mouse_event_fast(gx, gy, NT_SHM_MOUSE_WHEEL, btn == 4 ? 120 : -120);
                    }
                } else if (btn >= 1 && btn <= 3) {
                    if (ev.type == ButtonPress) {
                        uint32_t raise_wid = !rw->is_popup ? rw->windowId
                                           : (rw->is_child_overlay ? rw->ownerWindowId
                                           : (!(rw->exStyle & WS_EX_NOACTIVATE) ? rw->windowId : 0));
                        int activate_win = (!rw->is_popup || rw->is_child_overlay) ? 1 : 0;
                        if (raise_wid != 0) {
                            /* Synchronize Windows Z-order strictly before SendInput click arrives */
                            send_mouse_event_fast((int)(int32_t)raise_wid, 0, NT_SHM_MOUSE_RAISE, (int16_t)activate_win);
                        }
                    }
                    g_held_btns[btn] = (ev.type == ButtonPress) ? 1 : 0;
                    send_mouse_event_fast(gx, gy,
                                          (ev.type == ButtonPress) ? NT_SHM_MOUSE_DOWN : NT_SHM_MOUSE_UP,
                                          (int16_t)btn);
                }
                break;
            }

            case KeyPress:
            case KeyRelease: {
                int evdev = (int)ev.xkey.keycode - 8;
                if (ev.type == KeyPress && rw->xic) {
                    char utf8_buf[512];
                    KeySym ks = NoSymbol;
                    Status st = 0;
                    int n = Xutf8LookupString(rw->xic, &ev.xkey, utf8_buf, (int)sizeof(utf8_buf) - 1, &ks, &st);
                    if (n > 0 && (st == XLookupChars || ev.xkey.keycode == 0)) {
                        utf8_buf[n] = '\0';
                        uint32_t cps[NT_IME_MAX_CHARS];
                        int ncp = utf8_to_cp(utf8_buf, n, cps, (int)NT_IME_MAX_CHARS);
                        uint16_t u16[NT_IME_MAX_CHARS];
                        uint32_t u16_len = cp_to_utf16(cps, ncp, ncp, u16, NT_IME_MAX_CHARS, NULL);
                        if (u16_len > 0) {
                            rw->preedit_len = 0;
                            rw->preedit_caret = 0;
                            push_ime_cmd(NT_IME_CMD_COMMIT, u16, u16_len, u16_len);
                        }
                        break;
                    }
                    if (ev.xkey.keycode == 0) break;
                }
                if (!input) break;
                if (ev.type == KeyPress && g_ptr_locked_rw &&
                    (ev.xkey.state & ControlMask) && (ev.xkey.state & Mod1Mask)) {
                    g_ptr_lock_user_escaped = 1;
                    update_pointer_lock();
                }
                /* Lock keys (CapsLock=58, NumLock=69, ScrollLock=70): sync state authoritatively
                 * via RDP SynchronizeEvent and do NOT also send the raw toggle scancode. */
                if (evdev == 58 || evdev == 69 || evdev == 70) {
                    sync_kbd_locks(input, 1);
                    break;
                }
                uint32_t rdp_code = 0;
                if (ev.type == KeyPress) {
                    sync_kbd_locks(input, 0);
                }
                if (evdev_to_rdp_scancode(evdev, &rdp_code)) {
                    if (rdp_code < 512) g_held_keys[rdp_code] = (ev.type == KeyPress) ? 1 : 0;
                    freerdp_input_send_keyboard_event_ex(input, ev.type == KeyPress, FALSE, rdp_code);
                }
                break;
            }

            case MapNotify:
                if (!rw->is_popup && rw->showState == WINDOW_SHOW_MINIMIZED) {
                    send_rail_syscommand(rw->windowId, SC_RESTORE);
                    g_vid_targets_dirty = 1;
                }
                break;

            case FocusIn:
            case FocusOut:
                if (!rw->is_popup) {
                    telem("X11_%s wid=0x%x mode=%s detail=%s local_mv=%d gen=%u/%u",
                          ev.type == FocusIn ? "FOCUS_IN" : "FOCUS_OUT",
                          rw->windowId, x11_mode_str(ev.xfocus.mode), x11_detail_str(ev.xfocus.detail),
                          rw->in_local_move, rw->acked_gen, rw->desired_gen);
                    if (ev.type == FocusIn) {
                        g_focused_rw = rw;
                        if (rw->xic) XSetICFocus(rw->xic);
                        g_shm_last_ime_seq = 0xFFFFFFFFu;
                        sync_kbd_locks(input, 1);
                        update_pointer_lock();
                    } else {
                        if (rw->xic) XUnsetICFocus(rw->xic);
                        if (rw->preedit_len > 0) {
                            rw->preedit_len = 0;
                            rw->preedit_caret = 0;
                            push_ime_cmd(NT_IME_CMD_CANCEL, NULL, 0, 0);
                        }
                        release_all_held_inputs(input);
                        if (g_focused_rw == rw) g_focused_rw = NULL;
                        update_pointer_lock();
                    }
                }
                if (ev.type == FocusIn && !rw->is_popup && ev.xfocus.mode == NotifyNormal &&
                    g_ctx && g_ctx->rail && g_ctx->rail->ClientActivate) {
                    rw->in_local_move = 0;
                    if (rw->showState == WINDOW_SHOW_MINIMIZED) {
                        send_rail_syscommand(rw->windowId, SC_RESTORE);
                        g_vid_targets_dirty = 1;
                    }
                    RAIL_ACTIVATE_ORDER act = { .windowId = rw->windowId, .enabled = TRUE };
                    (void)g_ctx->rail->ClientActivate(g_ctx->rail, &act);
                    send_mouse_event_fast((int)(int32_t)rw->windowId, 0, NT_SHM_MOUSE_RAISE, 1);
                }
                break;

            case EnterNotify:
            case LeaveNotify:
                if (!rw->is_popup) {
                    telem("X11_%s wid=0x%x mode=%s detail=%s local=(%d,%d) root=(%d,%d) state=0x%x local_mv=%d",
                          ev.type == EnterNotify ? "ENTER" : "LEAVE",
                          rw->windowId, x11_mode_str(ev.xcrossing.mode), x11_detail_str(ev.xcrossing.detail),
                          ev.xcrossing.x, ev.xcrossing.y, ev.xcrossing.x_root, ev.xcrossing.y_root,
                          ev.xcrossing.state, rw->in_local_move);
                    if (ev.type == LeaveNotify) {
                        if (ev.xcrossing.mode == NotifyGrab && g_ptr_locked_rw != rw) {
                            release_all_held_inputs(input);
                        }
                        if (ev.xcrossing.mode == NotifyGrab &&
                            (ev.xcrossing.state & (Button1Mask | Button2Mask | Button3Mask))) {
                            rw->in_wm_grab = 1;
                            rw->grab_lx = ev.xcrossing.x;
                            rw->grab_ly = ev.xcrossing.y;
                            clear_srv_move_hist(rw);
                            park_windows_cursor();
                        } else if (rw->in_local_move) {
                            rw->grab_lx = ev.xcrossing.x;
                            rw->grab_ly = ev.xcrossing.y;
                            clear_srv_move_hist(rw);
                        } else if (ev.xcrossing.mode == NotifyNormal &&
                                   ev.xcrossing.detail != NotifyInferior) {
                            /* Pointer left this RAIL window; park Windows cursor per --cursor-park mode */
                            if (g_hover_rw == rw) g_hover_rw = NULL;
                            park_windows_cursor();
                        }
                    } else {
                        g_hover_rw = rw;
                        rw->in_wm_grab = 0;
                        if (rw->in_local_move && !(ev.xcrossing.state & Button1Mask)) {
                            finish_local_move(rw);
                        }
                        if (!rw->in_local_move && g_ptr_locked_rw != rw) {
                            send_mouse_event_fast(ev.xcrossing.x_root, ev.xcrossing.y_root,
                                                  NT_SHM_MOUSE_MOVE, 0);
                        }
                    }
                }
                break;

            case PropertyNotify:
                if (!rw->is_popup && ev.xproperty.atom == g_net_wm_state) {
                    log_wm_state_prop(rw);
                }
                break;

            case ClientMessage:
                if ((Atom)ev.xclient.data.l[0] == g_wm_delete) {
                    send_rail_syscommand(rw->windowId, SC_CLOSE);
                } else if (g_has_xsync && (Atom)ev.xclient.data.l[0] == g_net_wm_sync_request &&
                           rw->sync_counter) {
                    uint32_t lo = (uint32_t)ev.xclient.data.l[2];
                    int32_t  hi = (int32_t)ev.xclient.data.l[3];
                    XSyncIntsToValue(&rw->sync_val, lo, hi);
                    rw->sync_pending = 1;
                    rw->sync_gen = rw->desired_gen;
                }
                break;
        }
    }
}
