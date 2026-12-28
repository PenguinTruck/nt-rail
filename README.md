# nt-rail

Seamless Linux X11 window compositor and FreeRDP 3 RAIL client for projecting individual Windows applications directly onto a Linux desktop.

## Features

- **Zero-copy IVSHMEM presentation**: Reads per-window WGC BGRA32 frames directly from shared memory published by [`nt-shm-agent`](https://github.com/PenguinTruck/nt-shm-agent) with full premultiplied ARGB32 alpha (Windows 11 rounded corners and `PopupHost` drop shadows).
- **In-memory Porter-Duff `SRC_OVER` overlay compositing**: Owned `WS_POPUP | WS_EX_LAYERED` chrome overlays (such as Windows Media Player floating controls) are alpha-blended onto their owner window with zero drag lag and proper Z-order.
- **Single-Master Host WM sync**: Atomic geometry generation counters, Host WM `_NET_CLIENT_LIST_STACKING` Z-order sync, deferred first-frame mapping (`pending_map`, no logon-screen flash), and per-app taskbar icon separation (pure standard `WM_CLASS` + `_NET_WM_ICON`, delegating DE-specific `.desktop` / KDE / GTK hints to [`penguin-providers`](https://github.com/PenguinTruck/penguin-providers)).
- **Bidirectional clipboard & XDND v5 drag-and-drop**: Text, lossless PNG/DIB images, HTML/RTF, custom MIME types, multi-GB streaming `MS-RDPECLIP` file copy-paste (`FileGroupDescriptorW` + `FileContents`), and Linux-to-Windows `XdndAware=5` file drag-and-drop.
- **3-mode selectable cursor parking** (`--cursor-park monitor|window|none`): Static `200x200` off-display virtual parking monitor (default, anti-cheat safe), lazy `1x1` catcher window, or disabled.
- **Native XIM <-> TSF IME bridge**, 3D pointer lock (`XInput2` raw relative motion), and per-window Vulkan child surface mapping for [`penguin-vgpu`](https://github.com/PenguinTruck/penguin-vgpu).

## Build and test

Requires `gcc`, `pkg-config`, FreeRDP 3 (`freerdp3`, `freerdp-client3`, `winpr3`), `libpng`, `libxfixes`, `libxi`, `libx11`, `libxext`, `libxrandr`, and `libxcursor`.

```bash
make
make test
```

## Usage

```bash
./nt-rail-client --host 192.168.122.40 --user dev --pass dev \
  --app 'C:\Windows\explorer.exe' --shm /dev/shm/nt-dev1-ivshmem \
  --cursor-park monitor
```

## License

MIT, see [LICENSE](LICENSE).
