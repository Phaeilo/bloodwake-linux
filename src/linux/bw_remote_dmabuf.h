/* bw_remote_dmabuf.h - a boot's frames as shared GPU images (linux-port
 * branch; see bw_remote.h and bw_remote_dmabuf.c).
 *
 * A set is three images on DXVK's own Vulkan device, one per frame slot,
 * their memory exported as dma-bufs and each wrapped as a D3D11 texture.
 * Present copies the finished frame into one on the GPU; the host shows the
 * image itself. Nothing waits for the GPU on the game's thread: a sender
 * thread tells the host once a fence says the copy is done. */
#ifndef BW_REMOTE_DMABUF_H
#define BW_REMOTE_DMABUF_H

#include <d3d11.h>

struct bw_dmabuf_set;

/* Three images of w x h (fmt: B8G8R8A8), described to the host with their
 * descriptors. NULL when this device can't (logged once). */
struct bw_dmabuf_set *bw_dmabuf_create(ID3D11Device *dev, unsigned w, unsigned h, DXGI_FORMAT fmt);
/* bb's frame into the image of `slot`, and the host told once it's there. */
int bw_dmabuf_present(struct bw_dmabuf_set *s, ID3D11DeviceContext *ctx, ID3D11Texture2D *bb, int slot);
/* Waits for the set's last copy, then frees it. */
void bw_dmabuf_destroy(struct bw_dmabuf_set *s);

#endif
