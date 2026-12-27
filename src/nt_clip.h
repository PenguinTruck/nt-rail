#ifndef NT_CLIP_H
#define NT_CLIP_H

#include <stddef.h>
#include <stdint.h>
#include <X11/Xlib.h>
#include <freerdp/client/cliprdr.h>

typedef void (*NtClipDropPasteCb)(uint32_t target_wid);

void nt_clip_init(Display *dpy, Window root, int wake_write_fd);
void nt_clip_cleanup(void);

/* Called from FreeRDP thread on channel connect/disconnect */
void nt_clip_attach(CliprdrClientContext *clip);
void nt_clip_detach(void);

/* Called on X11 main thread */
int  nt_clip_handle_x11_event(const XEvent *ev);
void nt_clip_process_queue(void);

/* XDND drop bridge: inject local text/uri-list via MS-RDPECLIP FileGroupDescriptorW
 * and invoke cb(target_wid) once Windows acknowledges ClientFormatList. */
void nt_clip_set_drop_paste_cb(NtClipDropPasteCb cb);
int  nt_clip_drop_local_uris(const uint8_t *uri_data, size_t uri_len, uint32_t target_wid);

#endif
