#define _GNU_SOURCE
#include "nt_clip_files.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <winpr/crt.h>
#include <winpr/file.h>
#include <winpr/shell.h>
#include <winpr/string.h>
#include <freerdp/utils/cliprdr_utils.h>

#define NT_CLIP_FILE_CHUNK_BYTES (512u * 1024u)
#define NT_CLIP_MAX_ENUM_FILES   4096u
#define NT_CLIP_MAX_RECUR_DEPTH  24

/* ==================== RFC 3986 file:// URI Codec ==================== */

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int nt_uri_decode_file_path(const char *uri, char *out, size_t cap) {
    if (!uri || !out || cap < 2) return 0;
    out[0] = '\0';
    const char *p = uri;
    if (strncasecmp(p, "file://", 7) == 0) {
        p += 7;
        /* Skip optional authority (e.g. "localhost") up to leading '/' */
        if (*p != '/') {
            const char *slash = strchr(p, '/');
            if (!slash) return 0;
            p = slash;
        }
    } else if (*p != '/') {
        return 0;
    }

    size_t w = 0;
    while (*p && w + 1 < cap) {
        if (*p == '%' && p[1] && p[2]) {
            int hi = hex_val(p[1]);
            int lo = hex_val(p[2]);
            if (hi >= 0 && lo >= 0) {
                out[w++] = (char)((hi << 4) | lo);
                p += 3;
                continue;
            }
        }
        out[w++] = *p++;
    }
    out[w] = '\0';
    while (w > 1 && out[w - 1] == '/') out[--w] = '\0';
    return (out[0] == '/') ? 1 : 0;
}

int nt_uri_encode_file_path(const char *path, char *out, size_t cap) {
    if (!path || path[0] != '/' || !out || cap < 10) return 0;
    static const char kHex[] = "0123456789ABCDEF";
    size_t w = (size_t)snprintf(out, cap, "file://");
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        unsigned char c = *p;
        int safe = (isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~');
        if (safe) {
            if (w + 2 > cap) return 0;
            out[w++] = (char)c;
        } else {
            if (w + 4 > cap) return 0;
            out[w++] = '%';
            out[w++] = kHex[(c >> 4) & 0xF];
            out[w++] = kHex[c & 0xF];
        }
    }
    out[w] = '\0';
    return 1;
}

void nt_free_path_list(char **paths, int count) {
    if (!paths) return;
    for (int i = 0; i < count; i++) free(paths[i]);
    free(paths);
}

int nt_parse_uri_list(const uint8_t *data, size_t len, char ***out_paths, int *out_count) {
    *out_paths = NULL;
    *out_count = 0;
    if (!data || len == 0) return 0;

    char *copy = (char *)malloc(len + 1);
    if (!copy) return 0;
    memcpy(copy, data, len);
    copy[len] = '\0';

    char **paths = NULL;
    int count = 0, cap = 0;
    char *save = NULL;
    for (char *line = strtok_r(copy, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        if (!line[0] || line[0] == '#') continue;
        /* x-special/gnome-copied-files starts with "copy" or "cut" */
        if (strcmp(line, "copy") == 0 || strcmp(line, "cut") == 0) continue;
        char decoded[4096];
        if (!nt_uri_decode_file_path(line, decoded, sizeof(decoded))) continue;

        /* Deduplicate */
        int dup = 0;
        for (int i = 0; i < count; i++) {
            if (strcmp(paths[i], decoded) == 0) { dup = 1; break; }
        }
        if (dup) continue;

        if (count >= cap) {
            int ncap = cap ? cap * 2 : 16;
            char **np = (char **)realloc(paths, (size_t)ncap * sizeof(char *));
            if (!np) break;
            paths = np;
            cap = ncap;
        }
        paths[count] = strdup(decoded);
        if (paths[count]) count++;
    }
    free(copy);

    if (count == 0) {
        free(paths);
        return 0;
    }
    *out_paths = paths;
    *out_count = count;
    return 1;
}

/* ==================== Linux -> Windows FileGroupDescriptorW & Streaming ==================== */

static uint64_t unix_to_filetime(time_t t) {
    if (t <= 0) return 116444736000000000ULL;
    return ((uint64_t)t + 11644473600ULL) * 10000000ULL;
}

void nt_local_files_free(NtLocalFileList *list) {
    if (!list) return;
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i].linux_path);
        free(list->items[i].rel_win);
    }
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int local_files_push(NtLocalFileList *list, const char *linux_path,
                            const char *rel_win, int is_dir, uint64_t size, uint64_t ft) {
    if (list->count >= NT_CLIP_MAX_ENUM_FILES) return 0;
    if (list->count >= list->cap) {
        size_t ncap = list->cap ? list->cap * 2 : 32;
        NtLocalFileEntry *ni = (NtLocalFileEntry *)realloc(list->items, ncap * sizeof(NtLocalFileEntry));
        if (!ni) return 0;
        list->items = ni;
        list->cap = ncap;
    }
    NtLocalFileEntry *e = &list->items[list->count];
    e->linux_path = strdup(linux_path);
    e->rel_win    = strdup(rel_win);
    if (!e->linux_path || !e->rel_win) {
        free(e->linux_path);
        free(e->rel_win);
        return 0;
    }
    e->is_dir   = is_dir;
    e->size     = is_dir ? 0 : size;
    e->filetime = ft;
    list->count++;
    return 1;
}

static void walk_local_entry(NtLocalFileList *list, const char *linux_path,
                             const char *rel_win, int depth) {
    if (depth > NT_CLIP_MAX_RECUR_DEPTH || list->count >= NT_CLIP_MAX_ENUM_FILES) return;
    struct stat st;
    if (lstat(linux_path, &st) != 0) return;
    if (S_ISLNK(st.st_mode)) {
        /* Resolve symlinks to regular files only (avoid symlink directory cycles) */
        if (stat(linux_path, &st) != 0 || !S_ISREG(st.st_mode)) return;
    }

    int is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
    if (!is_dir && !S_ISREG(st.st_mode)) return;
    if (!local_files_push(list, linux_path, rel_win, is_dir, (uint64_t)st.st_size, unix_to_filetime(st.st_mtime))) {
        return;
    }
    if (!is_dir) return;

    DIR *d = opendir(linux_path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child_lin[4096], child_win[1024];
        int nl = snprintf(child_lin, sizeof(child_lin), "%s/%s", linux_path, de->d_name);
        int nw = snprintf(child_win, sizeof(child_win), "%s\\%s", rel_win, de->d_name);
        if (nl > 0 && (size_t)nl < sizeof(child_lin) && nw > 0 && (size_t)nw < sizeof(child_win)) {
            walk_local_entry(list, child_lin, child_win, depth + 1);
        }
    }
    closedir(d);
}

int nt_local_files_build_from_uris(const uint8_t *uri_data, size_t uri_len,
                                   NtLocalFileList *out_list,
                                   uint8_t **out_fgdw, size_t *out_fgdw_len) {
    memset(out_list, 0, sizeof(*out_list));
    *out_fgdw = NULL;
    *out_fgdw_len = 0;

    char **paths = NULL;
    int npaths = 0;
    if (!nt_parse_uri_list(uri_data, uri_len, &paths, &npaths)) return 0;

    for (int i = 0; i < npaths; i++) {
        const char *base = strrchr(paths[i], '/');
        base = (base && base[1]) ? (base + 1) : paths[i];
        if (!base[0]) continue;
        walk_local_entry(out_list, paths[i], base, 0);
    }
    nt_free_path_list(paths, npaths);

    if (out_list->count == 0) return 0;

    FILEDESCRIPTORW *fds = (FILEDESCRIPTORW *)calloc(out_list->count, sizeof(FILEDESCRIPTORW));
    if (!fds) { nt_local_files_free(out_list); return 0; }

    for (size_t i = 0; i < out_list->count; i++) {
        const NtLocalFileEntry *e = &out_list->items[i];
        FILEDESCRIPTORW *fd = &fds[i];
        fd->dwFlags = FD_ATTRIBUTES | FD_FILESIZE | FD_WRITESTIME | FD_SHOWPROGRESSUI;
        fd->dwFileAttributes = e->is_dir ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_ARCHIVE;
        fd->nFileSizeLow  = (UINT32)(e->size & 0xFFFFFFFFu);
        fd->nFileSizeHigh = (UINT32)((e->size >> 32) & 0xFFFFFFFFu);
        fd->ftLastWriteTime.dwLowDateTime  = (UINT32)(e->filetime & 0xFFFFFFFFu);
        fd->ftLastWriteTime.dwHighDateTime = (UINT32)((e->filetime >> 32) & 0xFFFFFFFFu);

        WCHAR *wname = ConvertUtf8ToWCharAlloc(e->rel_win, NULL);
        if (wname) {
            size_t j = 0;
            for (; wname[j] && j + 1 < 260; j++) fd->cFileName[j] = wname[j];
            fd->cFileName[j] = 0;
            free(wname);
        }
    }

    BYTE *ser = NULL;
    UINT32 ser_len = 0;
    UINT rc = cliprdr_serialize_file_list_ex(
        CB_STREAM_FILECLIP_ENABLED | CB_HUGE_FILE_SUPPORT_ENABLED,
        fds, (UINT32)out_list->count, &ser, &ser_len);
    free(fds);

    if (rc != CHANNEL_RC_OK || !ser || ser_len == 0) {
        free(ser);
        nt_local_files_free(out_list);
        return 0;
    }
    *out_fgdw = (uint8_t *)ser;
    *out_fgdw_len = (size_t)ser_len;
    return 1;
}

int nt_local_files_copy_entry(const NtLocalFileList *list, uint32_t list_index,
                              char *path_out, size_t path_cap,
                              int *is_dir_out, uint64_t *size_out) {
    if (!list || list_index >= list->count || !path_out || path_cap < 2) return 0;
    const NtLocalFileEntry *e = &list->items[list_index];
    int n = snprintf(path_out, path_cap, "%s", e->linux_path ? e->linux_path : "");
    if (n <= 0 || (size_t)n >= path_cap) return 0;
    if (is_dir_out) *is_dir_out = e->is_dir;
    if (size_out)   *size_out   = e->size;
    return 1;
}

static UINT send_fc_resp_locked(CliprdrClientContext *clip, pthread_mutex_t *clip_lock,
                                const CLIPRDR_FILE_CONTENTS_RESPONSE *resp) {
    if (clip_lock) pthread_mutex_lock(clip_lock);
    UINT rc = (clip && clip->ClientFileContentsResponse)
                  ? clip->ClientFileContentsResponse(clip, resp)
                  : CHANNEL_RC_OK;
    if (clip_lock) pthread_mutex_unlock(clip_lock);
    return rc;
}

UINT nt_clip_files_serve_entry(CliprdrClientContext *clip, pthread_mutex_t *clip_lock,
                               int valid, const char *linux_path, int is_dir, uint64_t size,
                               const CLIPRDR_FILE_CONTENTS_REQUEST *req) {
    if (!clip || !req) return CHANNEL_RC_OK;

    CLIPRDR_FILE_CONTENTS_RESPONSE resp;
    memset(&resp, 0, sizeof(resp));
    resp.streamId = req->streamId;
    resp.common.msgFlags = CB_RESPONSE_FAIL;

    if (!valid || !linux_path || !linux_path[0]) {
        return send_fc_resp_locked(clip, clip_lock, &resp);
    }

    if (req->dwFlags & FILECONTENTS_SIZE) {
        uint8_t sz_le[8];
        uint64_t sz = size;
        struct stat st;
        if (!is_dir && stat(linux_path, &st) == 0 && S_ISREG(st.st_mode)) {
            sz = (uint64_t)st.st_size;
        }
        for (int b = 0; b < 8; b++) sz_le[b] = (uint8_t)((sz >> (b * 8)) & 0xFFu);
        resp.common.msgFlags = CB_RESPONSE_OK;
        resp.cbRequested = 8;
        resp.requestedData = sz_le;
        return send_fc_resp_locked(clip, clip_lock, &resp);
    }

    if (req->dwFlags & FILECONTENTS_RANGE) {
        uint32_t want = req->cbRequested;
        if (want > 16u * 1024u * 1024u) want = 16u * 1024u * 1024u;
        uint64_t off = ((uint64_t)req->nPositionHigh << 32) | (uint64_t)req->nPositionLow;

        int fd = open(linux_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return send_fc_resp_locked(clip, clip_lock, &resp);

        uint8_t *buf = want > 0 ? (uint8_t *)malloc(want) : NULL;
        if (want > 0 && !buf) {
            close(fd);
            return send_fc_resp_locked(clip, clip_lock, &resp);
        }
        ssize_t got = 0;
        if (want > 0) {
            while ((size_t)got < want) {
                ssize_t r = pread(fd, buf + got, want - (size_t)got, (off_t)(off + (uint64_t)got));
                if (r < 0) {
                    if (errno == EINTR) continue;
                    got = -1;
                    break;
                }
                if (r == 0) break;
                got += r;
            }
        }
        close(fd);

        if (got >= 0) {
            resp.common.msgFlags = CB_RESPONSE_OK;
            resp.cbRequested = (UINT32)got;
            resp.requestedData = buf;
        }
        UINT rc = send_fc_resp_locked(clip, clip_lock, &resp);
        free(buf);
        return rc;
    }

    return send_fc_resp_locked(clip, clip_lock, &resp);
}

/* ==================== Windows -> Linux Async FileContents Download ==================== */

static int mkdir_p(const char *path) {
    char tmp[4096];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0700);
            *p = '/';
        }
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST) return -1;
    return 0;
}

static int sanitize_win_rel_path(const char *win_rel, char *out, size_t cap) {
    if (!win_rel || !win_rel[0] || cap < 2) return 0;
    size_t w = 0;
    const char *p = win_rel;
    while (*p == '\\' || *p == '/') p++;
    while (*p && w + 1 < cap) {
        char c = (*p == '\\') ? '/' : *p;
        /* Reject path traversal ("..") components */
        if (c == '.' && p[1] == '.' && (p[2] == '\0' || p[2] == '\\' || p[2] == '/')) {
            return 0;
        }
        out[w++] = c;
        p++;
    }
    out[w] = '\0';
    return (w > 0 && out[0] != '/') ? 1 : 0;
}

void nt_remote_dl_init(NtRemoteFileDl *dl) {
    memset(dl, 0, sizeof(*dl));
    dl->cur_fd = -1;
    dl->next_stream_id = 1;
}

void nt_remote_dl_reset(NtRemoteFileDl *dl) {
    if (!dl) return;
    if (dl->cur_fd >= 0) { close(dl->cur_fd); dl->cur_fd = -1; }
    nt_free_path_list(dl->rel_paths, dl->count);
    nt_free_path_list(dl->top_linux_paths, dl->top_count);
    free(dl->is_dir);
    free(dl->sizes);
    uint32_t next_id = dl->next_stream_id ? dl->next_stream_id : 1;
    memset(dl, 0, sizeof(*dl));
    dl->cur_fd = -1;
    dl->next_stream_id = next_id;
}

static int send_fcr(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                    pthread_mutex_t *clip_lock, int idx,
                    uint32_t flags, uint64_t offset, uint32_t cb) {
    CLIPRDR_FILE_CONTENTS_REQUEST req;
    memset(&req, 0, sizeof(req));
    dl->cur_stream_id = dl->next_stream_id++;
    if (dl->cur_stream_id == 0) dl->cur_stream_id = dl->next_stream_id++;
    req.streamId      = dl->cur_stream_id;
    req.listIndex     = (UINT32)idx;
    req.dwFlags       = flags;
    req.nPositionLow  = (UINT32)(offset & 0xFFFFFFFFu);
    req.nPositionHigh = (UINT32)((offset >> 32) & 0xFFFFFFFFu);
    req.cbRequested   = cb;
    if (clip_lock) pthread_mutex_lock(clip_lock);
    UINT rc = (clip && clip->ClientFileContentsRequest)
                  ? clip->ClientFileContentsRequest(clip, &req)
                  : ERROR_INTERNAL_ERROR;
    if (clip_lock) pthread_mutex_unlock(clip_lock);
    return rc == CHANNEL_RC_OK ? 1 : 0;
}

static int advance_remote_dl(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                             pthread_mutex_t *clip_lock) {
    while (dl->cur_idx < dl->count) {
        int i = dl->cur_idx;
        char full[4096];
        snprintf(full, sizeof(full), "%s/%s", dl->stage_dir, dl->rel_paths[i]);
        if (dl->is_dir[i]) {
            mkdir_p(full);
            dl->cur_idx++;
            continue;
        }
        /* Ensure parent dir exists */
        char *slash = strrchr(full, '/');
        if (slash) {
            *slash = '\0';
            mkdir_p(full);
            *slash = '/';
        }
        dl->cur_fd = open(full, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
        if (dl->cur_fd < 0) return -1;
        dl->cur_offset = 0;
        dl->cur_size = dl->sizes[i];
        dl->stage = 1; /* Request authoritative SIZE first */
        if (!send_fcr(dl, clip, clip_lock, i, FILECONTENTS_SIZE, 0, 8)) return -1;
        return 1;
    }
    dl->active = 0;
    dl->stage = 0;
    return 2; /* All done! */
}

int nt_remote_dl_start(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                       pthread_mutex_t *clip_lock,
                       const uint8_t *fgdw, size_t fgdw_len) {
    nt_remote_dl_reset(dl);
    if (!fgdw || fgdw_len < 4) return 0;

    FILEDESCRIPTORW *fds = NULL;
    UINT32 count = 0;
    if (cliprdr_parse_file_list(fgdw, (UINT32)fgdw_len, &fds, &count) != CHANNEL_RC_OK ||
        !fds || count == 0) {
        free(fds);
        return 0;
    }

    static uint32_t s_gen = 0;
    snprintf(dl->stage_dir, sizeof(dl->stage_dir), "/tmp/nt-clip-rx-%u/%u-%u",
             (unsigned)getuid(), (unsigned)getpid(), ++s_gen);
    if (mkdir_p(dl->stage_dir) != 0) {
        free(fds);
        return 0;
    }

    dl->rel_paths = (char **)calloc(count, sizeof(char *));
    dl->top_linux_paths = (char **)calloc(count, sizeof(char *));
    dl->is_dir = (int *)calloc(count, sizeof(int));
    dl->sizes  = (uint64_t *)calloc(count, sizeof(uint64_t));
    if (!dl->rel_paths || !dl->top_linux_paths || !dl->is_dir || !dl->sizes) {
        free(fds);
        nt_remote_dl_reset(dl);
        return 0;
    }

    for (UINT32 i = 0; i < count; i++) {
        char *utf8 = ConvertWCharNToUtf8Alloc(fds[i].cFileName, 260, NULL);
        char rel[1024];
        int ok = utf8 && sanitize_win_rel_path(utf8, rel, sizeof(rel));
        free(utf8);
        if (!ok) continue;

        int idx = dl->count++;
        dl->rel_paths[idx] = strdup(rel);
        dl->is_dir[idx] = ((fds[i].dwFlags & FD_ATTRIBUTES) &&
                           (fds[i].dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
        dl->sizes[idx] = ((uint64_t)fds[i].nFileSizeHigh << 32) | (uint64_t)fds[i].nFileSizeLow;

        /* Top-level entry has no '/' in its relative path */
        if (strchr(rel, '/') == NULL) {
            char full[4096];
            snprintf(full, sizeof(full), "%s/%s", dl->stage_dir, rel);
            dl->top_linux_paths[dl->top_count++] = strdup(full);
        }
    }
    free(fds);

    if (dl->count == 0) {
        nt_remote_dl_reset(dl);
        return 0;
    }

    dl->active = 1;
    dl->cur_idx = 0;
    int st = advance_remote_dl(dl, clip, clip_lock);
    if (st < 0) { nt_remote_dl_reset(dl); return 0; }
    return st;
}

int nt_remote_dl_on_response(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                             pthread_mutex_t *clip_lock,
                             uint32_t stream_id, int ok,
                             const uint8_t *data, uint32_t len) {
    if (!dl || !dl->active || stream_id != dl->cur_stream_id) return 1;
    if (!ok) {
        nt_remote_dl_reset(dl);
        return -1;
    }

    if (dl->stage == 1) {
        /* Received FILECONTENTS_SIZE (8-byte LE uint64) */
        if (data && len >= 8) {
            uint64_t sz = 0;
            for (int b = 0; b < 8; b++) sz |= ((uint64_t)data[b] << (b * 8));
            dl->cur_size = sz;
        }
        if (dl->cur_size == 0) {
            if (dl->cur_fd >= 0) { close(dl->cur_fd); dl->cur_fd = -1; }
            dl->cur_idx++;
            return advance_remote_dl(dl, clip, clip_lock);
        }
        dl->stage = 2;
        uint32_t req_len = (dl->cur_size > NT_CLIP_FILE_CHUNK_BYTES)
                               ? NT_CLIP_FILE_CHUNK_BYTES
                               : (uint32_t)dl->cur_size;
        if (!send_fcr(dl, clip, clip_lock, dl->cur_idx, FILECONTENTS_RANGE, 0, req_len)) {
            nt_remote_dl_reset(dl);
            return -1;
        }
        return 1;
    }

    if (dl->stage == 2) {
        if (data && len > 0 && dl->cur_fd >= 0) {
            size_t written = 0;
            while (written < len) {
                ssize_t w = write(dl->cur_fd, data + written, len - written);
                if (w < 0) {
                    if (errno == EINTR) continue;
                    nt_remote_dl_reset(dl);
                    return -1;
                }
                written += (size_t)w;
            }
            dl->cur_offset += len;
        }
        if (len == 0 || dl->cur_offset >= dl->cur_size) {
            if (dl->cur_fd >= 0) { close(dl->cur_fd); dl->cur_fd = -1; }
            dl->cur_idx++;
            return advance_remote_dl(dl, clip, clip_lock);
        }
        uint64_t rem = dl->cur_size - dl->cur_offset;
        uint32_t req_len = (rem > NT_CLIP_FILE_CHUNK_BYTES) ? NT_CLIP_FILE_CHUNK_BYTES : (uint32_t)rem;
        if (!send_fcr(dl, clip, clip_lock, dl->cur_idx, FILECONTENTS_RANGE, dl->cur_offset, req_len)) {
            nt_remote_dl_reset(dl);
            return -1;
        }
        return 1;
    }

    return 1;
}

uint8_t *nt_remote_dl_format_uris(const NtRemoteFileDl *dl, int prepend_copy, size_t *out_len) {
    *out_len = 0;
    if (!dl || dl->top_count <= 0) return NULL;
    size_t cap = 4096, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return NULL;

    if (prepend_copy) {
        memcpy(buf, "copy\n", 5);
        len = 5;
    }
    for (int i = 0; i < dl->top_count; i++) {
        char uri[8192];
        if (!nt_uri_encode_file_path(dl->top_linux_paths[i], uri, sizeof(uri))) continue;
        size_t ulen = strlen(uri);
        size_t need = len + ulen + 4;
        if (need > cap) {
            while (cap < need) cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        memcpy(buf + len, uri, ulen);
        len += ulen;
        if (prepend_copy) {
            if (i + 1 < dl->top_count) buf[len++] = '\n';
        } else {
            buf[len++] = '\r';
            buf[len++] = '\n';
        }
    }
    buf[len] = '\0';
    *out_len = len;
    return (uint8_t *)buf;
}
