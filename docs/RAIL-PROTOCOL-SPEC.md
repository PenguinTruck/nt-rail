# MS-RDPERP (RAIL) 控制面 + 零拷貝畫面面 協定設計規格

本文件整理微軟 **[MS-RDPERP]**（Remote Applications Integrated Locally / RAIL）協定中實現「跨世代 Windows（Win7 / Win10 / Win11 / Win12）完美視窗管理」所需的關鍵 PDU 與狀態機，以及如何將其與我們的 `WGC + ivshmem` 零拷貝畫面層結合。

---

## 1. 為什麼 MS-RDPERP 能根治雙 WM（DWM vs KWin）打架

MS-RDPERP 將視窗管理拆為兩個官方通道，由 `win32kfull.sys` + `dwm.exe` 在核心層主動協調：

### A. Windowing Alternate Secondary Drawing Orders（Server → Client）
每筆視窗事件都直接攜帶 Windows 端真實 **`windowId`（即 `HWND`）**，可直接作為共享記憶體畫面槽位的 Key：

| 欄位 / Order | 作用 | 對應 Linux X11 行為 |
|---|---|---|
| `WINDOW_ORDER_STATE_NEW / UPDATE / DELETED` | 視窗建立、屬性變更、銷毀 | 建立／更新／銷毀對應 X11 `Window` |
| `ownerWindowId` | 精準指定彈出選單／對話框母視窗 | `WM_TRANSIENT_FOR` / `override_redirect` 並維持正確堆疊 |
| `style` / `extendedStyle` | `WS_POPUP`、`WS_EX_TOOLWINDOW`、可縮放屬性 | 決定視窗類型（`_NET_WM_WINDOW_TYPE_*`） |
| `showState` (`HIDE` / `MINIMIZED` / `MAXIMIZED` / `NORMAL`) | 視窗顯示狀態同步 | `XIconifyWindow` / `_NET_WM_STATE_MAXIMIZED_{HORZ,VERT}` |
| `windowOffsetX/Y`, `windowWidth/Height`, `visibleOffsetX/Y` | 精準區分 Win11 7px 透明陰影框與真實可見像素 | 無需猜測 `DWMWA_EXTENDED_FRAME_BOUNDS` |
| `visibilityRects[]` (`WINDOW_ORDER_FIELD_VISIBILITY`) | 視窗可見裁切區與圓角／異形形狀 | 可選套用 `XShape` 或 ARGB 合成 |
| `titleInfo` | UTF-16 視窗標題 | `_NET_WM_NAME` (`UTF8_STRING`) |
| `WINDOW_ORDER_ICON` / `CACHED_ICON` | 原生應用程式 32-bit ARGB 圖示 | `_NET_WM_ICON`（KDE 工作列顯示原生圖示） |
| `WINDOW_ORDER_FIELD_NOTIFY_VERSION` | 系統托盤圖示（System Tray） | 透過 StatusNotifierItem (SNI) 轉給 KDE 系統匣 |

### B. `rail` Static Virtual Channel（雙向狀態機 `TS_RAIL_ORDER_*`）

| PDU (`orderType`) | 方向 | 解決的具體問題 |
|---|---|---|
| `TS_RAIL_ORDER_HANDSHAKE` (`0x0005`) / `CLIENTSTATUS` (`0x0003`) | 雙向 | 宣告 `ALLOWLOCALMOVESIZE (0x01)`、`ZORDER_SYNC (0x04)`、`WINDOW_RESIZE_MARGIN_SUPPORTED (0x08)`、`HIGH_DPI_ICONS_SUPPORTED (0x10)` |
| `TS_RAIL_ORDER_SYSPARAM` (`0x0001`) | Client → Server | 傳送 **`SPI_SET_WORK_AREA`** = Linux KDE `_NET_WORKAREA`（扣掉 KDE 工作列），從此 Windows 內最大化永遠貼齊 KDE 工作列、零黑邊 |
| `TS_RAIL_ORDER_MINMAXINFO` (`0x000A`) | Server → Client | 傳送 `MinTrackWidth/Height`、`MaxTrackWidth/Height` → 直接寫入 X11 `WM_NORMAL_HINTS`，防止 KWin 拉出 Windows 不接受的尺寸 |
| `TS_RAIL_ORDER_LOCALMOVESIZE` (`0x0009`) | Server → Client | **拖曳終極解法**：Windows `win32k` 偵測到開始拖曳／縮放時，暫停內部拖移並送出 `(WindowId, IsStart=1, MoveSizeType)`，Linux 立即交給 KWin `_NET_WM_MOVERESIZE`（絕不誤搶 `─`/`□`/`×` 或 XAML 分頁） |
| `TS_RAIL_ORDER_WINDOWMOVE` (`0x0008`) | Client → Server | KWin 拖曳／縮放完成後回報最終 `(Left, Top, Right, Bottom)`，Windows 原子化同步座標 |
| `TS_RAIL_ORDER_SYSCOMMAND` (`0x0004`) | Client → Server | 將 KDE 的關閉／最小化／最大化／還原轉成標準 `SC_CLOSE` / `SC_MINIMIZE` / `SC_MAXIMIZE` / `SC_RESTORE` |
| `TS_RAIL_ORDER_ACTIVATE` (`0x0002`) / `ZORDER_SYNC` (`0x0010`) | 雙向 | 精準同步焦點與 Z-order，支援 Windows 視窗與 Linux 原生視窗交錯疊放 |

---

## 2. 為什麼 FreeRDP 2.11.5 破圖，而客製 `libfreerdp3` + `ivshmem` 可以完美

1. **FreeRDP 2.11.5 的缺陷**：
   - 未完整解析 Windows 11 24H2 的新版 RAIL PDU（造成 `PDU_TYPE_DATA not properly parsed` 掉包）。
   - 內建 X11 client 仍以「單一大畫布 + `XShape` 裁切」繪製，在 KWin 下容易產生全黑遮罩與殘影。
   - Ubuntu 24.04 官方套件庫已提供 **`freerdp3-x11`（3.33.1）** 與 **`freerdp3-dev`（3.33.1）**，已修復多數 Win11 RAIL PDU 解析與多螢幕座標偏移（PR #12598）。

2. **Hybrid 架構（Control Plane = `libfreerdp3` RAIL，Video Plane = `WGC + ivshmem`）**：
   ```
   Windows Guest (Win7 / Win10 / Win11 / Win12)
     ├── win32k/DWM RAIL ──(MS-RDPERP over TCP/vsock)──→ Linux Client (libfreerdp3 RAIL)
     │     負責：視窗生命週期、HWND ID、工作區、MinMaxInfo、       負責：建 X11 Window、WM_NORMAL_HINTS、
     │           LOCALMOVESIZE、SYSCOMMAND、Z-order、游標、圖示        _NET_WM_ICON、KWin 拖曳/最大化
     │
     └── nt-agent (同一個 RAIL Session)
           ├── Win10/11/12: WGC (Direct3D11) ──→ ivshmem 零拷貝 ──→ Linux XShm/GL 貼進對應 HWND 的 X11 Window
           └── Win7: PrintWindow / FreeRDP 內建畫面 fallback
   ```
   - **傳輸進階優化**：RDP 3389 本身也可透過 `vhost-vsock` 通道轉發（Guest 跑極薄的 `vsock <-> 127.0.0.1:3389` relay），讓整個 VM 即使在 **`--no-net` 完全斷網沙盒** 下仍可跑完整 RAIL + `ivshmem` + `nt-gatefs (Z:\)`！

---

## 3. 下一步實作清單

1. 安裝 `freerdp3-x11` 與 `freerdp3-dev`（3.33.1），先用 `xfreerdp3` 驗證 Win11 24H2 RAIL PDU 零警告。
2. 實作最小化 `libfreerdp3` RAIL Client（`linux-client/nt_rail_client.c`）：
   - 接管 `RailClientContext`（`ServerLocalMoveSize`、`ServerMinMaxInfo`、`ServerZOrderSync`）與 `rdpWindowUpdate`（`WindowCreate`、`WindowUpdate`、`WindowDelete`、`WindowIcon`）。
   - 啟動時自動讀取 X11 `_NET_WORKAREA` 並發送 `TS_RAIL_ORDER_SYSPARAM(SPI_SET_WORK_AREA)`。
   - 每個 `windowId` (`HWND`) 綁定 `ivshmem` 零拷貝槽位繪製，若尚無共享記憶體幀則自動 fallback 到 FreeRDP 畫面（向下相容 Win7 與任意未跑 `nt-agent` 的 Guest）。
3. 升級 `win-agent`：將擷取層改為 **WGC (`Windows.Graphics.Capture`) → `ivshmem-plain`**，並在 RAIL Session 內隨 `rdpshell` 自動啟動。
