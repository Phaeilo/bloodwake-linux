/* bw_host_dmabuf.h - the play host's side of the shared GPU images
 * (linux-port branch; see bw_remote.h and bw_host_dmabuf.c).
 *
 * A boot's three images arrive as dma-buf descriptors; each becomes a
 * texture of the host's SDL renderer through EGL, and a frame is shown by
 * drawing its image's texture: no copy. Needs SDL's OpenGL (or OpenGL ES)
 * renderer on EGL; bw_hdmabuf_hint asks SDL for EGL on X11 too. */
#ifndef BW_HOST_DMABUF_H
#define BW_HOST_DMABUF_H

#include <SDL.h>
#include "bw_remote.h"

/* Before the window is made. */
void bw_hdmabuf_hint(void);
/* After the renderer is made: 1 if it can show shared images (logged). */
int  bw_hdmabuf_init(SDL_Renderer *ren);
/* 1 while it can (an import that fails turns it off for the session). */
int  bw_hdmabuf_ok(void);
/* A new boot: no images yet (the last boot's stay shown until replaced). */
void bw_hdmabuf_new_boot(void);
/* A boot's images (d, read from the shared memory, untrusted) with their
 * descriptors, which this takes (closes). 1 if every one was imported, -1
 * if a newer set has replaced it already (ignored), 0 if it failed. */
int  bw_hdmabuf_import(const struct bw_rm_dmabuf *d, int gen, const int *fds, int nfds);
/* The texture of `slot` in the boot's images of generation `gen`; NULL if
 * that isn't the current set. */
SDL_Texture *bw_hdmabuf_texture(int slot, int gen, int *w, int *h);
/* 1 while t is one of the kept sets' textures (one shown may have gone). */
int  bw_hdmabuf_alive(const SDL_Texture *t);
void bw_hdmabuf_quit(void);

#endif
