#ifndef NT_CLIP_FILES_H
#define NT_CLIP_FILES_H

#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include <freerdp/client/cliprdr.h>

/*
 * Modular MS-RDPECLIP File Transfer & RFC 3986 file:// URI Codec
 *
 * Handles:
 *   - Linux text/uri-list <-> Windows FileGroupDescriptorW (recursive directory walk)
 *   - Streaming multi-GB FileContentsRequest/Response (Linux -> Windows)
 *   - Downloading Windows FileGroupDescriptorW + FileContents into per-session staging
 *     and formatting text/uri-list / x-special/gnome-copied-files (Windows -> Linux)
 */

typedef struct {
    char    *linux_path;  /* Absolute local path on Linux */
    char    *rel_win;     /* Relative Windows path with backslashes (e.g. "folder\\a.mp3") */
    int      is_dir;
    uint64_t size;
    uint64_t filetime;    /* Windows 100ns FILETIME since 1601-01-01 */
} NtLocalFileEntry;

typedef struct {
    NtLocalFileEntry *items;
    size_t            count;
    size_t            cap;
} NtLocalFileList;

/* Pure URI codec helpers (unit-tested in test_rail_unit.c) */
int  nt_uri_decode_file_path(const char *uri, char *out, size_t cap);
int  nt_uri_encode_file_path(const char *path, char *out, size_t cap);
int  nt_parse_uri_list(const uint8_t *data, size_t len, char ***out_paths, int *out_count);
void nt_free_path_list(char **paths, int count);

/* Build recursive file list + serialize MS-RDPECLIP FileGroupDescriptorW */
void nt_local_files_free(NtLocalFileList *list);
int  nt_local_files_build_from_uris(const uint8_t *uri_data, size_t uri_len,
                                    NtLocalFileList *out_list,
                                    uint8_t **out_fgdw, size_t *out_fgdw_len);

/* Copy one entry's metadata out under caller's list mutex so disk I/O runs lock-free. */
int  nt_local_files_copy_entry(const NtLocalFileList *list, uint32_t list_index,
                               char *path_out, size_t path_cap,
                               int *is_dir_out, uint64_t *size_out);

/* Serve a Windows ServerFileContentsRequest (FILECONTENTS_SIZE / FILECONTENTS_RANGE)
 * from already-copied entry metadata; locks clip_lock (if non-NULL) only around RDP send. */
UINT nt_clip_files_serve_entry(CliprdrClientContext *clip, pthread_mutex_t *clip_lock,
                               int valid, const char *linux_path, int is_dir, uint64_t size,
                               const CLIPRDR_FILE_CONTENTS_REQUEST *req);

/* Windows -> Linux async download state machine */
typedef struct {
    int       active;
    char      stage_dir[256];
    char    **rel_paths;      /* Normalized POSIX relative paths from FileGroupDescriptorW */
    int      *is_dir;
    uint64_t *sizes;
    int       count;
    int       cur_idx;
    int       stage;          /* 0=idle, 1=awaiting SIZE, 2=awaiting RANGE */
    uint64_t  cur_offset;
    uint64_t  cur_size;
    int       cur_fd;
    uint32_t  cur_stream_id;
    uint32_t  next_stream_id;
    char    **top_linux_paths;
    int       top_count;
} NtRemoteFileDl;

void nt_remote_dl_init(NtRemoteFileDl *dl);
void nt_remote_dl_reset(NtRemoteFileDl *dl);

/* Start downloading files described by Windows FileGroupDescriptorW bytes.
 * Returns: 1 = async download started (wait for FileContentsResponse),
 *          2 = completed immediately (e.g. empty dirs / 0-byte files only),
 *          0 = failed. */
int  nt_remote_dl_start(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                        pthread_mutex_t *clip_lock,
                        const uint8_t *fgdw, size_t fgdw_len);

/* Feed one ServerFileContentsResponse into `dl`.
 * Returns: 1 = still downloading, 2 = all files finished, -1 = failed. */
int  nt_remote_dl_on_response(NtRemoteFileDl *dl, CliprdrClientContext *clip,
                              pthread_mutex_t *clip_lock,
                              uint32_t stream_id, int ok,
                              const uint8_t *data, uint32_t len);

/* Format completed download's top-level paths into text/uri-list (or gnome-copied-files if prepend_copy=1). */
uint8_t *nt_remote_dl_format_uris(const NtRemoteFileDl *dl, int prepend_copy, size_t *out_len);

#endif /* NT_CLIP_FILES_H */
