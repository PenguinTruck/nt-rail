/* NT-Seamless Bidirectional Clipboard Bridge (X11 XFixes/INCR <-> FreeRDP3 cliprdr)
 *
 * Uses libwinpr3 wClipboard built-in synthesizers (CF_UNICODETEXT <-> UTF8_STRING,
 * HTML Format <-> text/html, CF_DIB/DIBV5 <-> image/bmp) plus libpng16 for lossless
 * PNG <-> DIB conversion and raw byte-for-byte pass-through for arbitrary software objects
 * (RTF, SVG, Chromium Web Custom Data, LibreOffice/Office/Qt/GTK custom MIME formats).
 */

#define _GNU_SOURCE
#include "nt_clip.h"
#include "nt_clip_files.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <X11/Xatom.h>
#include <X11/extensions/Xfixes.h>
#include <png.h>
#include <winpr/clipboard.h>

#define NT_CLIP_MAX_FMTS       64
#define NT_CLIP_MAX_PENDING    16
#define NT_CLIP_MAX_INCR_OUT    8
#define NT_CLIP_MAX_CACHE      12
#define NT_CLIP_INCR_CHUNK  (200u * 1024u)
#define NT_CLIP_MAX_BYTES   (64u * 1024u * 1024u)

/* Standard Win32 clipboard format IDs */
#define WIN_CF_TEXT         1u
#define WIN_CF_DIB          8u
#define WIN_CF_UNICODETEXT  13u
#define WIN_CF_DIBV5        17u
#define WIN_CF_CUSTOM_BASE  0xC100u

/* Conversion modes */
enum {
    CONV_RAW = 0,
    CONV_WINPR,          /* Use libwinpr3 wClipboard (src_wcb_id -> dst_wcb_id) */
    CONV_PNG_TO_DIB,     /* Linux image/png -> Windows 24-bit BI_RGB CF_DIB */
    CONV_DIB_TO_PNG,     /* Windows CF_DIB/DIBV5 -> Linux image/png */
    CONV_PNG_TO_BMP,     /* Windows PNG -> Linux image/bmp */
    CONV_BMP_TO_PNG,     /* Linux image/bmp -> Windows PNG */
    CONV_URI_TO_FGDW,    /* Linux text/uri-list -> Windows FileGroupDescriptorW + FileContents */
    CONV_DROP_FGDW,      /* Cached XDND drop FileGroupDescriptorW -> Windows */
    CONV_FGDW_TO_URI,    /* Windows FileGroupDescriptorW + FileContents -> Linux text/uri-list */
    CONV_FGDW_TO_GNOME   /* Windows FileGroupDescriptorW + FileContents -> x-special/gnome-copied-files */
};

/* Thread-safe RDP -> X11 clipboard queue */
enum {
    CQ_MONITOR_READY     = 1,
    CQ_SRV_FMT_LIST      = 2,
    CQ_SRV_DATA_REQ      = 3,
    CQ_SRV_DATA_RESP     = 4,
    CQ_SRV_FMT_LIST_RESP = 5,
    CQ_SRV_FILE_RESP     = 6
};

typedef struct {
    UINT32 id;
    char   name[128];
} ClipFmtItem;

typedef struct {
    int          type;
    /* CQ_SRV_FMT_LIST */
    int          num_fmts;
    ClipFmtItem *fmts;
    /* CQ_SRV_DATA_REQ */
    UINT32       req_fmt_id;
    /* CQ_SRV_DATA_RESP / CQ_SRV_FMT_LIST_RESP / CQ_SRV_FILE_RESP */
    int          resp_ok;
    uint32_t     stream_id;
    uint8_t     *resp_data;
    uint32_t     resp_len;
} ClipQEvt;

#define CLIP_Q_CAP 64

typedef struct {
    Atom   x_target;     /* Linux X11 target atom advertised in TARGETS */
    UINT32 win_fmt_id;   /* Windows formatId to request */
    int    conv;         /* CONV_* */
    UINT32 wcb_src;      /* libwinpr3 src format ID (for CONV_WINPR) */
    UINT32 wcb_dst;      /* libwinpr3 dst format ID (for CONV_WINPR) */
    int    strip_nul;    /* Strip trailing NUL bytes for X11 text targets */
} RemoteTargetMap;

typedef struct {
    UINT32 win_fmt_id;   /* Format ID advertised to Windows in ClientFormatList */
    char   win_name[128];/* Format name (empty for standard CF_*) */
    Atom   x_src_target; /* Linux X11 target atom to fetch from Linux owner */
    int    conv;         /* CONV_* */
    UINT32 wcb_src;      /* libwinpr3 src format ID */
    UINT32 wcb_dst;      /* libwinpr3 dst format ID */
} LocalFmtMap;

typedef struct {
    int      in_use;
    Window   requestor;
    Atom     selection;
    Atom     target;
    Atom     property;
    Time     time;
    UINT32   win_fmt_id;
    int      conv;
    UINT32   wcb_src;
    UINT32   wcb_dst;
    int      strip_nul;
} PendingXReq;

typedef struct {
    int      in_use;
    Window   requestor;
    Atom     property;
    Atom     target;
    uint8_t *data;
    size_t   len;
    size_t   offset;
} IncrOutStream;

typedef struct {
    int      in_use;
    UINT32   win_fmt_id;
    uint8_t *data;
    uint32_t len;
} RemoteCacheEntry;

/* ==================== Global Clipboard State ==================== */
static Display *g_dpy = NULL;
static Window   g_root = 0;
static Window   g_clip_win = 0;
static int      g_wake_fd = -1;
static int      g_has_xfixes = 0;
static int      g_xfixes_evt_base = 0;

static Atom g_atom_clipboard = 0;
static Atom g_atom_targets = 0;
static Atom g_atom_timestamp = 0;
static Atom g_atom_incr = 0;
static Atom g_atom_prop = 0;
static Atom g_atom_utf8 = 0;
static Atom g_atom_text_plain_utf8 = 0;
static Atom g_atom_text_plain = 0;
static Atom g_atom_text_html = 0;
static Atom g_atom_text_rtf = 0;
static Atom g_atom_app_rtf = 0;
static Atom g_atom_image_png = 0;
static Atom g_atom_image_bmp = 0;
static Atom g_atom_uri_list = 0;
static Atom g_atom_gnome_files = 0;

static wClipboard *g_wcb = NULL;
static UINT32 g_wcb_utf8 = 0;
static UINT32 g_wcb_uni = 0;
static UINT32 g_wcb_text = 0;
static UINT32 g_wcb_html_l = 0;
static UINT32 g_wcb_html_w = 0;
static UINT32 g_wcb_dib = 0;
static UINT32 g_wcb_dibv5 = 0;
static UINT32 g_wcb_bmp = 0;

static pthread_mutex_t g_clip_ctx_lock = PTHREAD_MUTEX_INITIALIZER;
static CliprdrClientContext *g_clip_ctx = NULL;
static int g_clip_ready = 0;

static pthread_mutex_t g_clip_qlock = PTHREAD_MUTEX_INITIALIZER;
static ClipQEvt g_clip_q[CLIP_Q_CAP];
static int g_cq_head = 0, g_cq_tail = 0;

/* Windows -> Linux state */
static RemoteTargetMap  g_rem_map[NT_CLIP_MAX_FMTS];
static int              g_rem_count = 0;
static Atom             g_rem_targets[NT_CLIP_MAX_FMTS + 4];
static int              g_rem_targets_count = 0;
static Time             g_owner_time = CurrentTime;
static int              g_we_own_x11 = 0;
static PendingXReq      g_pending_x[NT_CLIP_MAX_PENDING];
static int              g_srv_req_inflight = 0;
static UINT32           g_srv_req_fmt_id = 0;
static RemoteCacheEntry g_rem_cache[NT_CLIP_MAX_CACHE];
static IncrOutStream    g_incr_out[NT_CLIP_MAX_INCR_OUT];

/* Linux -> Windows state */
static LocalFmtMap      g_loc_map[NT_CLIP_MAX_FMTS];
static int              g_loc_count = 0;
static int              g_loc_req_active = 0;
static LocalFmtMap      g_loc_req_fmt;
static int              g_loc_incr_active = 0;
static uint8_t         *g_loc_incr_buf = NULL;
static size_t           g_loc_incr_len = 0;
static size_t           g_loc_incr_cap = 0;

/* Bidirectional MS-RDPECLIP File Transfer & XDND Drop State */
static pthread_mutex_t  g_loc_files_lock = PTHREAD_MUTEX_INITIALIZER;
static NtLocalFileList  g_loc_files;
static uint8_t         *g_drop_fgdw = NULL;
static size_t           g_drop_fgdw_len = 0;
static uint32_t         g_pending_drop_wid = 0;
static NtClipDropPasteCb g_drop_paste_cb = NULL;
static NtRemoteFileDl   g_rem_dl;
static int              g_rem_files_ready = 0;

/* ==================== PNG <-> DIB Lossless Codecs (libpng16) ==================== */

typedef struct {
    uint8_t *buf;
    size_t   len;
    size_t   cap;
} MemBuf;

static void png_write_mem_cb(png_structp png_ptr, png_bytep data, png_size_t length) {
    MemBuf *mb = (MemBuf *)png_get_io_ptr(png_ptr);
    if (!mb || mb->len + length > NT_CLIP_MAX_BYTES) {
        png_error(png_ptr, "PNG output too large");
        return;
    }
    if (mb->len + length > mb->cap) {
        size_t ncap = mb->cap ? mb->cap * 2 : 65536;
        while (ncap < mb->len + length) ncap *= 2;
        uint8_t *nb = (uint8_t *)realloc(mb->buf, ncap);
        if (!nb) { png_error(png_ptr, "OOM"); return; }
        mb->buf = nb;
        mb->cap = ncap;
    }
    memcpy(mb->buf + mb->len, data, length);
    mb->len += length;
}

static void png_flush_noop(png_structp png_ptr) { (void)png_ptr; }

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         pos;
} MemRead;

static void png_read_mem_cb(png_structp png_ptr, png_bytep out, png_size_t length) {
    MemRead *mr = (MemRead *)png_get_io_ptr(png_ptr);
    if (!mr || mr->pos + length > mr->len) {
        png_error(png_ptr, "Unexpected EOF in PNG");
        return;
    }
    memcpy(out, mr->data + mr->pos, length);
    mr->pos += length;
}

static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline int32_t rd_i32_le(const uint8_t *p) { return (int32_t)rd_u32_le(p); }
static inline void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF); p[3] = (uint8_t)((v >> 24) & 0xFF);
}
static inline void wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF); p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static uint8_t extract_masked_chan(uint32_t px, uint32_t mask) {
    if (mask == 0) return 0;
    int shift = 0;
    while (((mask >> shift) & 1u) == 0 && shift < 32) shift++;
    uint32_t maxv = mask >> shift;
    if (maxv == 0) return 0;
    uint32_t v = (px & mask) >> shift;
    return (uint8_t)((v * 255u + maxv / 2u) / maxv);
}

/* Convert Windows CF_DIB / CF_DIBV5 -> lossless RGBA PNG */
static uint8_t *dib_to_png(const uint8_t *dib, size_t dib_len, size_t *out_len) {
    if (!dib || dib_len < 40) return NULL;
    uint32_t hdr_sz = rd_u32_le(dib + 0);
    if (hdr_sz < 40 || hdr_sz > dib_len) return NULL;
    int32_t w = rd_i32_le(dib + 4);
    int32_t h_raw = rd_i32_le(dib + 8);
    uint16_t bpp = rd_u16_le(dib + 14);
    uint32_t comp = rd_u32_le(dib + 16);
    uint32_t clr_used = rd_u32_le(dib + 32);

    int top_down = (h_raw < 0);
    int32_t h = top_down ? -h_raw : h_raw;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return NULL;
    if ((uint64_t)w * (uint64_t)h * 4ULL > NT_CLIP_MAX_BYTES) return NULL;
    if (comp != 0 /* BI_RGB */ && comp != 3 /* BI_BITFIELDS */) return NULL;

    uint32_t rmask = 0x00FF0000u, gmask = 0x0000FF00u, bmask = 0x000000FFu, amask = 0xFF000000u;
    size_t px_off = hdr_sz;
    if (comp == 3) {
        if (hdr_sz == 40) {
            if (dib_len < 52) return NULL;
            rmask = rd_u32_le(dib + 40);
            gmask = rd_u32_le(dib + 44);
            bmask = rd_u32_le(dib + 48);
            amask = 0;
            px_off = 52;
        } else if (hdr_sz >= 56) {
            rmask = rd_u32_le(dib + 40);
            gmask = rd_u32_le(dib + 44);
            bmask = rd_u32_le(dib + 48);
            amask = rd_u32_le(dib + 52);
        }
    } else if (bpp == 16) {
        rmask = 0x7C00u; gmask = 0x03E0u; bmask = 0x001Fu; amask = 0;
    }

    const uint8_t *palette = NULL;
    uint32_t pal_cnt = 0;
    if (bpp <= 8) {
        pal_cnt = clr_used ? clr_used : (1u << bpp);
        if (px_off + (size_t)pal_cnt * 4 > dib_len) return NULL;
        palette = dib + px_off;
        px_off += (size_t)pal_cnt * 4;
    } else if (clr_used > 0 && hdr_sz == 40 && comp == 0) {
        px_off += (size_t)clr_used * 4;
    }

    size_t src_stride = ((((size_t)w * (size_t)bpp) + 31u) / 32u) * 4u;
    if (px_off + src_stride * (size_t)h > dib_len) return NULL;
    const uint8_t *src = dib + px_off;

    uint8_t *rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    if (!rgba) return NULL;

    int has_any_alpha = 0;
    for (int y = 0; y < h; y++) {
        int sy = top_down ? y : (h - 1 - y);
        const uint8_t *srow = src + (size_t)sy * src_stride;
        uint8_t *drow = rgba + (size_t)y * (size_t)w * 4;
        if (bpp == 32 && comp == 0) {
            for (int x = 0; x < w; x++) {
                drow[x * 4 + 0] = srow[x * 4 + 2];
                drow[x * 4 + 1] = srow[x * 4 + 1];
                drow[x * 4 + 2] = srow[x * 4 + 0];
                drow[x * 4 + 3] = srow[x * 4 + 3];
                if (srow[x * 4 + 3]) has_any_alpha = 1;
            }
        } else if (bpp == 32 && comp == 3) {
            for (int x = 0; x < w; x++) {
                uint32_t px = rd_u32_le(srow + x * 4);
                drow[x * 4 + 0] = extract_masked_chan(px, rmask);
                drow[x * 4 + 1] = extract_masked_chan(px, gmask);
                drow[x * 4 + 2] = extract_masked_chan(px, bmask);
                uint8_t a = amask ? extract_masked_chan(px, amask) : 255;
                drow[x * 4 + 3] = a;
                if (amask && a) has_any_alpha = 1;
            }
            if (!amask) has_any_alpha = 1;
        } else if (bpp == 24) {
            for (int x = 0; x < w; x++) {
                drow[x * 4 + 0] = srow[x * 3 + 2];
                drow[x * 4 + 1] = srow[x * 3 + 1];
                drow[x * 4 + 2] = srow[x * 3 + 0];
                drow[x * 4 + 3] = 255;
            }
            has_any_alpha = 1;
        } else if (bpp == 16) {
            for (int x = 0; x < w; x++) {
                uint32_t px = rd_u16_le(srow + x * 2);
                drow[x * 4 + 0] = extract_masked_chan(px, rmask);
                drow[x * 4 + 1] = extract_masked_chan(px, gmask);
                drow[x * 4 + 2] = extract_masked_chan(px, bmask);
                drow[x * 4 + 3] = 255;
            }
            has_any_alpha = 1;
        } else if (bpp == 8 && palette) {
            for (int x = 0; x < w; x++) {
                uint32_t idx = srow[x];
                if (idx >= pal_cnt) idx = 0;
                drow[x * 4 + 0] = palette[idx * 4 + 2];
                drow[x * 4 + 1] = palette[idx * 4 + 1];
                drow[x * 4 + 2] = palette[idx * 4 + 0];
                drow[x * 4 + 3] = 255;
            }
            has_any_alpha = 1;
        } else {
            free(rgba);
            return NULL;
        }
    }
    if (!has_any_alpha) {
        /* 32-bit BGRX DIB (e.g. Classic Paint): force opaque alpha */
        size_t npx = (size_t)w * (size_t)h;
        for (size_t i = 0; i < npx; i++) rgba[i * 4 + 3] = 255;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info) {
        if (png) png_destroy_write_struct(&png, info ? &info : NULL);
        free(rgba);
        return NULL;
    }

    MemBuf mb = { NULL, 0, 0 };
    png_bytep *rows = (png_bytep *)malloc((size_t)h * sizeof(png_bytep));
    if (!rows || setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        free(rows);
        free(rgba);
        free(mb.buf);
        return NULL;
    }

    png_set_write_fn(png, &mb, png_write_mem_cb, png_flush_noop);
    png_set_compression_level(png, 3); /* fast lossless compression */
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8,
                 PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);
    for (int y = 0; y < h; y++) rows[y] = rgba + (size_t)y * (size_t)w * 4;
    png_write_image(png, rows);
    png_write_end(png, NULL);

    png_destroy_write_struct(&png, &info);
    free(rows);
    free(rgba);
    *out_len = mb.len;
    return mb.buf;
}

/* Convert Linux image/png -> standard 24-bit BI_RGB CF_DIB (100% Classic Paint & Win32 compatible;
 * modern Windows apps receive lossless RGBA via the parallel "PNG" format!) */
static uint8_t *png_to_dib(const uint8_t *png_data, size_t png_len, size_t *out_len) {
    if (!png_data || png_len < 8 || png_sig_cmp(png_data, 0, 8) != 0) return NULL;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    png_infop info = png ? png_create_info_struct(png) : NULL;
    if (!png || !info) {
        if (png) png_destroy_read_struct(&png, info ? &info : NULL, NULL);
        return NULL;
    }

    uint8_t *rgba = NULL;
    png_bytep *rows = NULL;
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        free(rows);
        free(rgba);
        return NULL;
    }

    MemRead mr = { png_data, png_len, 0 };
    png_set_read_fn(png, &mr, png_read_mem_cb);
    png_read_info(png, info);

    png_uint_32 w = png_get_image_width(png, info);
    png_uint_32 h = png_get_image_height(png, info);
    int bit_depth = png_get_bit_depth(png, info);
    int color_type = png_get_color_type(png, info);
    if (w == 0 || h == 0 || w > 16384 || h > 16384 || (uint64_t)w * h * 4ULL > NT_CLIP_MAX_BYTES) {
        png_destroy_read_struct(&png, &info, NULL);
        return NULL;
    }

    if (bit_depth == 16) png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (!(color_type & PNG_COLOR_MASK_ALPHA)) png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
    png_read_update_info(png, info);

    rgba = (uint8_t *)malloc((size_t)w * (size_t)h * 4);
    rows = (png_bytep *)malloc((size_t)h * sizeof(png_bytep));
    if (!rgba || !rows) {
        png_destroy_read_struct(&png, &info, NULL);
        free(rows); free(rgba);
        return NULL;
    }
    for (png_uint_32 y = 0; y < h; y++) rows[y] = rgba + (size_t)y * (size_t)w * 4;
    png_read_image(png, rows);
    png_read_end(png, NULL);
    png_destroy_read_struct(&png, &info, NULL);
    free(rows);

    size_t dst_stride = (((size_t)w * 3u) + 3u) & ~3u;
    size_t total = 40 + dst_stride * (size_t)h;
    uint8_t *dib = (uint8_t *)calloc(1, total);
    if (!dib) { free(rgba); return NULL; }

    wr_u32_le(dib + 0, 40);
    wr_u32_le(dib + 4, w);
    wr_u32_le(dib + 8, h); /* bottom-up */
    wr_u16_le(dib + 12, 1);
    wr_u16_le(dib + 14, 24);
    wr_u32_le(dib + 16, 0); /* BI_RGB */
    wr_u32_le(dib + 20, (uint32_t)(dst_stride * (size_t)h));

    for (png_uint_32 y = 0; y < h; y++) {
        const uint8_t *srow = rgba + (size_t)(h - 1 - y) * (size_t)w * 4;
        uint8_t *drow = dib + 40 + (size_t)y * dst_stride;
        for (png_uint_32 x = 0; x < w; x++) {
            uint32_t r = srow[x * 4 + 0];
            uint32_t g = srow[x * 4 + 1];
            uint32_t b = srow[x * 4 + 2];
            uint32_t a = srow[x * 4 + 3];
            if (a < 255) {
                /* Composite over white for 24-bit legacy DIB */
                r = (r * a + 255u * (255u - a) + 127u) / 255u;
                g = (g * a + 255u * (255u - a) + 127u) / 255u;
                b = (b * a + 255u * (255u - a) + 127u) / 255u;
            }
            drow[x * 3 + 0] = (uint8_t)b;
            drow[x * 3 + 1] = (uint8_t)g;
            drow[x * 3 + 2] = (uint8_t)r;
        }
    }
    free(rgba);
    *out_len = total;
    return dib;
}

static uint8_t *dib_to_bmp(const uint8_t *dib, size_t dib_len, size_t *out_len) {
    if (!dib || dib_len < 40) return NULL;
    uint32_t hdr_sz = rd_u32_le(dib + 0);
    if (hdr_sz < 40 || hdr_sz > dib_len) return NULL;
    uint16_t bpp = rd_u16_le(dib + 14);
    uint32_t comp = rd_u32_le(dib + 16);
    uint32_t clr_used = rd_u32_le(dib + 32);
    size_t extra = 0;
    if (comp == 3 && hdr_sz == 40) extra = 12;
    else if (bpp <= 8) extra = (size_t)(clr_used ? clr_used : (1u << bpp)) * 4u;
    else if (clr_used > 0 && hdr_sz == 40 && comp == 0) extra = (size_t)clr_used * 4u;

    size_t total = 14 + dib_len;
    uint8_t *bmp = (uint8_t *)malloc(total);
    if (!bmp) return NULL;
    bmp[0] = 'B'; bmp[1] = 'M';
    wr_u32_le(bmp + 2, (uint32_t)total);
    wr_u32_le(bmp + 6, 0);
    wr_u32_le(bmp + 10, (uint32_t)(14 + hdr_sz + extra));
    memcpy(bmp + 14, dib, dib_len);
    *out_len = total;
    return bmp;
}

/* ==================== Thread-Safe Queue Helpers ==================== */

static void clip_enqueue(const ClipQEvt *ev) {
    pthread_mutex_lock(&g_clip_qlock);
    int next = (g_cq_tail + 1) % CLIP_Q_CAP;
    if (next != g_cq_head) {
        g_clip_q[g_cq_tail] = *ev;
        g_cq_tail = next;
    } else {
        free(ev->fmts);
        free(ev->resp_data);
    }
    pthread_mutex_unlock(&g_clip_qlock);
    if (g_wake_fd >= 0) {
        char b = 1;
        ssize_t r = write(g_wake_fd, &b, 1);
        (void)r;
    }
}

static int clip_dequeue(ClipQEvt *out) {
    pthread_mutex_lock(&g_clip_qlock);
    if (g_cq_head == g_cq_tail) {
        pthread_mutex_unlock(&g_clip_qlock);
        return 0;
    }
    *out = g_clip_q[g_cq_head];
    g_cq_head = (g_cq_head + 1) % CLIP_Q_CAP;
    pthread_mutex_unlock(&g_clip_qlock);
    return 1;
}

/* ==================== FreeRDP cliprdr Callbacks (RDP Thread) ==================== */

static UINT cb_monitor_ready(CliprdrClientContext *clip, const CLIPRDR_MONITOR_READY *mr) {
    (void)mr;
    CLIPRDR_GENERAL_CAPABILITY_SET gcap;
    memset(&gcap, 0, sizeof(gcap));
    gcap.capabilitySetType = CB_CAPSTYPE_GENERAL;
    gcap.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
    gcap.version = CB_CAPS_VERSION_2;
    gcap.generalFlags = CB_USE_LONG_FORMAT_NAMES |
                        CB_STREAM_FILECLIP_ENABLED |
                        CB_FILECLIP_NO_FILE_PATHS |
                        CB_HUGE_FILE_SUPPORT_ENABLED;

    CLIPRDR_CAPABILITIES caps;
    memset(&caps, 0, sizeof(caps));
    caps.cCapabilitiesSets = 1;
    caps.capabilitySets = (CLIPRDR_CAPABILITY_SET *)&gcap;

    pthread_mutex_lock(&g_clip_ctx_lock);
    UINT rc = clip->ClientCapabilities ? clip->ClientCapabilities(clip, &caps) : CHANNEL_RC_OK;
    pthread_mutex_unlock(&g_clip_ctx_lock);

    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_MONITOR_READY;
    clip_enqueue(&ev);
    return rc;
}

static UINT cb_server_caps(CliprdrClientContext *clip, const CLIPRDR_CAPABILITIES *caps) {
    (void)clip; (void)caps;
    return CHANNEL_RC_OK;
}

static UINT cb_server_fmt_list(CliprdrClientContext *clip, const CLIPRDR_FORMAT_LIST *fl) {
    /* Acknowledge immediately per MS-RDPECLIP spec */
    CLIPRDR_FORMAT_LIST_RESPONSE resp;
    memset(&resp, 0, sizeof(resp));
    resp.common.msgFlags = CB_RESPONSE_OK;
    pthread_mutex_lock(&g_clip_ctx_lock);
    if (clip->ClientFormatListResponse) (void)clip->ClientFormatListResponse(clip, &resp);
    pthread_mutex_unlock(&g_clip_ctx_lock);

    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_SRV_FMT_LIST;
    if (fl && fl->numFormats > 0 && fl->formats) {
        int n = (int)(fl->numFormats < NT_CLIP_MAX_FMTS ? fl->numFormats : NT_CLIP_MAX_FMTS);
        ev.fmts = (ClipFmtItem *)calloc((size_t)n, sizeof(ClipFmtItem));
        if (ev.fmts) {
            ev.num_fmts = n;
            for (int i = 0; i < n; i++) {
                ev.fmts[i].id = fl->formats[i].formatId;
                if (fl->formats[i].formatName) {
                    snprintf(ev.fmts[i].name, sizeof(ev.fmts[i].name), "%s", fl->formats[i].formatName);
                }
            }
        }
    }
    clip_enqueue(&ev);
    return CHANNEL_RC_OK;
}

static UINT cb_server_fmt_list_resp(CliprdrClientContext *clip, const CLIPRDR_FORMAT_LIST_RESPONSE *r) {
    (void)clip;
    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_SRV_FMT_LIST_RESP;
    ev.resp_ok = (r && (r->common.msgFlags & CB_RESPONSE_OK)) ? 1 : 0;
    clip_enqueue(&ev);
    return CHANNEL_RC_OK;
}

static UINT cb_server_file_contents_req(CliprdrClientContext *clip,
                                        const CLIPRDR_FILE_CONTENTS_REQUEST *req) {
    char path[4096] = "";
    int is_dir = 0;
    uint64_t size = 0;
    pthread_mutex_lock(&g_loc_files_lock);
    int valid = req ? nt_local_files_copy_entry(&g_loc_files, req->listIndex,
                                                path, sizeof(path), &is_dir, &size) : 0;
    pthread_mutex_unlock(&g_loc_files_lock);
    return nt_clip_files_serve_entry(clip, &g_clip_ctx_lock, valid, path, is_dir, size, req);
}

static UINT cb_server_file_contents_resp(CliprdrClientContext *clip,
                                         const CLIPRDR_FILE_CONTENTS_RESPONSE *resp) {
    (void)clip;
    if (!resp) return CHANNEL_RC_OK;
    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_SRV_FILE_RESP;
    ev.stream_id = resp->streamId;
    ev.resp_ok = (resp->common.msgFlags & CB_RESPONSE_OK) ? 1 : 0;
    if (ev.resp_ok && resp->requestedData && resp->cbRequested > 0 &&
        resp->cbRequested <= NT_CLIP_MAX_BYTES) {
        ev.resp_data = (uint8_t *)malloc(resp->cbRequested);
        if (ev.resp_data) {
            memcpy(ev.resp_data, resp->requestedData, resp->cbRequested);
            ev.resp_len = resp->cbRequested;
        } else {
            ev.resp_ok = 0;
        }
    }
    clip_enqueue(&ev);
    return CHANNEL_RC_OK;
}

static UINT cb_server_data_req(CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_REQUEST *req) {
    (void)clip;
    if (!req) return CHANNEL_RC_OK;
    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_SRV_DATA_REQ;
    ev.req_fmt_id = req->requestedFormatId;
    clip_enqueue(&ev);
    return CHANNEL_RC_OK;
}

static UINT cb_server_data_resp(CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_RESPONSE *resp) {
    (void)clip;
    ClipQEvt ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = CQ_SRV_DATA_RESP;
    if (resp && (resp->common.msgFlags & CB_RESPONSE_OK) &&
        resp->requestedFormatData && resp->common.dataLen > 0 &&
        resp->common.dataLen <= NT_CLIP_MAX_BYTES) {
        ev.resp_data = (uint8_t *)malloc(resp->common.dataLen);
        if (ev.resp_data) {
            memcpy(ev.resp_data, resp->requestedFormatData, resp->common.dataLen);
            ev.resp_len = resp->common.dataLen;
            ev.resp_ok = 1;
        }
    }
    clip_enqueue(&ev);
    return CHANNEL_RC_OK;
}

/* ==================== X11 Main Thread Helpers ==================== */

static void clear_remote_cache(void) {
    for (int i = 0; i < NT_CLIP_MAX_CACHE; i++) {
        free(g_rem_cache[i].data);
        memset(&g_rem_cache[i], 0, sizeof(g_rem_cache[i]));
    }
}

static const RemoteCacheEntry *find_remote_cache(UINT32 win_fmt_id) {
    for (int i = 0; i < NT_CLIP_MAX_CACHE; i++) {
        if (g_rem_cache[i].in_use && g_rem_cache[i].win_fmt_id == win_fmt_id) {
            return &g_rem_cache[i];
        }
    }
    return NULL;
}

static void store_remote_cache(UINT32 win_fmt_id, const uint8_t *data, uint32_t len) {
    if (!data || len == 0 || len > 16u * 1024u * 1024u) return;
    int slot = -1;
    for (int i = 0; i < NT_CLIP_MAX_CACHE; i++) {
        if (g_rem_cache[i].in_use && g_rem_cache[i].win_fmt_id == win_fmt_id) { slot = i; break; }
        if (slot < 0 && !g_rem_cache[i].in_use) slot = i;
    }
    if (slot < 0) slot = 0;
    free(g_rem_cache[slot].data);
    g_rem_cache[slot].data = (uint8_t *)malloc(len);
    if (!g_rem_cache[slot].data) { g_rem_cache[slot].in_use = 0; return; }
    memcpy(g_rem_cache[slot].data, data, len);
    g_rem_cache[slot].len = len;
    g_rem_cache[slot].win_fmt_id = win_fmt_id;
    g_rem_cache[slot].in_use = 1;
}

static void send_x11_sel_notify(Window req, Atom sel, Atom target, Atom prop, Time time) {
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xselection.type      = SelectionNotify;
    ev.xselection.display   = g_dpy;
    ev.xselection.requestor = req;
    ev.xselection.selection = sel;
    ev.xselection.target    = target;
    ev.xselection.property  = prop;
    ev.xselection.time      = time;
    XSendEvent(g_dpy, req, False, 0, &ev);
    XFlush(g_dpy);
}

static void deliver_x11_payload(Window req, Atom sel, Atom target, Atom prop, Time time,
                                const uint8_t *data, size_t len) {
    if (!data) {
        send_x11_sel_notify(req, sel, target, None, time);
        return;
    }
    if (len <= NT_CLIP_INCR_CHUNK) {
        XChangeProperty(g_dpy, req, prop, target, 8, PropModeReplace, data, (int)len);
        send_x11_sel_notify(req, sel, target, prop, time);
        return;
    }
    /* Large payload (>200KB): ICCCM INCR incremental streaming */
    int slot = -1;
    for (int i = 0; i < NT_CLIP_MAX_INCR_OUT; i++) {
        if (!g_incr_out[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        /* Evict oldest */
        free(g_incr_out[0].data);
        memset(&g_incr_out[0], 0, sizeof(g_incr_out[0]));
        slot = 0;
    }
    uint8_t *copy = (uint8_t *)malloc(len);
    if (!copy) {
        send_x11_sel_notify(req, sel, target, None, time);
        return;
    }
    memcpy(copy, data, len);
    g_incr_out[slot].in_use    = 1;
    g_incr_out[slot].requestor = req;
    g_incr_out[slot].property  = prop;
    g_incr_out[slot].target    = target;
    g_incr_out[slot].data      = copy;
    g_incr_out[slot].len       = len;
    g_incr_out[slot].offset    = 0;

    XSelectInput(g_dpy, req, PropertyChangeMask);
    unsigned long sz = (unsigned long)len;
    XChangeProperty(g_dpy, req, prop, g_atom_incr, 32, PropModeReplace, (const unsigned char *)&sz, 1);
    send_x11_sel_notify(req, sel, target, prop, time);
}

static uint8_t *convert_remote_for_x11(const PendingXReq *p, const uint8_t *raw, size_t raw_len, size_t *out_len) {
    if (!raw || raw_len == 0) return NULL;
    if (p->conv == CONV_RAW) {
        uint8_t *buf = (uint8_t *)malloc(raw_len);
        if (!buf) return NULL;
        memcpy(buf, raw, raw_len);
        *out_len = raw_len;
        return buf;
    }
    if (p->conv == CONV_DIB_TO_PNG) {
        return dib_to_png(raw, raw_len, out_len);
    }
    if (p->conv == CONV_PNG_TO_BMP) {
        size_t dlen = 0;
        uint8_t *dib = png_to_dib(raw, raw_len, &dlen);
        if (!dib) return NULL;
        uint8_t *bmp = dib_to_bmp(dib, dlen, out_len);
        free(dib);
        return bmp;
    }
    if (p->conv == CONV_WINPR && g_wcb) {
        ClipboardEmpty(g_wcb);
        if (!ClipboardSetData(g_wcb, p->wcb_src, raw, (UINT32)raw_len)) return NULL;
        UINT32 dst_sz = 0;
        uint8_t *dst = (uint8_t *)ClipboardGetData(g_wcb, p->wcb_dst, &dst_sz);
        if (!dst) return NULL;
        if (p->strip_nul) {
            while (dst_sz > 0 && dst[dst_sz - 1] == 0) dst_sz--;
        }
        *out_len = dst_sz;
        return dst;
    }
    return NULL;
}

static void send_client_data_request(UINT32 win_fmt_id) {
    pthread_mutex_lock(&g_clip_ctx_lock);
    CliprdrClientContext *clip = g_clip_ctx;
    if (clip && clip->ClientFormatDataRequest) {
        CLIPRDR_FORMAT_DATA_REQUEST req;
        memset(&req, 0, sizeof(req));
        req.requestedFormatId = win_fmt_id;
        g_srv_req_inflight = 1;
        g_srv_req_fmt_id = win_fmt_id;
        (void)clip->ClientFormatDataRequest(clip, &req);
    }
    pthread_mutex_unlock(&g_clip_ctx_lock);
}

static void deliver_pending_remote_files(int ok) {
    for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
        if (!g_pending_x[i].in_use) continue;
        int conv = g_pending_x[i].conv;
        if (conv != CONV_FGDW_TO_URI && conv != CONV_FGDW_TO_GNOME) continue;
        PendingXReq p = g_pending_x[i];
        g_pending_x[i].in_use = 0;
        if (ok && g_rem_files_ready) {
            size_t out_len = 0;
            uint8_t *out = nt_remote_dl_format_uris(&g_rem_dl, conv == CONV_FGDW_TO_GNOME, &out_len);
            deliver_x11_payload(p.requestor, p.selection, p.target, p.property, p.time, out, out_len);
            free(out);
        } else {
            send_x11_sel_notify(p.requestor, p.selection, p.target, None, p.time);
        }
    }
}

static void kick_next_pending_xreq(void) {
    if (g_srv_req_inflight) return;
    for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
        if (!g_pending_x[i].in_use) continue;
        if (g_pending_x[i].conv == CONV_FGDW_TO_URI || g_pending_x[i].conv == CONV_FGDW_TO_GNOME) {
            if (g_rem_files_ready) {
                PendingXReq p = g_pending_x[i];
                g_pending_x[i].in_use = 0;
                size_t out_len = 0;
                uint8_t *out = nt_remote_dl_format_uris(&g_rem_dl, p.conv == CONV_FGDW_TO_GNOME, &out_len);
                deliver_x11_payload(p.requestor, p.selection, p.target, p.property, p.time, out, out_len);
                free(out);
                continue;
            }
            if (g_rem_dl.active) continue;
            send_client_data_request(g_pending_x[i].win_fmt_id);
            return;
        }
        const RemoteCacheEntry *ce = find_remote_cache(g_pending_x[i].win_fmt_id);
        if (ce) {
            PendingXReq p = g_pending_x[i];
            g_pending_x[i].in_use = 0;
            size_t out_len = 0;
            uint8_t *out = convert_remote_for_x11(&p, ce->data, ce->len, &out_len);
            deliver_x11_payload(p.requestor, p.selection, p.target, p.property, p.time, out, out_len);
            free(out);
            continue;
        }
        send_client_data_request(g_pending_x[i].win_fmt_id);
        return;
    }
}

static void send_client_data_response(const uint8_t *data, size_t len, int ok) {
    pthread_mutex_lock(&g_clip_ctx_lock);
    CliprdrClientContext *clip = g_clip_ctx;
    if (clip && clip->ClientFormatDataResponse) {
        CLIPRDR_FORMAT_DATA_RESPONSE resp;
        memset(&resp, 0, sizeof(resp));
        if (ok && data && len > 0) {
            resp.common.msgFlags = CB_RESPONSE_OK;
            resp.common.dataLen = (UINT32)len;
            resp.requestedFormatData = data;
        } else {
            resp.common.msgFlags = CB_RESPONSE_FAIL;
            resp.common.dataLen = 0;
            resp.requestedFormatData = NULL;
        }
        (void)clip->ClientFormatDataResponse(clip, &resp);
    }
    pthread_mutex_unlock(&g_clip_ctx_lock);
}

static void add_rem_target(Atom x_target, UINT32 win_fmt_id, int conv, UINT32 wcb_src, UINT32 wcb_dst, int strip_nul) {
    if (g_rem_count >= NT_CLIP_MAX_FMTS || !x_target) return;
    for (int i = 0; i < g_rem_count; i++) {
        if (g_rem_map[i].x_target == x_target) return;
    }
    RemoteTargetMap *m = &g_rem_map[g_rem_count++];
    m->x_target   = x_target;
    m->win_fmt_id = win_fmt_id;
    m->conv       = conv;
    m->wcb_src    = wcb_src;
    m->wcb_dst    = wcb_dst;
    m->strip_nul  = strip_nul;
}

static int is_skipped_win_custom_fmt(const char *name) {
    if (!name || !name[0]) return 1;
    /* Skip raw file-stream & internal OLE handle formats */
    if (strcasecmp(name, "PNG") == 0) return 1;
    if (strcasecmp(name, "HTML Format") == 0) return 1;
    if (strcasecmp(name, "Rich Text Format") == 0) return 1;
    if (strncasecmp(name, "FileGroupDescriptor", 19) == 0) return 1;
    if (strcasecmp(name, "FileContents") == 0) return 1;
    if (strcasecmp(name, "FileName") == 0 || strcasecmp(name, "FileNameW") == 0) return 1;
    if (strcasecmp(name, "DataObject") == 0 || strcasecmp(name, "Ole Private Data") == 0) return 1;
    if (strcasecmp(name, "Preferred DropEffect") == 0) return 1;
    return 0;
}

static void handle_srv_format_list(const ClipFmtItem *fmts, int n) {
    /* Cancel stale pending requests and clear cache */
    for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
        if (g_pending_x[i].in_use) {
            send_x11_sel_notify(g_pending_x[i].requestor, g_pending_x[i].selection,
                                g_pending_x[i].target, None, g_pending_x[i].time);
            g_pending_x[i].in_use = 0;
        }
    }
    g_srv_req_inflight = 0;
    clear_remote_cache();
    nt_remote_dl_reset(&g_rem_dl);
    g_rem_files_ready = 0;
    g_rem_count = 0;

    UINT32 id_uni = 0, id_text = 0, id_png = 0, id_dib = 0, id_dibv5 = 0, id_html = 0, id_rtf = 0, id_fgdw = 0;
    for (int i = 0; i < n; i++) {
        UINT32 id = fmts[i].id;
        const char *nm = fmts[i].name;
        if (id == WIN_CF_UNICODETEXT) id_uni = id;
        else if (id == WIN_CF_TEXT)   id_text = id;
        else if (id == WIN_CF_DIB)    id_dib = id;
        else if (id == WIN_CF_DIBV5)  id_dibv5 = id;
        else if (nm[0]) {
            if (strcasecmp(nm, "PNG") == 0 || strcasecmp(nm, "image/png") == 0) id_png = id;
            else if (strcasecmp(nm, "HTML Format") == 0) id_html = id;
            else if (strcasecmp(nm, "Rich Text Format") == 0) id_rtf = id;
            else if (strcasecmp(nm, "FileGroupDescriptorW") == 0) id_fgdw = id;
        }
    }

    /* 0. Files (Windows Explorer Ctrl+C -> Linux Dolphin Ctrl+V via MS-RDPECLIP FileContents) */
    if (id_fgdw) {
        add_rem_target(g_atom_gnome_files, id_fgdw, CONV_FGDW_TO_GNOME, 0, 0, 0);
        add_rem_target(g_atom_uri_list,    id_fgdw, CONV_FGDW_TO_URI,   0, 0, 0);
    }

    /* 1. Text */
    if (id_uni) {
        add_rem_target(g_atom_utf8,            id_uni, CONV_WINPR, g_wcb_uni, g_wcb_utf8, 1);
        add_rem_target(g_atom_text_plain_utf8, id_uni, CONV_WINPR, g_wcb_uni, g_wcb_utf8, 1);
        add_rem_target(g_atom_text_plain,      id_uni, CONV_WINPR, g_wcb_uni, g_wcb_utf8, 1);
        add_rem_target(XA_STRING,              id_uni, CONV_WINPR, g_wcb_uni, g_wcb_utf8, 1);
    } else if (id_text) {
        add_rem_target(g_atom_utf8,            id_text, CONV_WINPR, g_wcb_text, g_wcb_utf8, 1);
        add_rem_target(g_atom_text_plain_utf8, id_text, CONV_WINPR, g_wcb_text, g_wcb_utf8, 1);
        add_rem_target(g_atom_text_plain,      id_text, CONV_WINPR, g_wcb_text, g_wcb_utf8, 1);
        add_rem_target(XA_STRING,              id_text, CONV_WINPR, g_wcb_text, g_wcb_utf8, 1);
    }

    /* 2. Images (PNG + BMP) */
    if (id_png) {
        add_rem_target(g_atom_image_png, id_png, CONV_RAW, 0, 0, 0);
        add_rem_target(g_atom_image_bmp, id_png, CONV_PNG_TO_BMP, 0, 0, 0);
    } else if (id_dibv5 || id_dib) {
        UINT32 src_id = id_dib ? id_dib : id_dibv5;
        UINT32 wcb_id = id_dib ? g_wcb_dib : g_wcb_dibv5;
        add_rem_target(g_atom_image_png, src_id, CONV_DIB_TO_PNG, 0, 0, 0);
        add_rem_target(g_atom_image_bmp, src_id, CONV_WINPR, wcb_id, g_wcb_bmp, 0);
    }

    /* 3. HTML & RTF */
    if (id_html) {
        add_rem_target(g_atom_text_html, id_html, CONV_WINPR, g_wcb_html_w, g_wcb_html_l, 1);
    }
    if (id_rtf) {
        add_rem_target(g_atom_text_rtf, id_rtf, CONV_RAW, 0, 0, 0);
        add_rem_target(g_atom_app_rtf,  id_rtf, CONV_RAW, 0, 0, 0);
    }

    /* 4. Arbitrary Windows software objects (SVG, Chromium/Office/Qt/Adobe custom formats!) */
    for (int i = 0; i < n; i++) {
        if (fmts[i].name[0] && !is_skipped_win_custom_fmt(fmts[i].name)) {
            Atom a = XInternAtom(g_dpy, fmts[i].name, False);
            add_rem_target(a, fmts[i].id, CONV_RAW, 0, 0, 0);
        }
    }

    g_rem_targets_count = 0;
    g_rem_targets[g_rem_targets_count++] = g_atom_targets;
    g_rem_targets[g_rem_targets_count++] = g_atom_timestamp;
    for (int i = 0; i < g_rem_count; i++) {
        g_rem_targets[g_rem_targets_count++] = g_rem_map[i].x_target;
    }

    if (g_rem_count > 0) {
        XSetSelectionOwner(g_dpy, g_atom_clipboard, g_clip_win, CurrentTime);
        g_we_own_x11 = (XGetSelectionOwner(g_dpy, g_atom_clipboard) == g_clip_win) ? 1 : 0;
        g_owner_time = CurrentTime;
        XFlush(g_dpy);
        printf("[nt-clip] Win -> Linux clipboard synced (%d Win formats -> %d X11 targets)\n",
               n, g_rem_count);
        fflush(stdout);
    }
}

static int is_meta_x11_target(const char *name) {
    if (!name || !name[0]) return 1;
    if (strcmp(name, "TARGETS") == 0 || strcmp(name, "MULTIPLE") == 0 ||
        strcmp(name, "TIMESTAMP") == 0 || strcmp(name, "SAVE_TARGETS") == 0 ||
        strcmp(name, "DELETE") == 0 || strcmp(name, "INSERT_SELECTION") == 0 ||
        strcmp(name, "INSERT_PROPERTY") == 0 || strcmp(name, "COMPOUND_TEXT") == 0 ||
        strcmp(name, "TEXT") == 0 || strcmp(name, "STRING") == 0 ||
        strcmp(name, "UTF8_STRING") == 0 || strncmp(name, "text/plain", 10) == 0 ||
        strcmp(name, "text/html") == 0 || strcmp(name, "text/rtf") == 0 ||
        strcmp(name, "application/rtf") == 0 || strcmp(name, "image/png") == 0 ||
        strcmp(name, "image/bmp") == 0 || strcmp(name, "image/x-bmp") == 0 ||
        strcmp(name, "image/x-MS-bmp") == 0 || strcmp(name, "image/x-win-bitmap") == 0 ||
        /* Defer raw file paths until integrated with GateFS permission prompt */
        strcmp(name, "text/uri-list") == 0 ||
        strcmp(name, "x-special/gnome-copied-files") == 0 ||
        strcmp(name, "x-special/mate-copied-files") == 0 ||
        strcmp(name, "application/x-kde-cutselection") == 0) {
        return 1;
    }
    return 0;
}

static void add_loc_fmt(UINT32 win_id, const char *win_name, Atom x_src, int conv, UINT32 wcb_src, UINT32 wcb_dst) {
    if (g_loc_count >= NT_CLIP_MAX_FMTS) return;
    for (int i = 0; i < g_loc_count; i++) {
        if (win_name && win_name[0]) {
            if (strcasecmp(g_loc_map[i].win_name, win_name) == 0) return;
        } else if (g_loc_map[i].win_fmt_id == win_id && g_loc_map[i].win_name[0] == '\0') {
            return;
        }
    }
    LocalFmtMap *m = &g_loc_map[g_loc_count++];
    memset(m, 0, sizeof(*m));
    m->win_fmt_id = win_id;
    if (win_name && win_name[0]) snprintf(m->win_name, sizeof(m->win_name), "%s", win_name);
    m->x_src_target = x_src;
    m->conv         = conv;
    m->wcb_src      = wcb_src;
    m->wcb_dst      = wcb_dst;
}

static void announce_linux_formats_to_win(const Atom *atoms, int natoms) {
    if (!g_clip_ready) return;
    free(g_drop_fgdw);
    g_drop_fgdw = NULL;
    g_drop_fgdw_len = 0;
    g_pending_drop_wid = 0;
    g_loc_count = 0;

    Atom src_text = 0, src_png = 0, src_bmp = 0, src_html = 0, src_rtf = 0, src_uris = 0;
    for (int i = 0; i < natoms; i++) {
        Atom a = atoms[i];
        if (a == g_atom_uri_list) src_uris = a;
        else if (a == g_atom_gnome_files && !src_uris) src_uris = a;
        else if (a == g_atom_utf8) src_text = a;
        else if (a == g_atom_text_plain_utf8 && !src_text) src_text = a;
        else if (a == g_atom_text_plain && !src_text) src_text = a;
        else if (a == XA_STRING && !src_text) src_text = a;
        else if (a == g_atom_image_png) src_png = a;
        else if (a == g_atom_image_bmp) src_bmp = a;
        else if (a == g_atom_text_html) src_html = a;
        else if (a == g_atom_text_rtf || a == g_atom_app_rtf) src_rtf = a;
    }

    UINT32 next_custom = WIN_CF_CUSTOM_BASE;
    if (src_uris) {
        add_loc_fmt(next_custom++, "FileGroupDescriptorW", src_uris, CONV_URI_TO_FGDW, 0, 0);
    }
    if (src_text) {
        add_loc_fmt(WIN_CF_UNICODETEXT, NULL, src_text, CONV_WINPR, g_wcb_utf8, g_wcb_uni);
    }
    if (src_png) {
        add_loc_fmt(next_custom++, "PNG", src_png, CONV_RAW, 0, 0);
        add_loc_fmt(WIN_CF_DIB,    NULL,  src_png, CONV_PNG_TO_DIB, 0, 0);
    } else if (src_bmp) {
        add_loc_fmt(WIN_CF_DIB, NULL, src_bmp, CONV_WINPR, g_wcb_bmp, g_wcb_dib);
    }
    if (src_html) {
        add_loc_fmt(next_custom++, "HTML Format", src_html, CONV_WINPR, g_wcb_html_l, g_wcb_html_w);
    }
    if (src_rtf) {
        add_loc_fmt(next_custom++, "Rich Text Format", src_rtf, CONV_RAW, 0, 0);
    }

    /* Arbitrary Linux software objects (SVG, Chromium/Electron/LibreOffice/Qt custom MIME types) */
    for (int i = 0; i < natoms && g_loc_count < NT_CLIP_MAX_FMTS; i++) {
        char *nm = XGetAtomName(g_dpy, atoms[i]);
        if (!nm) continue;
        if (!is_meta_x11_target(nm)) {
            add_loc_fmt(next_custom++, nm, atoms[i], CONV_RAW, 0, 0);
        }
        XFree(nm);
    }

    if (g_loc_count == 0) return;

    CLIPRDR_FORMAT cfmts[NT_CLIP_MAX_FMTS];
    memset(cfmts, 0, sizeof(cfmts));
    for (int i = 0; i < g_loc_count; i++) {
        cfmts[i].formatId   = g_loc_map[i].win_fmt_id;
        cfmts[i].formatName = g_loc_map[i].win_name[0] ? g_loc_map[i].win_name : NULL;
    }

    CLIPRDR_FORMAT_LIST fl;
    memset(&fl, 0, sizeof(fl));
    fl.numFormats = (UINT32)g_loc_count;
    fl.formats    = cfmts;

    pthread_mutex_lock(&g_clip_ctx_lock);
    if (g_clip_ctx && g_clip_ctx->ClientFormatList) {
        (void)g_clip_ctx->ClientFormatList(g_clip_ctx, &fl);
    }
    pthread_mutex_unlock(&g_clip_ctx_lock);

    printf("[nt-clip] Linux -> Win clipboard synced (%d formats advertised)\n", g_loc_count);
    fflush(stdout);
}

static void finish_linux_to_win_payload(const uint8_t *raw, size_t raw_len) {
    g_loc_req_active = 0;
    if (!raw || raw_len == 0) {
        send_client_data_response(NULL, 0, 0);
        return;
    }
    const LocalFmtMap *m = &g_loc_req_fmt;
    if (m->conv == CONV_URI_TO_FGDW) {
        NtLocalFileList new_list;
        uint8_t *fgdw = NULL;
        size_t fgdw_len = 0;
        if (!nt_local_files_build_from_uris(raw, raw_len, &new_list, &fgdw, &fgdw_len)) {
            send_client_data_response(NULL, 0, 0);
            return;
        }
        pthread_mutex_lock(&g_loc_files_lock);
        nt_local_files_free(&g_loc_files);
        g_loc_files = new_list;
        pthread_mutex_unlock(&g_loc_files_lock);
        printf("[nt-clip] Linux -> Win file list ready (%zu entries)\n", new_list.count);
        fflush(stdout);
        send_client_data_response(fgdw, fgdw_len, 1);
        free(fgdw);
        return;
    }
    if (m->conv == CONV_RAW) {
        send_client_data_response(raw, raw_len, 1);
        return;
    }
    if (m->conv == CONV_PNG_TO_DIB) {
        size_t dlen = 0;
        uint8_t *dib = png_to_dib(raw, raw_len, &dlen);
        send_client_data_response(dib, dlen, dib != NULL);
        free(dib);
        return;
    }
    if (m->conv == CONV_WINPR && g_wcb) {
        ClipboardEmpty(g_wcb);
        if (!ClipboardSetData(g_wcb, m->wcb_src, raw, (UINT32)raw_len)) {
            send_client_data_response(NULL, 0, 0);
            return;
        }
        UINT32 dst_sz = 0;
        uint8_t *dst = (uint8_t *)ClipboardGetData(g_wcb, m->wcb_dst, &dst_sz);
        send_client_data_response(dst, dst_sz, dst != NULL && dst_sz > 0);
        free(dst);
        return;
    }
    send_client_data_response(NULL, 0, 0);
}

static void request_linux_targets(void) {
    if (!g_dpy || !g_clip_win || !g_clip_ready) return;
    Window owner = XGetSelectionOwner(g_dpy, g_atom_clipboard);
    if (owner == None || owner == g_clip_win) return;
    XConvertSelection(g_dpy, g_atom_clipboard, g_atom_targets, g_atom_prop, g_clip_win, CurrentTime);
    XFlush(g_dpy);
}

/* ==================== Public API ==================== */

void nt_clip_init(Display *dpy, Window root, int wake_write_fd) {
    g_dpy     = dpy;
    g_root    = root;
    g_wake_fd = wake_write_fd;

    g_clip_win = XCreateSimpleWindow(g_dpy, g_root, -10, -10, 1, 1, 0, 0, 0);
    XSelectInput(g_dpy, g_clip_win, PropertyChangeMask);

    g_atom_clipboard       = XInternAtom(g_dpy, "CLIPBOARD", False);
    g_atom_targets         = XInternAtom(g_dpy, "TARGETS", False);
    g_atom_timestamp       = XInternAtom(g_dpy, "TIMESTAMP", False);
    g_atom_incr            = XInternAtom(g_dpy, "INCR", False);
    g_atom_prop            = XInternAtom(g_dpy, "NT_SEAMLESS_CLIP_PROP", False);
    g_atom_utf8            = XInternAtom(g_dpy, "UTF8_STRING", False);
    g_atom_text_plain_utf8 = XInternAtom(g_dpy, "text/plain;charset=utf-8", False);
    g_atom_text_plain      = XInternAtom(g_dpy, "text/plain", False);
    g_atom_text_html       = XInternAtom(g_dpy, "text/html", False);
    g_atom_text_rtf        = XInternAtom(g_dpy, "text/rtf", False);
    g_atom_app_rtf         = XInternAtom(g_dpy, "application/rtf", False);
    g_atom_image_png       = XInternAtom(g_dpy, "image/png", False);
    g_atom_image_bmp       = XInternAtom(g_dpy, "image/bmp", False);
    g_atom_uri_list        = XInternAtom(g_dpy, "text/uri-list", False);
    g_atom_gnome_files     = XInternAtom(g_dpy, "x-special/gnome-copied-files", False);
    nt_remote_dl_init(&g_rem_dl);

    int err_base = 0;
    if (XFixesQueryExtension(g_dpy, &g_xfixes_evt_base, &err_base)) {
        g_has_xfixes = 1;
        XFixesSelectSelectionInput(g_dpy, g_clip_win, g_atom_clipboard,
                                   XFixesSetSelectionOwnerNotifyMask);
    }

    g_wcb = ClipboardCreate();
    if (g_wcb) {
        g_wcb_utf8   = ClipboardGetFormatId(g_wcb, "UTF8_STRING");
        g_wcb_uni    = ClipboardGetFormatId(g_wcb, "CF_UNICODETEXT");
        g_wcb_text   = ClipboardGetFormatId(g_wcb, "CF_TEXT");
        g_wcb_html_l = ClipboardGetFormatId(g_wcb, "text/html");
        g_wcb_html_w = ClipboardGetFormatId(g_wcb, "HTML Format");
        g_wcb_dib    = ClipboardGetFormatId(g_wcb, "CF_DIB");
        g_wcb_dibv5  = ClipboardGetFormatId(g_wcb, "CF_DIBV5");
        g_wcb_bmp    = ClipboardGetFormatId(g_wcb, "image/bmp");
    }
}

void nt_clip_cleanup(void) {
    clear_remote_cache();
    nt_remote_dl_reset(&g_rem_dl);
    g_rem_files_ready = 0;
    free(g_drop_fgdw);
    g_drop_fgdw = NULL;
    g_drop_fgdw_len = 0;
    g_pending_drop_wid = 0;
    pthread_mutex_lock(&g_loc_files_lock);
    nt_local_files_free(&g_loc_files);
    pthread_mutex_unlock(&g_loc_files_lock);
    for (int i = 0; i < NT_CLIP_MAX_INCR_OUT; i++) {
        free(g_incr_out[i].data);
        memset(&g_incr_out[i], 0, sizeof(g_incr_out[i]));
    }
    free(g_loc_incr_buf);
    g_loc_incr_buf = NULL;
    g_loc_incr_len = g_loc_incr_cap = 0;
    ClipQEvt ev;
    while (clip_dequeue(&ev)) {
        free(ev.fmts);
        free(ev.resp_data);
    }
    if (g_wcb) { ClipboardDestroy(g_wcb); g_wcb = NULL; }
    if (g_dpy && g_clip_win) { XDestroyWindow(g_dpy, g_clip_win); g_clip_win = 0; }
}

void nt_clip_attach(CliprdrClientContext *clip) {
    if (!clip) return;
    pthread_mutex_lock(&g_clip_ctx_lock);
    g_clip_ctx = clip;
    clip->MonitorReady             = cb_monitor_ready;
    clip->ServerCapabilities       = cb_server_caps;
    clip->ServerFormatList         = cb_server_fmt_list;
    clip->ServerFormatListResponse = cb_server_fmt_list_resp;
    clip->ServerFormatDataRequest     = cb_server_data_req;
    clip->ServerFormatDataResponse    = cb_server_data_resp;
    clip->ServerFileContentsRequest   = cb_server_file_contents_req;
    clip->ServerFileContentsResponse  = cb_server_file_contents_resp;
    pthread_mutex_unlock(&g_clip_ctx_lock);
    printf("[nt-clip] CLIPRDR virtual channel attached (XFixes=%d, wClipboard+libpng16+FileTransfer)\n", g_has_xfixes);
    fflush(stdout);
}

void nt_clip_detach(void) {
    pthread_mutex_lock(&g_clip_ctx_lock);
    g_clip_ctx = NULL;
    pthread_mutex_unlock(&g_clip_ctx_lock);
    g_clip_ready = 0;
}

void nt_clip_set_drop_paste_cb(NtClipDropPasteCb cb) {
    g_drop_paste_cb = cb;
}

int nt_clip_drop_local_uris(const uint8_t *uri_data, size_t uri_len, uint32_t target_wid) {
    if (!g_clip_ready || !uri_data || uri_len == 0 || target_wid == 0) return 0;

    NtLocalFileList new_list;
    uint8_t *fgdw = NULL;
    size_t fgdw_len = 0;
    if (!nt_local_files_build_from_uris(uri_data, uri_len, &new_list, &fgdw, &fgdw_len)) {
        return 0;
    }

    pthread_mutex_lock(&g_loc_files_lock);
    nt_local_files_free(&g_loc_files);
    g_loc_files = new_list;
    pthread_mutex_unlock(&g_loc_files_lock);

    free(g_drop_fgdw);
    g_drop_fgdw = fgdw;
    g_drop_fgdw_len = fgdw_len;
    g_pending_drop_wid = target_wid;

    g_loc_count = 0;
    add_loc_fmt(WIN_CF_CUSTOM_BASE, "FileGroupDescriptorW", None, CONV_DROP_FGDW, 0, 0);

    CLIPRDR_FORMAT cfmt;
    memset(&cfmt, 0, sizeof(cfmt));
    cfmt.formatId   = g_loc_map[0].win_fmt_id;
    cfmt.formatName = g_loc_map[0].win_name;

    CLIPRDR_FORMAT_LIST fl;
    memset(&fl, 0, sizeof(fl));
    fl.numFormats = 1;
    fl.formats    = &cfmt;

    int sent = 0;
    pthread_mutex_lock(&g_clip_ctx_lock);
    if (g_clip_ctx && g_clip_ctx->ClientFormatList) {
        sent = (g_clip_ctx->ClientFormatList(g_clip_ctx, &fl) == CHANNEL_RC_OK) ? 1 : 0;
    }
    pthread_mutex_unlock(&g_clip_ctx_lock);

    if (!sent) {
        g_pending_drop_wid = 0;
        return 0;
    }
    printf("[nt-clip] XDND drop staged %zu file(s) -> Windows wid=0x%x\n", new_list.count, target_wid);
    fflush(stdout);
    return 1;
}

void nt_clip_process_queue(void) {
    ClipQEvt ev;
    while (clip_dequeue(&ev)) {
        switch (ev.type) {
            case CQ_MONITOR_READY:
                g_clip_ready = 1;
                request_linux_targets();
                break;

            case CQ_SRV_FMT_LIST:
                handle_srv_format_list(ev.fmts, ev.num_fmts);
                free(ev.fmts);
                break;

            case CQ_SRV_DATA_REQ: {
                int found = -1;
                for (int i = 0; i < g_loc_count; i++) {
                    if (g_loc_map[i].win_fmt_id == ev.req_fmt_id) { found = i; break; }
                }
                if (found < 0 || !g_dpy || !g_clip_win) {
                    send_client_data_response(NULL, 0, 0);
                    break;
                }
                if (g_loc_map[found].conv == CONV_DROP_FGDW) {
                    send_client_data_response(g_drop_fgdw, g_drop_fgdw_len,
                                              g_drop_fgdw != NULL && g_drop_fgdw_len > 0);
                    break;
                }
                /* Reset any unfinished INCR receive */
                g_loc_incr_active = 0;
                g_loc_incr_len = 0;
                g_loc_req_active = 1;
                g_loc_req_fmt = g_loc_map[found];
                XDeleteProperty(g_dpy, g_clip_win, g_atom_prop);
                XConvertSelection(g_dpy, g_atom_clipboard, g_loc_req_fmt.x_src_target,
                                  g_atom_prop, g_clip_win, CurrentTime);
                XFlush(g_dpy);
                break;
            }

            case CQ_SRV_DATA_RESP: {
                UINT32 fid = g_srv_req_fmt_id;
                g_srv_req_inflight = 0;
                int is_file_list_resp = 0;
                for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
                    if (g_pending_x[i].in_use && g_pending_x[i].win_fmt_id == fid &&
                        (g_pending_x[i].conv == CONV_FGDW_TO_URI ||
                         g_pending_x[i].conv == CONV_FGDW_TO_GNOME)) {
                        is_file_list_resp = 1;
                        break;
                    }
                }
                if (is_file_list_resp) {
                    if (ev.resp_ok && ev.resp_data && ev.resp_len > 0) {
                        int st = nt_remote_dl_start(&g_rem_dl, g_clip_ctx, &g_clip_ctx_lock,
                                                    ev.resp_data, ev.resp_len);
                        if (st == 2) {
                            g_rem_files_ready = 1;
                            deliver_pending_remote_files(1);
                        } else if (st == 0) {
                            deliver_pending_remote_files(0);
                        }
                    } else {
                        deliver_pending_remote_files(0);
                    }
                    free(ev.resp_data);
                    kick_next_pending_xreq();
                    break;
                }
                if (ev.resp_ok && ev.resp_data && ev.resp_len > 0) {
                    store_remote_cache(fid, ev.resp_data, ev.resp_len);
                }
                for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
                    if (!g_pending_x[i].in_use || g_pending_x[i].win_fmt_id != fid) continue;
                    PendingXReq p = g_pending_x[i];
                    g_pending_x[i].in_use = 0;
                    if (ev.resp_ok && ev.resp_data && ev.resp_len > 0) {
                        size_t out_len = 0;
                        uint8_t *out = convert_remote_for_x11(&p, ev.resp_data, ev.resp_len, &out_len);
                        deliver_x11_payload(p.requestor, p.selection, p.target, p.property, p.time, out, out_len);
                        free(out);
                    } else {
                        send_x11_sel_notify(p.requestor, p.selection, p.target, None, p.time);
                    }
                }
                free(ev.resp_data);
                kick_next_pending_xreq();
                break;
            }

            case CQ_SRV_FILE_RESP: {
                int st = nt_remote_dl_on_response(&g_rem_dl, g_clip_ctx, &g_clip_ctx_lock,
                                                  ev.stream_id, ev.resp_ok, ev.resp_data, ev.resp_len);
                free(ev.resp_data);
                if (st == 2) {
                    g_rem_files_ready = 1;
                    printf("[nt-clip] Win -> Linux downloaded %d file(s) to %s\n",
                           g_rem_dl.count, g_rem_dl.stage_dir);
                    fflush(stdout);
                    deliver_pending_remote_files(1);
                    kick_next_pending_xreq();
                } else if (st < 0) {
                    deliver_pending_remote_files(0);
                    kick_next_pending_xreq();
                }
                break;
            }

            case CQ_SRV_FMT_LIST_RESP: {
                if (g_pending_drop_wid != 0) {
                    uint32_t wid = g_pending_drop_wid;
                    g_pending_drop_wid = 0;
                    if (ev.resp_ok && g_drop_paste_cb) {
                        g_drop_paste_cb(wid);
                    }
                }
                break;
            }
        }
    }
}

int nt_clip_handle_x11_event(const XEvent *ev) {
    if (!g_dpy || !g_clip_win) return 0;

    /* 1. XFixes: another Linux app took CLIPBOARD ownership */
    if (g_has_xfixes && ev->type == g_xfixes_evt_base + XFixesSelectionNotify) {
        const XFixesSelectionNotifyEvent *sev = (const XFixesSelectionNotifyEvent *)ev;
        if (sev->selection == g_atom_clipboard) {
            if (sev->owner != None && sev->owner != g_clip_win) {
                g_we_own_x11 = 0;
                request_linux_targets();
            }
            return 1;
        }
        return 0;
    }

    /* 2. SelectionClear on our owner window */
    if (ev->type == SelectionClear && ev->xselectionclear.window == g_clip_win) {
        g_we_own_x11 = 0;
        return 1;
    }

    /* 3. SelectionRequest: a Linux app wants to paste from Windows */
    if (ev->type == SelectionRequest && ev->xselectionrequest.owner == g_clip_win) {
        const XSelectionRequestEvent *sr = &ev->xselectionrequest;
        Atom prop = sr->property ? sr->property : sr->target;
        if (sr->selection != g_atom_clipboard) {
            send_x11_sel_notify(sr->requestor, sr->selection, sr->target, None, sr->time);
            return 1;
        }
        if (sr->target == g_atom_targets) {
            XChangeProperty(g_dpy, sr->requestor, prop, XA_ATOM, 32, PropModeReplace,
                            (const unsigned char *)g_rem_targets, g_rem_targets_count);
            send_x11_sel_notify(sr->requestor, sr->selection, sr->target, prop, sr->time);
            return 1;
        }
        if (sr->target == g_atom_timestamp) {
            XChangeProperty(g_dpy, sr->requestor, prop, XA_INTEGER, 32, PropModeReplace,
                            (const unsigned char *)&g_owner_time, 1);
            send_x11_sel_notify(sr->requestor, sr->selection, sr->target, prop, sr->time);
            return 1;
        }

        const RemoteTargetMap *m = NULL;
        for (int i = 0; i < g_rem_count; i++) {
            if (g_rem_map[i].x_target == sr->target) { m = &g_rem_map[i]; break; }
        }
        if (!m) {
            send_x11_sel_notify(sr->requestor, sr->selection, sr->target, None, sr->time);
            return 1;
        }

        /* Fast path: files already downloaded for this Windows clipboard generation */
        if ((m->conv == CONV_FGDW_TO_URI || m->conv == CONV_FGDW_TO_GNOME) && g_rem_files_ready) {
            size_t out_len = 0;
            uint8_t *out = nt_remote_dl_format_uris(&g_rem_dl, m->conv == CONV_FGDW_TO_GNOME, &out_len);
            deliver_x11_payload(sr->requestor, sr->selection, sr->target, prop, sr->time, out, out_len);
            free(out);
            return 1;
        }

        /* Fast path: already cached for this Windows clipboard generation */
        const RemoteCacheEntry *ce = find_remote_cache(m->win_fmt_id);
        if (ce) {
            PendingXReq p;
            memset(&p, 0, sizeof(p));
            p.conv = m->conv; p.wcb_src = m->wcb_src; p.wcb_dst = m->wcb_dst; p.strip_nul = m->strip_nul;
            size_t out_len = 0;
            uint8_t *out = convert_remote_for_x11(&p, ce->data, ce->len, &out_len);
            deliver_x11_payload(sr->requestor, sr->selection, sr->target, prop, sr->time, out, out_len);
            free(out);
            return 1;
        }

        /* Queue async request to Windows */
        int slot = -1;
        for (int i = 0; i < NT_CLIP_MAX_PENDING; i++) {
            if (!g_pending_x[i].in_use) { slot = i; break; }
        }
        if (slot < 0) {
            send_x11_sel_notify(sr->requestor, sr->selection, sr->target, None, sr->time);
            return 1;
        }
        PendingXReq *p = &g_pending_x[slot];
        p->in_use     = 1;
        p->requestor  = sr->requestor;
        p->selection  = sr->selection;
        p->target     = sr->target;
        p->property   = prop;
        p->time       = sr->time;
        p->win_fmt_id = m->win_fmt_id;
        p->conv       = m->conv;
        p->wcb_src    = m->wcb_src;
        p->wcb_dst    = m->wcb_dst;
        p->strip_nul  = m->strip_nul;
        kick_next_pending_xreq();
        return 1;
    }

    /* 4. SelectionNotify on our clip_win: Linux owner replied to TARGETS or data request */
    if (ev->type == SelectionNotify && ev->xselection.requestor == g_clip_win) {
        const XSelectionEvent *se = &ev->xselection;
        if (se->property == None) {
            if (g_loc_req_active && se->target != g_atom_targets) {
                finish_linux_to_win_payload(NULL, 0);
            }
            return 1;
        }

        Atom actual_type = None;
        int actual_fmt = 0;
        unsigned long nitems = 0, bytes_after = 0;
        unsigned char *prop_data = NULL;
        if (XGetWindowProperty(g_dpy, g_clip_win, se->property, 0, (long)(NT_CLIP_MAX_BYTES / 4),
                               True, AnyPropertyType, &actual_type, &actual_fmt,
                               &nitems, &bytes_after, &prop_data) != Success) {
            if (g_loc_req_active && se->target != g_atom_targets) finish_linux_to_win_payload(NULL, 0);
            return 1;
        }

        if (se->target == g_atom_targets) {
            if (actual_type == XA_ATOM && actual_fmt == 32 && prop_data && nitems > 0) {
                announce_linux_formats_to_win((const Atom *)prop_data, (int)nitems);
            }
            if (prop_data) XFree(prop_data);
            return 1;
        }

        if (!g_loc_req_active) {
            if (prop_data) XFree(prop_data);
            return 1;
        }

        if (actual_type == g_atom_incr) {
            /* Begin ICCCM INCR receive (property was already deleted by XGetWindowProperty(..., True)) */
            g_loc_incr_active = 1;
            g_loc_incr_len = 0;
            if (prop_data) XFree(prop_data);
            XFlush(g_dpy);
            return 1;
        }

        size_t nbytes = (size_t)nitems * (size_t)(actual_fmt / 8);
        finish_linux_to_win_payload(prop_data, nbytes);
        if (prop_data) XFree(prop_data);
        return 1;
    }

    /* 5. PropertyNotify: handle INCR incoming chunks on g_clip_win & INCR outgoing chunks on requestors */
    if (ev->type == PropertyNotify) {
        const XPropertyEvent *pe = &ev->xproperty;
        if (pe->window == g_clip_win && pe->atom == g_atom_prop &&
            pe->state == PropertyNewValue && g_loc_incr_active && g_loc_req_active) {
            Atom actual_type = None;
            int actual_fmt = 0;
            unsigned long nitems = 0, bytes_after = 0;
            unsigned char *chunk = NULL;
            if (XGetWindowProperty(g_dpy, g_clip_win, g_atom_prop, 0, (long)(NT_CLIP_MAX_BYTES / 4),
                                   True, AnyPropertyType, &actual_type, &actual_fmt,
                                   &nitems, &bytes_after, &chunk) == Success) {
                size_t nb = (size_t)nitems * (size_t)(actual_fmt / 8);
                if (nb == 0) {
                    /* End of INCR stream */
                    g_loc_incr_active = 0;
                    finish_linux_to_win_payload(g_loc_incr_buf, g_loc_incr_len);
                    g_loc_incr_len = 0;
                } else if (g_loc_incr_len + nb <= NT_CLIP_MAX_BYTES) {
                    if (g_loc_incr_len + nb > g_loc_incr_cap) {
                        size_t nc = g_loc_incr_cap ? g_loc_incr_cap * 2 : 262144;
                        while (nc < g_loc_incr_len + nb) nc *= 2;
                        uint8_t *nbuf = (uint8_t *)realloc(g_loc_incr_buf, nc);
                        if (nbuf) { g_loc_incr_buf = nbuf; g_loc_incr_cap = nc; }
                    }
                    if (g_loc_incr_len + nb <= g_loc_incr_cap) {
                        memcpy(g_loc_incr_buf + g_loc_incr_len, chunk, nb);
                        g_loc_incr_len += nb;
                    }
                }
                if (chunk) XFree(chunk);
                XFlush(g_dpy);
            }
            return 1;
        }
        if (pe->state == PropertyDelete) {
            for (int i = 0; i < NT_CLIP_MAX_INCR_OUT; i++) {
                IncrOutStream *s = &g_incr_out[i];
                if (!s->in_use || s->requestor != pe->window || s->property != pe->atom) continue;
                size_t rem = s->len - s->offset;
                if (rem > 0) {
                    size_t n = rem < NT_CLIP_INCR_CHUNK ? rem : NT_CLIP_INCR_CHUNK;
                    XChangeProperty(g_dpy, s->requestor, s->property, s->target, 8,
                                    PropModeReplace, s->data + s->offset, (int)n);
                    s->offset += n;
                } else {
                    XChangeProperty(g_dpy, s->requestor, s->property, s->target, 8,
                                    PropModeReplace, NULL, 0);
                    free(s->data);
                    memset(s, 0, sizeof(*s));
                }
                XFlush(g_dpy);
                return 1;
            }
        }
    }

    return 0;
}
