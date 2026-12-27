#ifndef NT_VK_PROTOCOL_H
#define NT_VK_PROTOCOL_H

#include <stdint.h>

/* NT-Seamless Vulkan 1.3 Command Stream Remoting Protocol (Windows ICD <-> Linux RTX/Iris Executor)
 *
 * Transport: AF_VSOCK (CID 2 = Host, port 5560) with automatic TCP (192.168.122.1:5560) fallback.
 * Command Buffers: ALL ~85 vkCmd* calls record locally in guest RAM and flush in ONE packet on vkEndCommandBuffer!
 * Host-visible memory: Windows VirtualAlloc(MEM_WRITE_WATCH) tracks dirty 4KB pages in hardware and uploads
 * ONLY modified pages in ONE batched NTVK_OP_MEM_UPLOAD_MULTI packet per submit!
 * WSI: vkCreateWin32SurfaceKHR -> zero-copy Linux X11 child window inside nt-rail-client.
 */

#define NT_VK_PORT             5560u
#define NT_VK_TCP_HOST         "192.168.122.1"
#define NT_VK_PROTO_MAGIC      0x4E54564Bu /* "NTVK" */
#define NT_VK_PROTO_VERSION    3u

/* Shared Linux-local HWND -> X11 Window map published by nt-rail-client, read by nt-vk-host */
#define NT_XWIN_MAP_PATH       "/dev/shm/nt-rail-xwins"
#define NT_XWIN_MAP_MAGIC      0x4E545857u /* "NTXW" */
#define NT_XWIN_MAP_MAX        128u

typedef struct {
    uint32_t hwnd;
    uint32_t xwin;   /* X11 Window ID (32-bit XID) */
    int32_t  x11_w;
    int32_t  x11_h;
} NtRailXwinEntry;

typedef struct {
    volatile uint32_t magic;
    volatile uint32_t seq;
    volatile uint32_t count;
    volatile uint32_t reserved;
    NtRailXwinEntry   entries[NT_XWIN_MAP_MAX];
} NtRailXwinMap;

/* RPC frame header */
#define NTVK_FLAG_NO_REPLY     0x80000000u /* Pipelined one-way async command on FIFO stream */

typedef struct {
    uint32_t op;
    uint32_t len;
    uint64_t req_id; /* 0 for NTVK_FLAG_NO_REPLY; monotonic >=1 for multiplexed sync RPCs */
} NtVkHdr;

/* Core manual lifecycle / memory / WSI opcodes (< 200).
 * Auto-generated Vulkan 1.0-1.3 + extension opcodes live in gpu/gen/vk_rpc_ops.h (>= 200). */
enum NtVkOp {
    NTVK_OP_HELLO                    = 1,
    /* Instance & Physical Device */
    NTVK_OP_CREATE_INSTANCE          = 10,
    NTVK_OP_DESTROY_INSTANCE         = 11,
    NTVK_OP_ENUM_PHYS_DEVS           = 12,
    NTVK_OP_ENUM_DEV_EXTS            = 17,
    /* Device & Queue */
    NTVK_OP_CREATE_DEVICE            = 20,
    NTVK_OP_DESTROY_DEVICE           = 21,
    NTVK_OP_GET_DEVICE_QUEUE         = 22,
    NTVK_OP_GET_DEVICE_QUEUE2        = 23,
    NTVK_OP_QUEUE_SUBMIT             = 25,
    NTVK_OP_QUEUE_SUBMIT2            = 26,
    /* Memory & Write-Watch Dirty-Page Sync */
    NTVK_OP_ALLOC_MEMORY             = 30,
    NTVK_OP_FREE_MEMORY              = 31,
    NTVK_OP_MEM_UPLOAD_MULTI         = 32, /* Batched dirty 4KB runs -> persistent host mmap */
    NTVK_OP_MEM_DOWNLOAD             = 33, /* Host VkDeviceMemory -> Guest shadow */
    /* Variable-size Data Queries */
    NTVK_OP_GET_PIPELINE_CACHE_DATA  = 48,
    NTVK_OP_GET_QUERY_POOL_RESULTS   = 49,
    /* Command Buffer Lifecycle & Batched Stream */
    NTVK_OP_ALLOC_CMD_BUFS           = 62,
    NTVK_OP_FREE_CMD_BUFS            = 63,
    NTVK_OP_RECORD_CMD_BUF           = 64,
    /* WSI (Win32 Surface -> Linux X11 Child Surface on RTX/Iris GPU!) */
    NTVK_OP_CREATE_SURFACE           = 80,
    NTVK_OP_DESTROY_SURFACE          = 81,
    NTVK_OP_GET_SURF_CAPS            = 83,
    NTVK_OP_GET_SURF_CAPS2           = 84,
    NTVK_OP_CREATE_SWAPCHAIN         = 86,
    NTVK_OP_DESTROY_SWAPCHAIN        = 87,
    NTVK_OP_GET_SWAPCHAIN_IMAGES     = 88,
    NTVK_OP_ACQUIRE_NEXT_IMAGE       = 89,
    NTVK_OP_ACQUIRE_NEXT_IMAGE2      = 90,
    NTVK_OP_QUEUE_PRESENT            = 91
};

#endif
