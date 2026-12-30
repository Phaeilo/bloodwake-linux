/* bw_remote_dmabuf.c - a boot's frames as shared GPU images (linux-port
 * branch; see bw_remote_dmabuf.h).
 *
 * The images are made with Vulkan on DXVK's own device (DXVK's interop
 * device gives its handles), linear (DRM_FORMAT_MOD_LINEAR, which every
 * driver imports), their memory exported as dma-bufs, and each wrapped as a
 * D3D11 texture (CreateTexture2DFromVkImage), so the back end's Present can
 * copy into it as into any texture. DXVK enables the export extensions only
 * with our patch (tools/linux/patches/dxvk-dmabuf-export.patch); without
 * them, or on any failure here, the swap chain sends frames through memory.
 *
 * Present: the copy, a fence signal after it, a flush; then the game goes
 * on. The sender thread waits for the fence (DXVK's blocking wait) and only
 * then tells the host, so the host never shows an image that isn't done. */
#define _GNU_SOURCE
#define COBJMACROS
#include <windows.h>
#include <d3d11_4.h>
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "bw_remote.h"
#include "bw_remote_dmabuf.h"

#define DMABUF_FOURCC_XRGB8888 ((uint32_t)'X' | ((uint32_t)'R' << 8) | ((uint32_t)'2' << 16) | ((uint32_t)'4' << 24))
#define DMABUF_MOD_LINEAR 0ull

/* DXVK's IDXGIVkInteropDevice1 (src/dxgi/dxgi_interfaces.h), as C. */
typedef struct bw_vk_interop bw_vk_interop;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(bw_vk_interop *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(bw_vk_interop *);
    ULONG (STDMETHODCALLTYPE *Release)(bw_vk_interop *);
    void (STDMETHODCALLTYPE *GetVulkanHandles)(bw_vk_interop *, VkInstance *, VkPhysicalDevice *, VkDevice *);
    void (STDMETHODCALLTYPE *GetSubmissionQueue)(bw_vk_interop *, VkQueue *, uint32_t *);
    void (STDMETHODCALLTYPE *TransitionSurfaceLayout)(bw_vk_interop *, void *, const VkImageSubresourceRange *,
                                                      VkImageLayout, VkImageLayout);
    void (STDMETHODCALLTYPE *FlushRenderingCommands)(bw_vk_interop *);
    void (STDMETHODCALLTYPE *LockSubmissionQueue)(bw_vk_interop *);
    void (STDMETHODCALLTYPE *ReleaseSubmissionQueue)(bw_vk_interop *);
    void (STDMETHODCALLTYPE *GetSubmissionQueue1)(bw_vk_interop *, VkQueue *, uint32_t *, uint32_t *);
    HRESULT (STDMETHODCALLTYPE *CreateTexture2DFromVkImage)(bw_vk_interop *, const D3D11_TEXTURE2D_DESC1 *,
                                                           VkImage, ID3D11Texture2D **);
} bw_vk_interop_vtbl;
struct bw_vk_interop { const bw_vk_interop_vtbl *lpVtbl; };

static const GUID IID_bw_vk_interop1 =
    { 0xe2ef5fa5, 0xdc21, 0x4af7, { 0x90, 0xc4, 0xf6, 0x7e, 0xf6, 0xa0, 0x93, 0x24 } };

struct bw_dmabuf_set {
    ID3D11Device *dev;
    ID3D11DeviceContext4 *ctx4;
    ID3D11Fence *fence;
    UINT64 value;                        /* the fence's last signal */
    unsigned gen;
    VkDevice vdev;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkFreeMemory FreeMemory;
    VkImage img[BW_RM_SLOTS];
    VkDeviceMemory mem[BW_RM_SLOTS];
    ID3D11Texture2D *tex[BW_RM_SLOTS];
};

static void say_once(const char *why)
{
    static int said;
    if (!said++)
        fprintf(stderr, "[DMABUF] frames through memory: %s\n", why);
}

/* ---- the sender ---------------------------------------------------------- */

#define SEND_Q 16
static struct {
    pthread_mutex_t lock;
    pthread_cond_t more;
    struct { ID3D11Fence *fence; UINT64 value; int slot; unsigned gen; } q[SEND_Q];
    unsigned head, tail;
    int started;
} s_send = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, { { 0 } }, 0, 0, 0 };

static void *send_thread(void *arg)
{
    (void)arg;
    for (;;) {
        ID3D11Fence *fence;
        UINT64 value;
        int slot;
        unsigned gen;
        pthread_mutex_lock(&s_send.lock);
        while (s_send.head == s_send.tail)
            pthread_cond_wait(&s_send.more, &s_send.lock);
        fence = s_send.q[s_send.tail % SEND_Q].fence;
        value = s_send.q[s_send.tail % SEND_Q].value;
        slot = s_send.q[s_send.tail % SEND_Q].slot;
        gen = s_send.q[s_send.tail % SEND_Q].gen;
        s_send.tail++;
        pthread_mutex_unlock(&s_send.lock);
        if (SUCCEEDED(ID3D11Fence_SetEventOnCompletion(fence, value, NULL)))   /* blocks */
            bw_remote_slot_send_dmabuf(slot, gen);
        else
            bw_remote_slot_freed(slot);
        ID3D11Fence_Release(fence);
    }
    return NULL;
}

static int send_queue(ID3D11Fence *fence, UINT64 value, int slot, unsigned gen)
{
    int ok = 0;
    pthread_mutex_lock(&s_send.lock);
    if (!s_send.started) {
        pthread_t t;
        if (pthread_create(&t, NULL, send_thread, NULL) == 0) {
            pthread_detach(t);
            s_send.started = 1;
        }
    }
    if (s_send.started && s_send.head - s_send.tail < SEND_Q) {
        ID3D11Fence_AddRef(fence);
        s_send.q[s_send.head % SEND_Q].fence = fence;
        s_send.q[s_send.head % SEND_Q].value = value;
        s_send.q[s_send.head % SEND_Q].slot = slot;
        s_send.q[s_send.head % SEND_Q].gen = gen;
        s_send.head++;
        pthread_cond_signal(&s_send.more);
        ok = 1;
    }
    pthread_mutex_unlock(&s_send.lock);
    return ok;
}

/* ---- the images ---------------------------------------------------------- */

static PFN_vkGetInstanceProcAddr vk_loader(void)
{
    static PFN_vkGetInstanceProcAddr gipa;
    if (!gipa) {
        void *lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_NOLOAD);   /* DXVK's */
        if (!lib)
            lib = dlopen("libvulkan.so.1", RTLD_NOW);
        if (lib)
            gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    }
    return gipa;
}

struct bw_dmabuf_set *bw_dmabuf_create(ID3D11Device *dev, unsigned w, unsigned h, DXGI_FORMAT fmt)
{
    static unsigned s_gen;
    struct bw_dmabuf_set *s = NULL;
    bw_vk_interop *iop = NULL;
    ID3D11Device5 *dev5 = NULL;
    ID3D11DeviceContext *ctx = NULL;
    VkInstance inst = VK_NULL_HANDLE;
    VkPhysicalDevice pdev = VK_NULL_HANDLE;
    VkDevice vdev = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = vk_loader();
    PFN_vkGetDeviceProcAddr gdpa;
    PFN_vkGetPhysicalDeviceImageFormatProperties2 GetFormat2;
    PFN_vkGetPhysicalDeviceMemoryProperties GetMemProps;
    PFN_vkCreateImage CreateImage;
    PFN_vkGetImageMemoryRequirements GetMemReq;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkGetMemoryFdKHR GetMemoryFd;
    PFN_vkGetImageSubresourceLayout GetLayout;
    VkPhysicalDeviceMemoryProperties mp;
    struct bw_rm_shm *shm = bw_remote_shm();
    int fds[BW_RM_SLOTS] = { -1, -1, -1 };
    VkDeviceSize stride = 0, offset = 0;
    int i, ok = 0;

    if (!shm || !shm->host_dmabuf)
        return NULL;
    if (fmt != DXGI_FORMAT_B8G8R8A8_UNORM) {
        say_once("not an 8-bit BGRA swap chain");
        return NULL;
    }
    if (!gipa) {
        say_once("no Vulkan loader");
        return NULL;
    }
    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_bw_vk_interop1, (void **)&iop))) {
        say_once("DXVK has no interop device");
        return NULL;
    }
    iop->lpVtbl->GetVulkanHandles(iop, &inst, &pdev, &vdev);
    gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
    GetFormat2 = (PFN_vkGetPhysicalDeviceImageFormatProperties2)gipa(inst, "vkGetPhysicalDeviceImageFormatProperties2");
    GetMemProps = (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
    if (!gdpa || !GetFormat2 || !GetMemProps) {
        say_once("Vulkan functions missing");
        goto out;
    }
    CreateImage = (PFN_vkCreateImage)gdpa(vdev, "vkCreateImage");
    GetMemReq = (PFN_vkGetImageMemoryRequirements)gdpa(vdev, "vkGetImageMemoryRequirements");
    AllocateMemory = (PFN_vkAllocateMemory)gdpa(vdev, "vkAllocateMemory");
    BindImageMemory = (PFN_vkBindImageMemory)gdpa(vdev, "vkBindImageMemory");
    GetMemoryFd = (PFN_vkGetMemoryFdKHR)gdpa(vdev, "vkGetMemoryFdKHR");
    GetLayout = (PFN_vkGetImageSubresourceLayout)gdpa(vdev, "vkGetImageSubresourceLayout");
    if (!CreateImage || !GetMemReq || !AllocateMemory || !BindImageMemory || !GetMemoryFd || !GetLayout) {
        say_once("DXVK's device has no dma-buf export (unpatched DXVK, or the driver lacks it)");
        goto out;
    }

    /* Can this device make it: linear, exportable as a dma-buf, this size? */
    {
        VkPhysicalDeviceImageDrmFormatModifierInfoEXT mod = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_DRM_FORMAT_MODIFIER_INFO_EXT, NULL,
            DMABUF_MOD_LINEAR, VK_SHARING_MODE_EXCLUSIVE, 0, NULL };
        VkPhysicalDeviceExternalImageFormatInfo ext = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO, &mod,
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkPhysicalDeviceImageFormatInfo2 info = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, &ext, VK_FORMAT_B8G8R8A8_UNORM,
            VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, 0 };
        VkExternalImageFormatProperties extp = { VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES, NULL, { 0 } };
        VkImageFormatProperties2 props = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2, &extp, { { 0 } } };
        if (GetFormat2(pdev, &info, &props) != VK_SUCCESS
                || !(extp.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)
                || props.imageFormatProperties.maxExtent.width < w
                || props.imageFormatProperties.maxExtent.height < h) {
            say_once("the driver can't export a linear image of this size");
            goto out;
        }
    }
    GetMemProps(pdev, &mp);

    if (FAILED(ID3D11Device_QueryInterface(dev, &IID_ID3D11Device5, (void **)&dev5)))
        goto out;
    ID3D11Device_GetImmediateContext(dev, &ctx);
    if (!(s = calloc(1, sizeof *s)))
        goto out;
    if (FAILED(ID3D11DeviceContext_QueryInterface(ctx, &IID_ID3D11DeviceContext4, (void **)&s->ctx4))
            || FAILED(ID3D11Device5_CreateFence(dev5, 0, D3D11_FENCE_FLAG_NONE, &IID_ID3D11Fence,
                                                (void **)&s->fence))) {
        say_once("no D3D11 fence");
        goto out;
    }
    s->dev = dev;
    ID3D11Device_AddRef(dev);
    s->vdev = vdev;
    s->DestroyImage = (PFN_vkDestroyImage)gdpa(vdev, "vkDestroyImage");
    s->FreeMemory = (PFN_vkFreeMemory)gdpa(vdev, "vkFreeMemory");

    for (i = 0; i < BW_RM_SLOTS; i++) {
        uint64_t linear = DMABUF_MOD_LINEAR;
        VkImageDrmFormatModifierListCreateInfoEXT mods = {
            VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_LIST_CREATE_INFO_EXT, NULL, 1, &linear };
        VkExternalMemoryImageCreateInfo ext = {
            VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO, &mods,
            VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkImageCreateInfo ci = {
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext, 0, VK_IMAGE_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM,
            { w, h, 1 }, 1, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT,
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SHARING_MODE_EXCLUSIVE, 0, NULL, VK_IMAGE_LAYOUT_UNDEFINED };
        VkMemoryRequirements req;
        VkMemoryDedicatedAllocateInfo ded = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO, NULL, VK_NULL_HANDLE,
                                              VK_NULL_HANDLE };
        VkExportMemoryAllocateInfo exp = { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO, &ded,
                                           VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &exp, 0, UINT32_MAX };
        VkMemoryGetFdInfoKHR gi = { VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR, NULL, VK_NULL_HANDLE,
                                    VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT };
        VkImageSubresource sub = { VK_IMAGE_ASPECT_MEMORY_PLANE_0_BIT_EXT, 0, 0 };
        VkSubresourceLayout lay;
        D3D11_TEXTURE2D_DESC1 td;
        uint32_t t;

        if (CreateImage(vdev, &ci, NULL, &s->img[i]) != VK_SUCCESS) {
            say_once("vkCreateImage failed");
            goto out;
        }
        GetMemReq(vdev, s->img[i], &req);
        for (t = 0; t < mp.memoryTypeCount; t++)      /* device-local first */
            if ((req.memoryTypeBits & (1u << t))
                    && (mp.memoryTypes[t].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                ai.memoryTypeIndex = t;
                break;
            }
        for (t = 0; ai.memoryTypeIndex == UINT32_MAX && t < mp.memoryTypeCount; t++)
            if (req.memoryTypeBits & (1u << t))
                ai.memoryTypeIndex = t;
        ai.allocationSize = req.size;
        ded.image = s->img[i];
        if (ai.memoryTypeIndex == UINT32_MAX || AllocateMemory(vdev, &ai, NULL, &s->mem[i]) != VK_SUCCESS
                || BindImageMemory(vdev, s->img[i], s->mem[i], 0) != VK_SUCCESS) {
            say_once("no exportable memory for the image");
            goto out;
        }
        gi.memory = s->mem[i];
        if (GetMemoryFd(vdev, &gi, &fds[i]) != VK_SUCCESS || fds[i] < 0) {
            say_once("vkGetMemoryFdKHR failed");
            goto out;
        }
        GetLayout(vdev, s->img[i], &sub, &lay);
        if (i == 0) {
            stride = lay.rowPitch;
            offset = lay.offset;
        } else if (lay.rowPitch != stride || lay.offset != offset) {
            say_once("the images' layouts differ");
            goto out;
        }

        memset(&td, 0, sizeof td);
        td.Width = w;
        td.Height = h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = fmt;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        if (FAILED(iop->lpVtbl->CreateTexture2DFromVkImage(iop, &td, s->img[i], &s->tex[i]))) {
            say_once("DXVK refused the image as a texture");
            goto out;
        }
    }
    if (stride < (VkDeviceSize)w * 4u || stride > 0x7fffffff || offset > 0x7fffffff) {
        say_once("an unexpected image layout");
        goto out;
    }

    s->gen = ++s_gen;
    shm->dmabuf.gen = s->gen;
    shm->dmabuf.width = w;
    shm->dmabuf.height = h;
    shm->dmabuf.fourcc = DMABUF_FOURCC_XRGB8888;
    shm->dmabuf.stride = (uint32_t)stride;
    shm->dmabuf.offset = (uint32_t)offset;
    shm->dmabuf.modifier = DMABUF_MOD_LINEAR;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    if (!bw_remote_send_fds(BW_RM_DMABUF, (int)s->gen, 0, 0, 0, fds, BW_RM_SLOTS)) {
        say_once("the descriptors couldn't be sent");
        goto out;
    }
    fprintf(stderr, "[DMABUF] frames as shared GPU images: %ux%u, linear, %u bytes a row (set %u)\n",
            w, h, (unsigned)stride, s->gen);
    ok = 1;

out:
    for (i = 0; i < BW_RM_SLOTS; i++)
        if (fds[i] >= 0)
            close(fds[i]);                /* the host has its own now */
    if (ctx)
        ID3D11DeviceContext_Release(ctx);
    if (dev5)
        ID3D11Device5_Release(dev5);
    if (iop)
        iop->lpVtbl->Release(iop);
    if (!ok && s) {
        bw_dmabuf_destroy(s);
        s = NULL;
    }
    return s;
}

int bw_dmabuf_present(struct bw_dmabuf_set *s, ID3D11DeviceContext *ctx, ID3D11Texture2D *bb, int slot)
{
    if (slot < 0 || slot >= BW_RM_SLOTS)
        return 0;
    ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)s->tex[slot], (ID3D11Resource *)bb);
    if (FAILED(ID3D11DeviceContext4_Signal(s->ctx4, s->fence, ++s->value)))
        return 0;
    ID3D11DeviceContext_Flush(ctx);      /* to the GPU now: the host waits for it */
    return send_queue(s->fence, s->value, slot, s->gen);
}

void bw_dmabuf_destroy(struct bw_dmabuf_set *s)
{
    int i;
    if (!s)
        return;
    if (s->fence && s->value)            /* the last copy done: nothing uses the images */
        ID3D11Fence_SetEventOnCompletion(s->fence, s->value, NULL);
    for (i = 0; i < BW_RM_SLOTS; i++)
        if (s->tex[i])
            ID3D11Texture2D_Release(s->tex[i]);
    for (i = 0; i < BW_RM_SLOTS; i++) {
        if (s->img[i] && s->DestroyImage)
            s->DestroyImage(s->vdev, s->img[i], NULL);
        if (s->mem[i] && s->FreeMemory)
            s->FreeMemory(s->vdev, s->mem[i], NULL);
    }
    if (s->fence)
        ID3D11Fence_Release(s->fence);   /* the sender holds its own for queued frames */
    if (s->ctx4)
        ID3D11DeviceContext4_Release(s->ctx4);
    if (s->dev)
        ID3D11Device_Release(s->dev);
    free(s);
}
