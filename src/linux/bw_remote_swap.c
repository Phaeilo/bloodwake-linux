/* bw_remote_swap.c - a boot's swap chain without a window (linux-port
 * branch; see bw_remote.h).
 *
 * In a boot of the play host the GPU back end (src/gpu/bw_d3d11.c) draws as
 * always, into what it takes for a DXGI swap chain on the game's window.
 * This is that swap chain: its back buffer is a texture of the host window's
 * size, and Present copies the finished frame into a free frame slot of the
 * shared memory and tells the host, which shows it in its window. No window
 * system is involved on this side, so a boot needs no display.
 *
 * The copy waits for the GPU to finish the frame (Map). The game's flips
 * are paced by the game itself (the flip hold), so Present needs no vsync;
 * a frame finding every slot still being shown is dropped, as a flip-model
 * swap chain at interval 0 drops one.
 *
 * Two ways to the host. Shared GPU images where both sides can
 * (bw_remote_dmabuf.c): Present copies on the GPU into the slot's image and
 * goes on; nothing waits. Otherwise through memory: the copy waits for the
 * GPU (Map) and the CPU copies the frame into the slot.
 *
 * Only what bw_d3d11.c and bw_hdr.c call is implemented; the rest of
 * IDXGISwapChain1 says E_NOTIMPL. 8-bit B8G8R8A8 only (no scRGB HDR). */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dxgi1_6.h>     /* bw_remote_swap_for_hwnd, bw_remote_window_association */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bw_remote.h"
#include "bw_remote_dmabuf.h"

/* BW_FRAMESTAT=1: every 600 presents, the average time Present spent waiting
 * for the GPU (Map) and copying the frame out, to stderr as [FRAMESTAT]. */
static int s_stat = -1;
static double s_t_wait, s_t_copy, s_t_last;
static unsigned s_n;

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static void stat_add(double t0, double t1, double t2, UINT w, UINT h, UINT dropped)
{
    s_t_wait += t1 - t0;
    s_t_copy += t2 - t1;
    if (++s_n == 600) {
        double span = t2 - s_t_last;
        fprintf(stderr, "[FRAMESTAT] boot %ux%u: %.1f fps, wait %.2f ms, copy %.2f ms, %u dropped\n",
                w, h, s_t_last > 0 ? 600e3 / span : 0.0, s_t_wait / 600, s_t_copy / 600, dropped);
        s_t_last = t2;
        s_t_wait = s_t_copy = 0;
        s_n = 0;
    }
}

struct rswap {
    IDXGISwapChain1 iface;               /* first: the object is its interface */
    LONG refs;
    ID3D11Device *dev;
    ID3D11Texture2D *bb;                 /* the back buffer the game draws into */
    ID3D11Texture2D *staging;            /* where the CPU reads it from (through memory) */
    struct bw_dmabuf_set *dmabuf;        /* the shared GPU images, if used */
    DXGI_SWAP_CHAIN_DESC1 desc;
    UINT presents, dropped;
};

#define RS(p) ((struct rswap *)(void *)(p))

static void rs_free_textures(struct rswap *s)
{
    if (s->bb) { ID3D11Texture2D_Release(s->bb); s->bb = NULL; }
    if (s->staging) { ID3D11Texture2D_Release(s->staging); s->staging = NULL; }
    if (s->dmabuf) { bw_dmabuf_destroy(s->dmabuf); s->dmabuf = NULL; }
}

static HRESULT rs_make_staging(struct rswap *s)
{
    D3D11_TEXTURE2D_DESC t;
    ID3D11Texture2D_GetDesc(s->bb, &t);
    t.Usage = D3D11_USAGE_STAGING;
    t.BindFlags = 0;
    t.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    t.MiscFlags = 0;
    return ID3D11Device_CreateTexture2D(s->dev, &t, NULL, &s->staging);
}

static HRESULT rs_make_textures(struct rswap *s, UINT w, UINT h)
{
    D3D11_TEXTURE2D_DESC t;
    HRESULT hr;
    memset(&t, 0, sizeof t);
    t.Width = w;
    t.Height = h;
    t.MipLevels = 1;
    t.ArraySize = 1;
    t.Format = s->desc.Format;
    t.SampleDesc.Count = 1;
    t.Usage = D3D11_USAGE_DEFAULT;
    t.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    hr = ID3D11Device_CreateTexture2D(s->dev, &t, NULL, &s->bb);
    if (FAILED(hr))
        return hr;
    {
        const char *e = getenv("BW_DMABUF");
        if (!e || *e != '0')
            s->dmabuf = bw_dmabuf_create(s->dev, w, h, s->desc.Format);
    }
    if (!s->dmabuf && FAILED(hr = rs_make_staging(s))) {
        rs_free_textures(s);
        return hr;
    }
    s->desc.Width = w;
    s->desc.Height = h;
    return S_OK;
}

static int same_iid(REFIID a, const GUID *b)
{
    return memcmp(a, b, sizeof(GUID)) == 0;     /* no IsEqualGUID in DXVK's headers */
}

static HRESULT STDMETHODCALLTYPE rs_QueryInterface(IDXGISwapChain1 *p, REFIID riid, void **out)
{
    if (!out)
        return E_POINTER;
    if (same_iid(riid, &IID_IUnknown) || same_iid(riid, &IID_IDXGIObject)
            || same_iid(riid, &IID_IDXGIDeviceSubObject) || same_iid(riid, &IID_IDXGISwapChain)
            || same_iid(riid, &IID_IDXGISwapChain1)) {
        InterlockedIncrement(&RS(p)->refs);
        *out = p;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;                /* no SwapChain2: no frame-latency waitable */
}

static ULONG STDMETHODCALLTYPE rs_AddRef(IDXGISwapChain1 *p)
{
    return (ULONG)InterlockedIncrement(&RS(p)->refs);
}

static ULONG STDMETHODCALLTYPE rs_Release(IDXGISwapChain1 *p)
{
    struct rswap *s = RS(p);
    LONG n = InterlockedDecrement(&s->refs);
    if (n == 0) {
        rs_free_textures(s);
        ID3D11Device_Release(s->dev);
        free(s);
    }
    return (ULONG)n;
}

static HRESULT STDMETHODCALLTYPE rs_Present(IDXGISwapChain1 *p, UINT sync, UINT flags)
{
    struct rswap *s = RS(p);
    ID3D11DeviceContext *ctx = NULL;
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr;
    int slot;
    (void)sync;
    if (flags & DXGI_PRESENT_TEST)
        return S_OK;
    s->presents++;
    slot = bw_remote_slot_take();
    if (slot < 0) {
        s->dropped++;                    /* the host still shows every slot */
        return S_OK;
    }
    if (s_stat < 0) {
        const char *e = getenv("BW_FRAMESTAT");
        s_stat = e && *e == '1';
    }
    double t0 = s_stat ? now_ms() : 0, t1 = 0;
    ID3D11Device_GetImmediateContext(s->dev, &ctx);
    if (s->dmabuf && bw_remote_shm()->host_dmabuf) {
        int sent = bw_dmabuf_present(s->dmabuf, ctx, s->bb, slot);
        if (!sent)
            bw_remote_slot_freed(slot);
        if (s_stat)
            stat_add(t0, t0, now_ms(), s->desc.Width, s->desc.Height, s->dropped);
        ID3D11DeviceContext_Release(ctx);
        return S_OK;
    }
    if (s->dmabuf) {                     /* the host couldn't show them: through memory */
        fprintf(stderr, "[DMABUF] the host can't show shared images: frames through memory\n");
        bw_dmabuf_destroy(s->dmabuf);
        s->dmabuf = NULL;
    }
    if (!s->staging && FAILED(rs_make_staging(s))) {
        bw_remote_slot_freed(slot);
        ID3D11DeviceContext_Release(ctx);
        return S_OK;
    }
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)s->staging, (ID3D11Resource *)s->bb);
    hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)s->staging, 0, D3D11_MAP_READ, 0, &m);
    if (s_stat)
        t1 = now_ms();
    if (SUCCEEDED(hr)) {
        uint8_t *dst = bw_remote_slot_ptr(slot);
        UINT w = s->desc.Width, h = s->desc.Height, y;
        for (y = 0; y < h; y++)
            memcpy(dst + (size_t)y * w * 4u, (const uint8_t *)m.pData + (size_t)y * m.RowPitch,
                   (size_t)w * 4u);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)s->staging, 0);
        bw_remote_slot_send(slot, (int)w, (int)h, (int)(w * 4u));
        if (s_stat)
            stat_add(t0, t1, now_ms(), w, h, s->dropped);
    } else {
        bw_remote_slot_freed(slot);
    }
    ID3D11DeviceContext_Release(ctx);
    return hr;
}

static HRESULT STDMETHODCALLTYPE rs_GetBuffer(IDXGISwapChain1 *p, UINT i, REFIID riid, void **out)
{
    if (i != 0 || !RS(p)->bb)
        return DXGI_ERROR_INVALID_CALL;
    return ID3D11Texture2D_QueryInterface(RS(p)->bb, riid, out);
}

static HRESULT STDMETHODCALLTYPE rs_ResizeBuffers(IDXGISwapChain1 *p, UINT count, UINT w, UINT h,
                                                  DXGI_FORMAT fmt, UINT flags)
{
    struct rswap *s = RS(p);
    (void)count;
    (void)flags;
    if (fmt != DXGI_FORMAT_UNKNOWN && fmt != s->desc.Format)
        return DXGI_ERROR_INVALID_CALL;
    if (!w || !h || w > BW_RM_FRAME_MAX_W || h > BW_RM_FRAME_MAX_H)
        return DXGI_ERROR_INVALID_CALL;
    rs_free_textures(s);
    return rs_make_textures(s, w, h);
}

static HRESULT STDMETHODCALLTYPE rs_GetDesc1(IDXGISwapChain1 *p, DXGI_SWAP_CHAIN_DESC1 *d)
{
    if (!d)
        return E_POINTER;
    *d = RS(p)->desc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rs_GetLastPresentCount(IDXGISwapChain1 *p, UINT *n)
{
    if (!n)
        return E_POINTER;
    *n = RS(p)->presents;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE rs_GetFrameStatistics(IDXGISwapChain1 *p, DXGI_FRAME_STATISTICS *st)
{
    (void)p;
    (void)st;
    return DXGI_ERROR_FRAME_STATISTICS_DISJOINT;   /* no display timing on this side */
}

/* Everything else: refused. Every IDXGISwapChain1 method returns HRESULT
 * except AddRef/Release and IsTemporaryMonoSupported (BOOL, FALSE = 0); the
 * x86-64 System V convention lets one function stand in for them all. */
static HRESULT STDMETHODCALLTYPE rs_notimpl(void)
{
    return E_NOTIMPL;
}

#define NI(field) .field = (void *)rs_notimpl

static const IDXGISwapChain1Vtbl s_vtbl = {
    .QueryInterface = rs_QueryInterface,
    .AddRef = rs_AddRef,
    .Release = rs_Release,
    NI(SetPrivateData), NI(SetPrivateDataInterface), NI(GetPrivateData), NI(GetParent),
    NI(GetDevice),
    .Present = rs_Present,
    .GetBuffer = rs_GetBuffer,
    NI(SetFullscreenState), NI(GetFullscreenState), NI(GetDesc),
    .ResizeBuffers = rs_ResizeBuffers,
    NI(ResizeTarget), NI(GetContainingOutput),
    .GetFrameStatistics = rs_GetFrameStatistics,
    .GetLastPresentCount = rs_GetLastPresentCount,
    .GetDesc1 = rs_GetDesc1,
    NI(GetFullscreenDesc), NI(GetHwnd), NI(GetCoreWindow), NI(Present1),
    .IsTemporaryMonoSupported = (void *)rs_notimpl,   /* never called; nonzero is harmless */
    NI(GetRestrictToOutput), NI(SetBackgroundColor), NI(GetBackgroundColor), NI(SetRotation),
    NI(GetRotation),
};

/* bw_d3d11.c's swap_ensure, in a boot of the play host, instead of
 * CreateSwapChainForHwnd. */
HRESULT bw_remote_swap_create(ID3D11Device *dev, const DXGI_SWAP_CHAIN_DESC1 *d,
                              IDXGISwapChain1 **out)
{
    struct rswap *s;
    HRESULT hr;
    *out = NULL;
    if (d->Format != DXGI_FORMAT_B8G8R8A8_UNORM)     /* the host shows X8R8G8B8 */
        return DXGI_ERROR_UNSUPPORTED;
    if (!d->Width || !d->Height || d->Width > BW_RM_FRAME_MAX_W || d->Height > BW_RM_FRAME_MAX_H)
        return DXGI_ERROR_INVALID_CALL;
    s = (struct rswap *)calloc(1, sizeof *s);
    if (!s)
        return E_OUTOFMEMORY;
    s->iface.lpVtbl = (IDXGISwapChain1Vtbl *)&s_vtbl;
    s->refs = 1;
    s->dev = dev;
    ID3D11Device_AddRef(dev);
    s->desc = *d;
    hr = rs_make_textures(s, d->Width, d->Height);
    if (FAILED(hr)) {
        ID3D11Device_Release(dev);
        free(s);
        return hr;
    }
    fprintf(stderr, "[REMOTE] swap chain %ux%u: frames go to the play host's window\n",
            d->Width, d->Height);
    *out = &s->iface;
    return S_OK;
}

/* include/dxgi1_6.h: CreateSwapChainForHwnd and MakeWindowAssociation as
 * upstream's bw_d3d11.c calls them. In a boot of the play host, the swap
 * chain above and no window association; elsewhere DXVK's. */
HRESULT bw_remote_swap_for_hwnd(IDXGIFactory2 *factory, IUnknown *device, HWND hwnd,
                                const DXGI_SWAP_CHAIN_DESC1 *desc,
                                const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                IDXGIOutput *output, IDXGISwapChain1 **out)
{
    if (bw_remote_child())
        return bw_remote_swap_create((ID3D11Device *)device, desc, out);
    return factory->lpVtbl->CreateSwapChainForHwnd(factory, device, hwnd, desc, fullscreen,
                                                   output, out);
}

HRESULT bw_remote_window_association(IDXGIFactory2 *factory, HWND hwnd, UINT flags)
{
    if (bw_remote_child())
        return S_OK;
    return factory->lpVtbl->MakeWindowAssociation(factory, hwnd, flags);
}
