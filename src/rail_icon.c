#include "rail_internal.h"

void sanitize_app_stem(const char *exe, char *stem, size_t stem_cap) {
    if (!stem || stem_cap == 0) return;
    if (!exe || !exe[0]) {
        snprintf(stem, stem_cap, "app");
        return;
    }
    size_t sl = strlen(exe);
    if (sl > 4 && strcasecmp(exe + sl - 4, ".exe") == 0) sl -= 4;
    size_t j = 0;
    for (size_t i = 0; i < sl && j + 1 < stem_cap; i++) {
        unsigned char c = (unsigned char)exe[i];
        stem[j++] = (isalnum(c) || c == '-' || c == '_') ? (char)tolower(c) : '-';
    }
    stem[j] = '\0';
    if (!stem[0]) snprintf(stem, stem_cap, "app");
}

int save_win_icon_png(const char *desktop_id, const unsigned long *icon_data,
                      size_t icon_len, char *out_path, size_t out_cap) {
    out_path[0] = '\0';
    if (!desktop_id || !desktop_id[0] || !icon_data || icon_len <= 2) return 0;
    unsigned int w = (unsigned int)icon_data[0];
    unsigned int h = (unsigned int)icon_data[1];
    if (w == 0 || h == 0 || w > 256 || h > 256 || 2u + (size_t)w * (size_t)h > icon_len) return 0;
    const char *home = getenv("HOME");
    if (!home || !home[0]) return 0;

    char d1[512], d2[512], d3[512], d4[512];
    snprintf(d1, sizeof(d1), "%s/.local", home);
    snprintf(d2, sizeof(d2), "%s/.local/share", home);
    snprintf(d3, sizeof(d3), "%s/.local/share/icons", home);
    snprintf(d4, sizeof(d4), "%s/.local/share/icons/nt-win", home);
    mkdir(d1, 0755); mkdir(d2, 0755); mkdir(d3, 0755); mkdir(d4, 0755);
    snprintf(out_path, out_cap, "%s/%s.png", d4, desktop_id);

    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", out_path, (int)getpid());
    FILE *fp = fopen(tmp, "wb");
    if (!fp) { out_path[0] = '\0'; return 0; }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info || setjmp(png_jmpbuf(png))) {
        if (png) png_destroy_write_struct(&png, info ? &info : NULL);
        fclose(fp);
        unlink(tmp);
        out_path[0] = '\0';
        return 0;
    }
    png_init_io(png, fp);
    png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    uint8_t *row = (uint8_t *)malloc((size_t)w * 4u);
    if (row) {
        for (unsigned int y = 0; y < h; y++) {
            const unsigned long *src = icon_data + 2 + (size_t)y * (size_t)w;
            for (unsigned int x = 0; x < w; x++) {
                uint32_t px = (uint32_t)src[x];
                row[x * 4 + 0] = (uint8_t)((px >> 16) & 0xFFu);
                row[x * 4 + 1] = (uint8_t)((px >>  8) & 0xFFu);
                row[x * 4 + 2] = (uint8_t)( px        & 0xFFu);
                row[x * 4 + 3] = (uint8_t)((px >> 24) & 0xFFu);
            }
            png_write_row(png, row);
        }
        free(row);
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    if (rename(tmp, out_path) != 0) {
        unlink(tmp);
        out_path[0] = '\0';
        return 0;
    }
    return 1;
}

int resolve_penguin_provider_bin(char *out, size_t out_sz) {
    if (!out || out_sz == 0) return 0;
    out[0] = '\0';
    const char *env = getenv("PENGUIN_PROVIDER_BIN");
    if (env && env[0] && access(env, X_OK) == 0) {
        snprintf(out, out_sz, "%s", env);
        return 1;
    }
    char self[512];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = '\0';
        char *slash = strrchr(self, '/');
        if (slash) {
            *slash = '\0';
            /* Check sibling PenguinTruck/penguin-providers or mono-repo sibling */
            static const char *const kRel[] = {
                "/../penguin-providers/penguin-provider",
                "/../../PenguinTruck/penguin-providers/penguin-provider",
                "/../../penguin-providers/penguin-provider",
                NULL
            };
            for (int i = 0; kRel[i]; i++) {
                char cand[768];
                snprintf(cand, sizeof(cand), "%s%s", self, kRel[i]);
                if (access(cand, X_OK) == 0) {
                    snprintf(out, out_sz, "%s", cand);
                    return 1;
                }
            }
        }
    }
    /* Fallback to PATH lookup via execvp("penguin-provider", ...) */
    snprintf(out, out_sz, "penguin-provider");
    return 1;
}

static void dispatch_penguin_window_hint_ex(Window xwin, const char *app_id,
                                            const char *display_name, const char *icon_path,
                                            int force, int wait_done) {
    if (!app_id || !app_id[0] || !display_name || !display_name[0]) return;
    if (strcmp(app_id, "nt-win-nt-rail") == 0) return;
    char bin[768];
    if (!resolve_penguin_provider_bin(bin, sizeof(bin))) return;

    char xwin_str[32];
    snprintf(xwin_str, sizeof(xwin_str), "0x%lx", (unsigned long)xwin);

    pid_t p1 = fork();
    if (p1 < 0) return;
    if (p1 == 0) {
        if (!wait_done) {
            pid_t p2 = fork();
            if (p2 != 0) _exit(0);
        }
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        char *argv[14];
        int k = 0;
        argv[k++] = bin;
        argv[k++] = "window-hint";
        argv[k++] = "--xwin";
        argv[k++] = xwin_str;
        argv[k++] = "--app-id";
        argv[k++] = (char *)app_id;
        argv[k++] = "--name";
        argv[k++] = (char *)display_name;
        if (icon_path && icon_path[0]) {
            argv[k++] = "--icon";
            argv[k++] = (char *)icon_path;
        }
        if (force) {
            argv[k++] = "--force";
        }
        argv[k] = NULL;
        execvp(bin, argv);
        _exit(127);
    }
    int st = 0;
    (void)waitpid(p1, &st, 0);
}

void dispatch_penguin_window_hint(Window xwin, const char *app_id, const char *display_name,
                                  const char *icon_path, int force) {
    dispatch_penguin_window_hint_ex(xwin, app_id, display_name, icon_path, force, 0);
}

void sync_win_icon_and_desktop(RailWin *rw, int force_desktop) {
    if (!rw || !rw->xwin || rw->is_popup || !rw->desktop_id[0]) return;
    if (rw->icon_data && rw->icon_len > 2) {
        /* Standard EWMH _NET_WM_ICON drives live per-window taskbar icons across KDE/GNOME/Xfce
         * with instant refresh and zero static Icon= path caching! */
        XChangeProperty(g_dpy, rw->xwin, g_net_wm_icon, XA_CARDINAL, 32,
                        PropModeReplace, (const unsigned char *)rw->icon_data,
                        (int)rw->icon_len);
    }
    /* Invariant: never generate or attach a .desktop file for the temporary nt-win-nt-rail fallback */
    if (strcmp(rw->desktop_id, "nt-win-nt-rail") != 0 && (force_desktop || !rw->desktop_hint_sent)) {
        rw->desktop_hint_sent = 1;
        dispatch_penguin_window_hint_ex(rw->xwin, rw->desktop_id, rw->display_name, "none", 1,
                                        force_desktop > 1 ? 1 : 0);
    }
}

void apply_win_app_class(RailWin *rw) {
    if (!rw || !rw->xwin || rw->is_popup) return;
    char exe[48];
    lookup_hwnd_app_name(rw->windowId, exe, sizeof(exe));
    if (!exe[0]) {
        /* Invariant: NEVER downgrade a window from a known real app back to nt-rail
         * (prevents agent-restart race from merging unrelated apps into one taskbar group). */
        if (rw->app_class[0] && strcmp(rw->app_class, "nt-rail") != 0) return;
        snprintf(exe, sizeof(exe), "nt-rail");
    }
    if (strcmp(rw->app_class, exe) == 0) return;

    char stem[48];
    sanitize_app_stem(exe, stem, sizeof(stem));
    snprintf(rw->desktop_id, sizeof(rw->desktop_id), "nt-win-%s", stem);

    if (strcmp(stem, "explorer") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "File Explorer");
    else if (strcmp(stem, "notepad") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Notepad");
    else if (strcmp(stem, "mspaint") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Paint");
    else if (strcmp(stem, "powershell") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Windows PowerShell");
    else if (strcmp(stem, "cmd") == 0) snprintf(rw->display_name, sizeof(rw->display_name), "Command Prompt");
    else {
        snprintf(rw->display_name, sizeof(rw->display_name), "%s", stem);
        rw->display_name[0] = (char)toupper((unsigned char)rw->display_name[0]);
    }

    int was_fallback = (strcmp(rw->app_class, "nt-rail") == 0 && strcmp(exe, "nt-rail") != 0);
    XClassHint ch = { .res_name = rw->desktop_id, .res_class = rw->desktop_id };
    XSetClassHint(g_dpy, rw->xwin, &ch);
    snprintf(rw->app_class, sizeof(rw->app_class), "%s", exe);
    rw->desktop_hint_sent = 0;
    /* When upgrading an already-mapped fallback window OR setting a real identity right before
     * XMapWindow, wait synchronously for penguin-provider so _KDE_NET_WM_DESKTOP_FILE /
     * _GTK_APPLICATION_ID is committed to X11 BEFORE MapNotify (zero async race!). */
    int need_sync_hint = (strcmp(exe, "nt-rail") != 0 && (!rw->mapped || was_fallback));
    sync_win_icon_and_desktop(rw, need_sync_hint ? 2 : 1);
    if (was_fallback && rw->mapped && rw->embed_parent == None && !rw->is_child_overlay) {
        XWithdrawWindow(g_dpy, rw->xwin, DefaultScreen(g_dpy));
        XSync(g_dpy, False);
        XMapWindow(g_dpy, rw->xwin);
    }
    XFlush(g_dpy);
    maybe_attach_rail_embed(rw);
}
