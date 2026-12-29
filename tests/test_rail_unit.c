#include "../src/rail_internal.h"
#include "../src/nt_clip_files.h"
#include <assert.h>
#include <winpr/file.h>
#include <winpr/shell.h>
#include <freerdp/utils/cliprdr_utils.h>

static int g_passed = 0;

#define RUN_TEST(fn) do { \
    fn(); \
    g_passed++; \
    printf("  [PASS] %s\n", #fn); \
} while (0)

static void test_shm_abi(void) {
    assert(sizeof(NtShmHeader) <= NT_SHM_HEADER_BYTES);
    assert(NT_SHM_TOTAL_BYTES == 128u * 1024u * 1024u);
    assert(NT_WL_MAX_HWNDS == 64);
    NtShmHeader hdr;
    assert(sizeof(hdr.allowed_app_names) == 64 * 48);
}

static void test_evdev_scancodes(void) {
    uint32_t code = 0;
    /* Numpad digits & operators */
    assert(evdev_to_rdp_scancode(55, &code) == 1 && code == 55);   /* KP_Multiply */
    for (int k = 71; k <= 83; k++) {
        assert(evdev_to_rdp_scancode(k, &code) == 1 && code == (uint32_t)k);
    }
    assert(evdev_to_rdp_scancode(96, &code) == 1 && code == 0x11C); /* KP_Enter */
    assert(evdev_to_rdp_scancode(98, &code) == 1 && code == 0x135); /* KP_Slash */
    /* Navigation & modifiers */
    assert(evdev_to_rdp_scancode(97, &code) == 1 && code == 0x11D);  /* RCtrl */
    assert(evdev_to_rdp_scancode(100, &code) == 1 && code == 0x138); /* RAlt */
    assert(evdev_to_rdp_scancode(102, &code) == 1 && code == 0x147); /* Home */
    assert(evdev_to_rdp_scancode(103, &code) == 1 && code == 0x148); /* Up */
    assert(evdev_to_rdp_scancode(105, &code) == 1 && code == 0x14B); /* Left */
    assert(evdev_to_rdp_scancode(106, &code) == 1 && code == 0x14D); /* Right */
    assert(evdev_to_rdp_scancode(108, &code) == 1 && code == 0x150); /* Down */
    assert(evdev_to_rdp_scancode(111, &code) == 1 && code == 0x153); /* Delete */
    assert(evdev_to_rdp_scancode(125, &code) == 1 && code == 0x15B); /* LWin */
    assert(evdev_to_rdp_scancode(126, &code) == 1 && code == 0x15C); /* RWin */
    /* Unmapped */
    assert(evdev_to_rdp_scancode(0, &code) == 0);
    assert(evdev_to_rdp_scancode(200, &code) == 0);
}

static void test_utf8_and_utf16_ime(void) {
    /* Mix ASCII + Traditional Chinese + 4-byte emoji U+1F600 */
    const char *sample = "A\xE7\xB9\x81\xF0\x9F\x98\x80Z";
    uint32_t cps[16];
    int ncp = utf8_to_cp(sample, (int)strlen(sample), cps, 16);
    assert(ncp == 4);
    assert(cps[0] == 'A');
    assert(cps[1] == 0x7E41);   /* 繁 */
    assert(cps[2] == 0x1F600);  /* 😀 */
    assert(cps[3] == 'Z');

    uint16_t u16[16];
    uint32_t caret_u16 = 0;
    /* Caret at codepoint index 3 ('Z') must land at UTF-16 index 4 (after surrogate pair!) */
    uint32_t len = cp_to_utf16(cps, ncp, 3, u16, 16, &caret_u16);
    assert(len == 5);
    assert(u16[0] == 'A');
    assert(u16[1] == 0x7E41);
    assert(u16[2] == 0xD83D);
    assert(u16[3] == 0xDE00);
    assert(u16[4] == 'Z');
    assert(caret_u16 == 4);
}

static void test_sanitize_and_icon_desktop(void) {
    char stem[48];
    sanitize_app_stem("Notepad.EXE", stem, sizeof(stem));
    assert(strcmp(stem, "notepad") == 0);
    sanitize_app_stem("My App (x64).exe", stem, sizeof(stem));
    assert(strcmp(stem, "my-app--x64-") == 0);
    sanitize_app_stem("", stem, sizeof(stem));
    assert(strcmp(stem, "app") == 0);

    char tmp_home[] = "/tmp/nt-rail-ut-XXXXXX";
    assert(mkdtemp(tmp_home) != NULL);
    const char *old_home = getenv("HOME");
    char saved_home[512] = "";
    if (old_home) snprintf(saved_home, sizeof(saved_home), "%s", old_home);
    setenv("HOME", tmp_home, 1);

    /* 2x2 ARGB icon: pixel(0,0)=opaque red, (1,0)=semi-blue, (0,1)=green, (1,1)=transparent */
    unsigned long icon[2 + 4] = {
        2, 2,
        0xFFFF0000UL, 0x800000FFUL,
        0xFF00FF00UL, 0x00000000UL
    };
    char icon_path[700];
    assert(save_win_icon_png("nt-win-notepad", icon, 6, icon_path, sizeof(icon_path)) == 1);
    assert(access(icon_path, R_OK) == 0);

    /* Verify written PNG with libpng */
    FILE *fp = fopen(icon_path, "rb");
    assert(fp != NULL);
    uint8_t sig[8];
    assert(fread(sig, 1, 8, fp) == 8);
    assert(png_sig_cmp(sig, 0, 8) == 0);
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png_create_info_struct(png);
    assert(png && info);
    png_init_io(png, fp);
    png_set_sig_bytes(png, 8);
    png_read_info(png, info);
    assert(png_get_image_width(png, info) == 2);
    assert(png_get_image_height(png, info) == 2);
    assert(png_get_color_type(png, info) == PNG_COLOR_TYPE_RGBA);
    uint8_t row0[8], row1[8];
    png_bytep rows[2] = { row0, row1 };
    png_read_image(png, rows);
    png_destroy_read_struct(&png, &info, NULL);
    fclose(fp);
    /* (0,0) RGBA = 255,0,0,255; (1,0) RGBA = 0,0,255,128 */
    assert(row0[0] == 255 && row0[1] == 0 && row0[2] == 0 && row0[3] == 255);
    assert(row0[4] == 0 && row0[5] == 0 && row0[6] == 255 && row0[7] == 128);
    /* (0,1) RGBA = 0,255,0,255; (1,1) RGBA = 0,0,0,0 */
    assert(row1[0] == 0 && row1[1] == 255 && row1[2] == 0 && row1[3] == 255);
    assert(row1[4] == 0 && row1[5] == 0 && row1[6] == 0 && row1[7] == 0);

    /* Verify penguin-provider binary resolver honors PENGUIN_PROVIDER_BIN env override */
    char bin[768] = {0};
    char fake_pp[512];
    snprintf(fake_pp, sizeof(fake_pp), "%s/penguin-provider", tmp_home);
    FILE *pf = fopen(fake_pp, "w");
    assert(pf != NULL);
    fprintf(pf, "#!/bin/sh\nexit 0\n");
    fclose(pf);
    chmod(fake_pp, 0755);
    setenv("PENGUIN_PROVIDER_BIN", fake_pp, 1);
    assert(resolve_penguin_provider_bin(bin, sizeof(bin)) == 1);
    assert(strcmp(bin, fake_pp) == 0);
    unsetenv("PENGUIN_PROVIDER_BIN");

    if (saved_home[0]) setenv("HOME", saved_home, 1);
}

static void test_geom_and_echo_filter(void) {
    RailWin rw;
    memset(&rw, 0, sizeof(rw));
    rw.is_resizable = 1;
    rw.x11_w = 800;
    rw.x11_h = 600;
    assert(border_resize_dir(&rw, 2, 2) == 0);       /* TL */
    assert(border_resize_dir(&rw, 400, 2) == 1);     /* T  */
    assert(border_resize_dir(&rw, 798, 2) == 2);     /* TR */
    assert(border_resize_dir(&rw, 798, 300) == 3);   /* R  */
    assert(border_resize_dir(&rw, 798, 598) == 4);   /* BR */
    assert(border_resize_dir(&rw, 400, 598) == 5);   /* B  */
    assert(border_resize_dir(&rw, 2, 598) == 6);     /* BL */
    assert(border_resize_dir(&rw, 2, 300) == 7);     /* L  */
    assert(border_resize_dir(&rw, 400, 300) == -1);  /* interior */
    rw.wm_maximized = 1;
    assert(border_resize_dir(&rw, 2, 2) == -1);      /* maximized disables edge resize */

    assert(rail_wmsz_to_ewmh(RAIL_WMSZ_MOVE) == 8);
    assert(rail_wmsz_to_ewmh(RAIL_WMSZ_TOPLEFT) == 0);
    assert(rail_wmsz_to_ewmh(RAIL_WMSZ_BOTTOMRIGHT) == 4);
    assert(rail_wmsz_to_ewmh(999) == -1);

    record_srv_move(&rw, 10, 20, 800, 600);
    record_srv_move(&rw, 30, 40, 800, 600);
    int is_latest = 0;
    assert(match_srv_move_hist(&rw, 30, 40, 800, 600, &is_latest) == 1 && is_latest == 1);
    assert(match_srv_move_hist(&rw, 10, 20, 800, 600, &is_latest) == 1 && is_latest == 0);
    assert(match_srv_move_hist(&rw, 99, 99, 800, 600, &is_latest) == 0);
    clear_srv_move_hist(&rw);
    assert(match_srv_move_hist(&rw, 30, 40, 800, 600, &is_latest) == 0);
}

static void test_ctl_socket_parser(void) {
    char *exe = NULL, *args = NULL;
    char b1[] = "EXEC\tC:\\Windows\\explorer.exe\tC:\\Users\\dev\r\n";
    assert(parse_rail_ctl_exec(b1, &exe, &args) == 1);
    assert(strcmp(exe, "C:\\Windows\\explorer.exe") == 0);
    assert(args != NULL && strcmp(args, "C:\\Users\\dev") == 0);

    char b2[] = "EXEC\tnotepad.exe\n";
    assert(parse_rail_ctl_exec(b2, &exe, &args) == 1);
    assert(strcmp(exe, "notepad.exe") == 0);
    assert(args == NULL);

    char b3[] = "EXEC\tnotepad.exe\t\n";
    assert(parse_rail_ctl_exec(b3, &exe, &args) == 1);
    assert(strcmp(exe, "notepad.exe") == 0);
    assert(args == NULL);

    char b4[] = "PING\n";
    assert(parse_rail_ctl_exec(b4, &exe, &args) == 0);

    char b5[] = "EXEC\t\n";
    assert(parse_rail_ctl_exec(b5, &exe, &args) == 0);
}

static void test_event_queue_coalescing(void) {
    QueueEvt ev;
    while (dequeue_evt(&ev)) {}

    QueueEvt r1 = { .type = QEVT_REPAINT };
    enqueue_evt(&r1);
    enqueue_evt(&r1);
    QueueEvt s1 = { .type = QEVT_SURF_REPAINT, .windowId = 0x100 };
    QueueEvt s2 = { .type = QEVT_SURF_REPAINT, .windowId = 0x100 };
    QueueEvt s3 = { .type = QEVT_SURF_REPAINT, .windowId = 0x200 };
    enqueue_evt(&s1);
    enqueue_evt(&s2);
    enqueue_evt(&s3);

    assert(dequeue_evt(&ev) == 1 && ev.type == QEVT_REPAINT);
    assert(dequeue_evt(&ev) == 1 && ev.type == QEVT_SURF_REPAINT && ev.windowId == 0x100);
    assert(dequeue_evt(&ev) == 1 && ev.type == QEVT_SURF_REPAINT && ev.windowId == 0x200);
    assert(dequeue_evt(&ev) == 0);
}

static void test_shm_whitelist_and_app_name(void) {
    NtShmHeader *hdr = (NtShmHeader *)calloc(1, sizeof(NtShmHeader));
    assert(hdr != NULL);
    hdr->magic = NT_SHM_MAGIC;
    hdr->version = NT_SHM_VERSION;
    hdr->agent_pid = 1234;
    g_shm_hdr = hdr;
    g_allow_all = 0;

    assert(shm_agent_alive() == 1);
    whitelist_register_exe("C:\\Windows\\System32\\Notepad.EXE");
    whitelist_register_exe("notepad.exe"); /* deduplicated */
    assert(hdr->whitelist.exe_count == 1);
    assert(strcmp(hdr->whitelist.exe_names[0], "notepad.exe") == 0);
    assert(hdr->whitelist.exe_seq == 1);

    hdr->whitelist.allowed_count = 2;
    hdr->whitelist.allowed_hwnds[0] = 0x1001;
    snprintf(hdr->allowed_app_names[0], sizeof(hdr->allowed_app_names[0]), "explorer.exe");
    hdr->whitelist.allowed_hwnds[1] = 0x2002;
    snprintf(hdr->allowed_app_names[1], sizeof(hdr->allowed_app_names[1]), "notepad.exe");
    hdr->whitelist.blocked_count = 1;
    hdr->whitelist.blocked_hwnds[0] = 0x3003;

    RailWin w_ok = { .windowId = 0x1001 };
    RailWin w_blk = { .windowId = 0x3003 };
    RailWin w_pend = { .windowId = 0x4004 };
    RailWin w_child = { .windowId = 0x5005, .ownerWindowId = 0x1001 };
    g_wins[0] = &w_ok;
    g_win_count = 1;

    assert(whitelist_check_hwnd(&w_ok) == 1);
    assert(whitelist_check_hwnd(&w_blk) == -1);
    assert(whitelist_check_hwnd(&w_pend) == 0);
    assert(whitelist_check_hwnd(&w_child) == 1); /* inherits from allowed owner */

    char app[64];
    lookup_hwnd_app_name(0x1001, app, sizeof(app));
    assert(strcmp(app, "explorer.exe") == 0);
    lookup_hwnd_app_name(0x2002, app, sizeof(app));
    assert(strcmp(app, "notepad.exe") == 0);

    /* poll_shm_whitelist() must advance verdict_seq even when g_allow_all == 1 so WM_CLASS upgrades run */
    g_allow_all = 1;
    g_win_count = 0;
    g_shm_last_wl_seq = 0;
    hdr->whitelist.verdict_seq = 7;
    poll_shm_whitelist();
    assert(g_shm_last_wl_seq == 7);
    g_allow_all = 0;

    g_win_count = 0;
    g_shm_hdr = NULL;
    free(hdr);
}

static void test_icon_cache(void) {
    rail_icon_cache_clear();

    size_t out_cnt = 0;
    assert(rail_icon_cache_get(1, 2, &out_cnt) == NULL && out_cnt == 0);

    unsigned long icon_a[6] = { 2, 2, 0xFFFF0000ul, 0xFF00FF00ul, 0xFF0000FFul, 0xFFFFFFFFul };
    rail_icon_cache_put(1, 2, icon_a, 6);

    unsigned long *got = rail_icon_cache_get(1, 2, &out_cnt);
    assert(got != NULL && out_cnt == 6);
    assert(got[0] == 2 && got[1] == 2 && got[2] == 0xFFFF0000ul && got[5] == 0xFFFFFFFFul);
    free(got);

    /* Overwrite same (cache_id, cache_entry) */
    unsigned long icon_b[6] = { 2, 2, 0xFF112233ul, 0xFF445566ul, 0xFF778899ul, 0xFFAABBCCul };
    rail_icon_cache_put(1, 2, icon_b, 6);
    got = rail_icon_cache_get(1, 2, &out_cnt);
    assert(got != NULL && out_cnt == 6);
    assert(got[2] == 0xFF112233ul && got[5] == 0xFFAABBCCul);
    free(got);

    /* Miss on unknown key */
    assert(rail_icon_cache_get(1, 3, &out_cnt) == NULL && out_cnt == 0);
    assert(rail_icon_cache_get(2, 2, &out_cnt) == NULL && out_cnt == 0);

    /* Clear removes all cached icons */
    rail_icon_cache_clear();
    assert(rail_icon_cache_get(1, 2, &out_cnt) == NULL && out_cnt == 0);
}

static void test_shm_mouse_raise_preserves_hwnd(void) {
    NtShmHeader *hdr = (NtShmHeader *)calloc(1, sizeof(NtShmHeader));
    assert(hdr != NULL);
    hdr->magic = NT_SHM_MAGIC;
    hdr->version = NT_SHM_VERSION;
    hdr->agent_pid = 4321;
    g_shm_hdr = hdr;

    /* High-bit HWND must NOT be clamped to 0 by send_mouse_event_fast */
    uint32_t high_hwnd = 0x80040598u;
    send_mouse_event_fast((int)(int32_t)high_hwnd, 0, NT_SHM_MOUSE_RAISE, 1);
    send_mouse_event_fast(120, 340, NT_SHM_MOUSE_DOWN, 1);
    send_mouse_event_fast(0, 0, NT_SHM_MOUSE_PARK, 1);

    assert(hdr->input_write_idx == 3);
    assert(hdr->input_ring[0].kind == NT_SHM_MOUSE_RAISE);
    assert((uint32_t)hdr->input_ring[0].x == high_hwnd);
    assert(hdr->input_ring[0].data == 1);
    assert(hdr->input_ring[1].kind == NT_SHM_MOUSE_DOWN);
    assert(hdr->input_ring[1].x == 120 && hdr->input_ring[1].y == 340);
    assert(hdr->input_ring[2].kind == NT_SHM_MOUSE_PARK && hdr->input_ring[2].data == 1);

    /* Test all 3 selectable cursor-park modes (monitor / window / none) */
    g_park_mon_x = 3840; g_park_mon_y = 0; g_park_mon_w = 200; g_park_mon_h = 200;
    g_park_x = 3940; g_park_y = 50;
    g_cursor_park_mode = NT_PARK_MONITOR;
    park_windows_cursor();
    assert(hdr->input_write_idx == 4);
    assert(hdr->input_ring[3].kind == NT_SHM_MOUSE_MOVE && hdr->input_ring[3].x == 3940 && hdr->input_ring[3].y == 50);

    g_cursor_park_mode = NT_PARK_WINDOW;
    park_windows_cursor();
    assert(hdr->input_write_idx == 5);
    assert(hdr->input_ring[4].kind == NT_SHM_MOUSE_PARK && hdr->input_ring[4].data == 1);

    g_cursor_park_mode = NT_PARK_NONE;
    park_windows_cursor();
    assert(hdr->input_write_idx == 5); /* None mode sends nothing */

    g_shm_hdr = NULL;
    free(hdr);
}

static void test_child_overlay_classification(void) {
    RailWin owner;
    memset(&owner, 0, sizeof(owner));
    owner.windowId = 0x605f8;
    owner.vis_x = 1000; owner.vis_y = 200; owner.vis_w = 376; owner.vis_h = 410;
    owner.x11_x = 1000; owner.x11_y = 200; owner.x11_w = 376; owner.x11_h = 410;
    owner.xwin  = (Window)0x1234;

    /* WMP floating glass bar (WS_POPUP | WS_EX_LAYERED) -> child overlay even if startup pos raced! */
    RailWin glass;
    memset(&glass, 0, sizeof(glass));
    glass.windowId = 0x60668;
    glass.ownerWindowId = 0x605f8;
    glass.style = WS_POPUP;
    glass.exStyle = WS_EX_LAYERED;
    glass.vis_x = 2819; glass.vis_y = 553; glass.vis_w = 372; glass.vis_h = 55;
    assert(should_be_child_overlay(&glass, &owner) == 1);

    /* Oversized overlay larger than owner -> NOT child overlay */
    RailWin big = glass;
    big.vis_w = 600; big.vis_h = 300;
    assert(should_be_child_overlay(&big, &owner) == 0);

    /* Context menu / flyout (TOOLWINDOW or NOACTIVATE) -> NOT child overlay */
    RailWin menu = glass;
    menu.exStyle |= WS_EX_TOOLWINDOW;
    assert(should_be_child_overlay(&menu, &owner) == 0);
    RailWin flyout = glass;
    flyout.exStyle |= WS_EX_NOACTIVATE;
    assert(should_be_child_overlay(&flyout, &owner) == 0);

    /* Topmost tooltip -> NOT child overlay */
    RailWin tip = glass;
    tip.exStyle |= WS_EX_TOPMOST;
    assert(should_be_child_overlay(&tip, &owner) == 0);

    /* Verify sync_child_overlays_pos keeps child root coords glued when owner drags */
    glass.is_child_overlay = 1;
    glass.parent_xwin = owner.xwin;
    glass.rel_x = 2;
    glass.rel_y = 305;
    g_wins[0] = &owner;
    g_wins[1] = &glass;
    g_win_count = 2;
    owner.x11_x = 1500; owner.x11_y = 400;
    sync_child_overlays_pos(&owner);
    assert(glass.x11_x == 1502 && glass.x11_y == 705);
    g_win_count = 0;

    /* Verify Porter-Duff SRC_OVER premultiplied alpha compositing preserves parent under alpha=0 */
    uint32_t dst[4] = { 0xFF102030u, 0xFF102030u, 0xFF102030u, 0xFF102030u };
    /* 2x1 overlay: pixel0 = transparent (alpha=0), pixel1 = 50% premultiplied white (a=128, rgb=128) */
    uint32_t src[2] = { 0x00000000u, 0x80808080u };
    blend_premul_bgra_over_bgrx((uint8_t *)dst, 8, 2, 2, (const uint8_t *)src, 8, 2, 1, 0, 1);
    assert(dst[0] == 0xFF102030u && dst[1] == 0xFF102030u); /* row 0 untouched */
    assert(dst[2] == 0xFF102030u); /* alpha=0 MUST NOT punch a hole! */
    /* pixel3: 128 + round(0x10 * 127 / 255) = 136, 128 + round(0x20 * 127 / 255) = 144, 128 + round(0x30 * 127 / 255) = 152 */
    assert((dst[3] >> 24) == 0xFFu);
    assert(((dst[3] >> 16) & 0xFFu) == 136u);
    assert(((dst[3] >>  8) & 0xFFu) == 144u);
    assert(( dst[3]        & 0xFFu) == 152u);
}

typedef struct {
    NtLocalFileList *src_list;
    NtRemoteFileDl  *dst_dl;
    int              req_count;
    int              done_status;
} MockClipPipe;

static MockClipPipe *g_mock_pipe = NULL;

static UINT mock_client_fcr(CliprdrClientContext *clip, const CLIPRDR_FILE_CONTENTS_REQUEST *req);
static UINT mock_client_fc_resp(CliprdrClientContext *clip, const CLIPRDR_FILE_CONTENTS_RESPONSE *resp) {
    assert(g_mock_pipe != NULL);
    int ok = (resp->common.msgFlags & CB_RESPONSE_OK) ? 1 : 0;
    int st = nt_remote_dl_on_response(
        g_mock_pipe->dst_dl, clip, NULL, resp->streamId, ok,
        resp->requestedData, resp->cbRequested);
    if (st == 2 || st < 0 || g_mock_pipe->done_status == 0) {
        g_mock_pipe->done_status = st;
    }
    return CHANNEL_RC_OK;
}

static UINT mock_client_fcr(CliprdrClientContext *clip, const CLIPRDR_FILE_CONTENTS_REQUEST *req) {
    assert(g_mock_pipe != NULL);
    g_mock_pipe->req_count++;
    char path[4096] = "";
    int is_dir = 0;
    uint64_t size = 0;
    int valid = nt_local_files_copy_entry(g_mock_pipe->src_list, req->listIndex,
                                          path, sizeof(path), &is_dir, &size);
    return nt_clip_files_serve_entry(clip, NULL, valid, path, is_dir, size, req);
}

static void test_clip_uri_and_file_transfer(void) {
    /* 1. URI decode/encode with spaces, Japanese (よなか), Traditional Chinese (繁體中文) */
    const char *orig = "/home/user/nacho voice/nacho_よなか_繁體.mp3";
    char enc[1024], dec[1024];
    assert(nt_uri_encode_file_path(orig, enc, sizeof(enc)) == 1);
    assert(strncmp(enc, "file:///home/user/nacho%20voice/", strlen("file:///home/user/nacho%20voice/")) == 0);
    assert(nt_uri_decode_file_path(enc, dec, sizeof(dec)) == 1);
    assert(strcmp(dec, orig) == 0);

    /* file://localhost/... authority form */
    assert(nt_uri_decode_file_path("file://localhost/tmp/a%20b.txt", dec, sizeof(dec)) == 1);
    assert(strcmp(dec, "/tmp/a b.txt") == 0);

    /* 2. URI list parser: comments, gnome copy header, CRLF, deduplication */
    const char *uri_list =
        "copy\n"
        "# comment line\r\n"
        "file:///tmp/one%20file.mp3\r\n"
        "file:///tmp/one%20file.mp3\n"
        "file://localhost/tmp/two.txt\r\n";
    char **paths = NULL;
    int npaths = 0;
    assert(nt_parse_uri_list((const uint8_t *)uri_list, strlen(uri_list), &paths, &npaths) == 1);
    assert(npaths == 2);
    assert(strcmp(paths[0], "/tmp/one file.mp3") == 0);
    assert(strcmp(paths[1], "/tmp/two.txt") == 0);
    nt_free_path_list(paths, npaths);

    /* 3. Recursive local build -> FileGroupDescriptorW -> full FileContents loopback download */
    char tmp_src[] = "/tmp/nt-clip-ut-XXXXXX";
    assert(mkdtemp(tmp_src) != NULL);
    char sub_dir[256], file_a[512], file_b[512];
    snprintf(sub_dir, sizeof(sub_dir), "%s/folder_A", tmp_src);
    assert(mkdir(sub_dir, 0700) == 0);
    snprintf(file_a, sizeof(file_a), "%s/nacho_よなか.txt", sub_dir);
    snprintf(file_b, sizeof(file_b), "%s/root file.bin", tmp_src);

    const char *payload_a = "Hello Nacho よなか 繁體中文!";
    FILE *fa = fopen(file_a, "wb");
    assert(fa != NULL);
    assert(fwrite(payload_a, 1, strlen(payload_a), fa) == strlen(payload_a));
    fclose(fa);

    uint8_t payload_b[1024];
    for (size_t i = 0; i < sizeof(payload_b); i++) payload_b[i] = (uint8_t)(i * 7u + 3u);
    FILE *fb = fopen(file_b, "wb");
    assert(fb != NULL);
    assert(fwrite(payload_b, 1, sizeof(payload_b), fb) == sizeof(payload_b));
    fclose(fb);

    char uri_a[1024], uri_b[1024], combined[2200];
    assert(nt_uri_encode_file_path(sub_dir, uri_a, sizeof(uri_a)) == 1);
    assert(nt_uri_encode_file_path(file_b, uri_b, sizeof(uri_b)) == 1);
    snprintf(combined, sizeof(combined), "%s\r\n%s\r\n", uri_a, uri_b);

    NtLocalFileList loc;
    uint8_t *fgdw = NULL;
    size_t fgdw_len = 0;
    assert(nt_local_files_build_from_uris((const uint8_t *)combined, strlen(combined),
                                          &loc, &fgdw, &fgdw_len) == 1);
    assert(loc.count == 3); /* folder_A, folder_A\nacho_よなか.txt, root file.bin */

    /* Verify FreeRDP wire serialization round-trip */
    FILEDESCRIPTORW *parsed = NULL;
    UINT32 pcnt = 0;
    assert(cliprdr_parse_file_list(fgdw, (UINT32)fgdw_len, &parsed, &pcnt) == CHANNEL_RC_OK);
    assert(pcnt == 3);
    assert((parsed[0].dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    free(parsed);

    /* Loopback FileContents SIZE + RANGE download into staging dir */
    NtRemoteFileDl dl;
    nt_remote_dl_init(&dl);
    CliprdrClientContext mock_clip;
    memset(&mock_clip, 0, sizeof(mock_clip));
    mock_clip.ClientFileContentsRequest  = mock_client_fcr;
    mock_clip.ClientFileContentsResponse = mock_client_fc_resp;

    MockClipPipe pipe = { .src_list = &loc, .dst_dl = &dl, .req_count = 0, .done_status = 0 };
    g_mock_pipe = &pipe;
    int st = nt_remote_dl_start(&dl, &mock_clip, NULL, fgdw, fgdw_len);
    g_mock_pipe = NULL;
    assert(st == 1 || st == 2);
    assert(pipe.done_status == 2);
    assert(pipe.req_count == 4); /* 2 files * (SIZE + RANGE) */
    assert(dl.top_count == 2);

    /* Verify downloaded bytes match byte-for-byte */
    char dl_a[512], dl_b[512];
    snprintf(dl_a, sizeof(dl_a), "%s/folder_A/nacho_よなか.txt", dl.stage_dir);
    snprintf(dl_b, sizeof(dl_b), "%s/root file.bin", dl.stage_dir);
    FILE *ra = fopen(dl_a, "rb");
    assert(ra != NULL);
    char check_a[128] = {0};
    assert(fread(check_a, 1, sizeof(check_a), ra) == strlen(payload_a));
    fclose(ra);
    assert(strcmp(check_a, payload_a) == 0);

    FILE *rb = fopen(dl_b, "rb");
    assert(rb != NULL);
    uint8_t check_b[1024];
    assert(fread(check_b, 1, sizeof(check_b), rb) == sizeof(payload_b));
    fclose(rb);
    assert(memcmp(check_b, payload_b, sizeof(payload_b)) == 0);

    /* Verify URI formatting for both text/uri-list and x-special/gnome-copied-files */
    size_t ulen = 0, glen = 0;
    uint8_t *uris = nt_remote_dl_format_uris(&dl, 0, &ulen);
    uint8_t *gnome = nt_remote_dl_format_uris(&dl, 1, &glen);
    assert(uris && ulen > 0 && strstr((const char *)uris, "file://") != NULL);
    assert(gnome && glen > 5 && strncmp((const char *)gnome, "copy\nfile://", 12) == 0);
    free(uris);
    free(gnome);

    nt_remote_dl_reset(&dl);
    nt_local_files_free(&loc);
    free(fgdw);
}

static void test_auto_reconnect_policy(void) {
    /* Must NOT auto-reconnect before initial handshake */
    assert(rail_should_auto_reconnect(0x0002000Du, 0, 0) == 0);
    assert(rail_should_auto_reconnect(0x0002000Du, 1, 0) == 0);

    /* Must auto-reconnect on transport drop / Broken pipe after host suspend/resume */
    assert(rail_should_auto_reconnect(0x0002000Du, 1, 1) == 1);
    assert(rail_should_auto_reconnect(0x00000000u, 1, 1) == 1);
    assert(rail_should_auto_reconnect(ERRINFO_IDLE_TIMEOUT, 1, 1) == 1);

    /* Must NOT auto-reconnect on explicit user logoff or session takeover */
    assert(rail_should_auto_reconnect(ERRINFO_RPC_INITIATED_DISCONNECT, 1, 1) == 0);
    assert(rail_should_auto_reconnect(0x00010001u, 1, 1) == 0);
    assert(rail_should_auto_reconnect(ERRINFO_LOGOFF_BY_USER, 1, 1) == 0);
    assert(rail_should_auto_reconnect(0x0001000Cu, 1, 1) == 0);
    assert(rail_should_auto_reconnect(ERRINFO_RPC_INITIATED_LOGOFF, 1, 1) == 0);
    assert(rail_should_auto_reconnect(ERRINFO_RPC_INITIATED_DISCONNECT_BY_USER, 1, 1) == 0);
    assert(rail_should_auto_reconnect(ERRINFO_DISCONNECTED_BY_OTHER_CONNECTION, 1, 1) == 0);
}

static void test_geom_cache_save_restore_and_pid_guard(void) {
    RailWin w1, w2, w_min;
    memset(&w1, 0, sizeof(w1));
    memset(&w2, 0, sizeof(w2));
    memset(&w_min, 0, sizeof(w_min));

    w1.windowId = 0x1102f4u; w1.xwin = 101; w1.x11_x = 369;  w1.x11_y = 181; w1.x11_w = 1182; w1.x11_h = 717; w1.showState = 5;
    w2.windowId = 0x0b0668u; w2.xwin = 102; w2.x11_x = 2109; w2.x11_y = 281; w2.x11_w = 376;  w2.x11_h = 410; w2.wm_maximized = 1; w2.showState = 3;
    w_min.windowId = 0x8017au; w_min.xwin = 103; w_min.x11_x = -31995; w_min.x11_y = -32000; w_min.x11_w = 2; w_min.x11_h = 28; w_min.showState = WINDOW_SHOW_MINIMIZED;

    g_scr_w = 4040; g_scr_h = 1080;
    g_park_mon_x = 3840; g_park_mon_w = 200;
    g_wins[0] = &w1; g_wins[1] = &w2; g_wins[2] = &w_min;
    g_win_count = 3;

    char path[256];
    snprintf(path, sizeof(path), "/tmp/nt-rail-geom-ut-%d.dat", (int)getpid());
    snapshot_live_win_geoms();
    assert(save_geom_cache_to_path(path, 4504u) == 1);
    g_win_count = 0;

    /* Mismatched agent_pid (e.g. after VM reboot) MUST be rejected */
    assert(load_geom_cache_from_path(path, 9999u) == 0);

    /* Matching agent_pid MUST restore exact pre-disconnect coords for both monitors (and skip minimized) */
    assert(load_geom_cache_from_path(path, 4504u) == 2);
    int rx = 0, ry = 0, rw = 0, rh = 0, rmax = 0;
    assert(take_saved_win_geom(0x1102f4u, &rx, &ry, &rw, &rh, &rmax) == 1);
    assert(rx == 369 && ry == 181 && rw == 1182 && rh == 717 && rmax == 0);
    /* Snapshot mid-startup MUST NOT clobber remaining unconsumed restore entries! */
    g_wins[0] = &w1;
    g_win_count = 1;
    snapshot_live_win_geoms();
    g_win_count = 0;
    /* Second lookup consumes entry */
    assert(take_saved_win_geom(0x1102f4u, &rx, &ry, &rw, &rh, &rmax) == 0);

    assert(take_saved_win_geom(0x0b0668u, &rx, &ry, &rw, &rh, &rmax) == 1);
    assert(rx == 2109 && ry == 281 && rw == 376 && rh == 410 && rmax == 1);

    assert(take_saved_win_geom(0x8017au, &rx, &ry, &rw, &rh, &rmax) == 0);
    unlink(path);
}

static void test_vsock_session_key_and_bridge_lifecycle(void) {
    char key[64] = {0};
    g_vsock_cid = 0;
    strncpy(g_host, "192.168.122.40", sizeof(g_host) - 1);
    rail_session_key(key, sizeof(key));
    assert(strcmp(key, "192.168.122.40") == 0);

    g_vsock_cid = 3;
    rail_session_key(key, sizeof(key));
    assert(strcmp(key, "vsock-3") == 0);

    /* Bridge should bind an ephemeral 127.0.0.1 port and stop cleanly */
    uint16_t lport = 0;
    assert(start_vsock_rdp_bridge(3, 3389, &lport) == 1);
    assert(lport > 0);
    stop_vsock_rdp_bridge();
    g_vsock_cid = 0;
}

static void test_portal_open_url_validation(void) {
    /* Allowed schemes (case-insensitive) */
    assert(rail_validate_open_url("https://github.com/PenguinTruck") == 1);
    assert(rail_validate_open_url("HTTP://example.com/a?b=1&c=2#frag") == 1);
    assert(rail_validate_open_url("mailto:test@example.com") == 1);

    /* Disallowed schemes & injection attempts MUST be rejected */
    assert(rail_validate_open_url("file:///etc/passwd") == 0);
    assert(rail_validate_open_url("javascript:alert(1)") == 0);
    assert(rail_validate_open_url("smb://127.0.0.1/share") == 0);
    assert(rail_validate_open_url("-https://evil.example") == 0);
    assert(rail_validate_open_url("https://example.com/\nfoo") == 0);
    assert(rail_validate_open_url("https://example.com/\tfoo") == 0);
    assert(rail_validate_open_url("") == 0);

    char msg1[] = "OPEN_URL\thttps://github.com/PenguinTruck\n";
    char *u = NULL;
    assert(parse_portal_open_url(msg1, &u) == 1);
    assert(u && strcmp(u, "https://github.com/PenguinTruck") == 0);

    char msg2[] = "OPEN_URL\tfile:///etc/shadow\n";
    assert(parse_portal_open_url(msg2, &u) == 0);

    char msg3[] = "EXEC\t/bin/sh\n";
    assert(parse_portal_open_url(msg3, &u) == 0);
}

static void test_embed_ctl_parser(void) {
    char cls[64] = "";
    unsigned long xid = 0;
    int w = 0, h = 0;
    assert(parse_rail_ctl_embed("EMBED\tnt-win-systemsettings\t0x8c00077\t920\t740\n", cls, sizeof(cls), &xid, &w, &h) == 1);
    assert(strcmp(cls, "nt-win-systemsettings") == 0 && xid == 0x8c00077ul && w == 920 && h == 740);
    assert(parse_rail_ctl_embed("EMBED\t\t0x8c00077\t920\t740\n", cls, sizeof(cls), &xid, &w, &h) == 0);
    assert(parse_rail_ctl_embed("EMBED\tfoo\t0x0\t920\t740\n", cls, sizeof(cls), &xid, &w, &h) == 0);
    assert(parse_rail_ctl_embed("EMBED\tfoo\t0x123\t10\t740\n", cls, sizeof(cls), &xid, &w, &h) == 0);

    xid = 0; w = 0; h = 0;
    assert(parse_rail_ctl_embed_resize("EMBED_RESIZE\t8c00077\t1000\t800\n", &xid, &w, &h) == 1);
    assert(xid == 0x8c00077ul && w == 1000 && h == 800);
    assert(parse_rail_ctl_embed_resize("EMBED_RESIZE\t0\t1000\t800\n", &xid, &w, &h) == 0);

    xid = 0;
    assert(parse_rail_ctl_unembed("UNEMBED\t0x8c00077\n", &xid) == 1);
    assert(xid == 0x8c00077ul);
    assert(parse_rail_ctl_unembed("UNEMBED\t0\n", &xid) == 0);
}

int main(void) {
    printf("Running nt-rail-client C unit tests...\n");
    RUN_TEST(test_shm_abi);
    RUN_TEST(test_evdev_scancodes);
    RUN_TEST(test_utf8_and_utf16_ime);
    RUN_TEST(test_sanitize_and_icon_desktop);
    RUN_TEST(test_geom_and_echo_filter);
    RUN_TEST(test_ctl_socket_parser);
    RUN_TEST(test_event_queue_coalescing);
    RUN_TEST(test_shm_whitelist_and_app_name);
    RUN_TEST(test_icon_cache);
    RUN_TEST(test_shm_mouse_raise_preserves_hwnd);
    RUN_TEST(test_child_overlay_classification);
    RUN_TEST(test_clip_uri_and_file_transfer);
    RUN_TEST(test_auto_reconnect_policy);
    RUN_TEST(test_geom_cache_save_restore_and_pid_guard);
    RUN_TEST(test_vsock_session_key_and_bridge_lifecycle);
    RUN_TEST(test_portal_open_url_validation);
    RUN_TEST(test_embed_ctl_parser);
    printf("All %d C unit tests passed.\n", g_passed);
    return 0;
}
