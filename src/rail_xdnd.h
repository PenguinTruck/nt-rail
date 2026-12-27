#ifndef NT_RAIL_XDND_H
#define NT_RAIL_XDND_H

#include <stdint.h>
#include <X11/Xlib.h>

/*
 * X11 XDND v5 Drop Receiver for NT-Seamless RAIL Windows
 *
 * Registers XdndAware=5 on every non-popup RAIL X11 window so file drags from
 * Linux file managers (Dolphin, Nautilus, Thunar, etc.) target the Windows RAIL
 * window cleanly instead of falling through to underlying Linux windows.
 *
 * On drop, transfers the dropped text/uri-list into Windows via MS-RDPECLIP
 * (FileGroupDescriptorW + FileContents streaming), activates the target window,
 * and injects Ctrl+V once Windows acknowledges the clipboard format list.
 */

void rail_xdnd_init(Display *dpy);
void rail_xdnd_register_window(Display *dpy, Window xwin);
void rail_xdnd_on_window_destroyed(Window xwin);

/* Returns 1 if the X11 event was consumed by XDND, 0 otherwise. */
int  rail_xdnd_handle_x11_event(const XEvent *ev);

/* Callback registered with nt_clip_set_drop_paste_cb() */
void rail_xdnd_trigger_paste_on_win(uint32_t target_wid);

/* Non-blocking main-loop tick to fire scheduled Ctrl+V after window activation */
void rail_xdnd_poll(void);

#endif /* NT_RAIL_XDND_H */
