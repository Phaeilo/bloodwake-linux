/* bw_host_dmabuf.c - the play host's side of the shared GPU images
 * (linux-port branch; see bw_host_dmabuf.h).
 *
 * Each image is checked before use: the descriptor must be a dma-buf large
 * enough for the size, format and row length the boot gave (the boot is
 * not trusted). It becomes an EGLImage (EGL_EXT_image_dma_buf_import) bound
 * to a texture the SDL renderer made (SDL_GL_BindTexture), so the renderer
 * draws it as any texture, the launcher's drawing included. Two sets are
 * kept: the one being shown may be the last one's until a frame of the new
 * one arrives. */
#define _GNU_SOURCE
#include <SDL.h>
#include <SDL_egl.h>
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "bw_host_dmabuf.h"

#ifndef EGL_LINUX_DMA_BUF_EXT
#define EGL_LINUX_DMA_BUF_EXT          0x3270
#define EGL_LINUX_DRM_FOURCC_EXT       0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT      0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT  0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT   0x3274
#endif
#ifndef EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444
#endif
#define BW_GL_TEXTURE_2D 0x0DE1
#define BW_GL_NO_ERROR   0

#define FOURCC_XRGB8888 ((uint32_t)'X' | ((uint32_t)'R' << 8) | ((uint32_t)'2' << 16) | ((uint32_t)'4' << 24))

typedef EGLDisplay (*fn_GetCurrentDisplay)(void);
typedef EGLContext (*fn_GetCurrentContext)(void);
typedef const char *(*fn_QueryString)(EGLDisplay, EGLint);
typedef EGLImageKHR (*fn_CreateImageKHR)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
typedef EGLBoolean (*fn_DestroyImageKHR)(EGLDisplay, EGLImageKHR);
typedef void (*fn_ImageTargetTexture2DOES)(unsigned, void *);
typedef unsigned (*fn_GetError)(void);

static struct {
    int ok, modifiers;
    SDL_Renderer *ren;
    EGLDisplay dpy;
    fn_GetCurrentDisplay GetCurrentDisplay;
    fn_GetCurrentContext GetCurrentContext;
    fn_QueryString QueryString;
    fn_CreateImageKHR CreateImage;
    fn_DestroyImageKHR DestroyImage;
    fn_ImageTargetTexture2DOES ImageTarget;
    fn_GetError GetError;
} s;

struct set {
    int gen, w, h;                       /* gen 0: empty */
    SDL_Texture *tex[BW_RM_SLOTS];
    EGLImageKHR img[BW_RM_SLOTS];
};
static struct set s_cur, s_prev;         /* this boot's images, and the last ones */

static void *egl_fn(const char *name)
{
    static void *lib;
    void *p = SDL_GL_GetProcAddress(name);
    if (!p) {
        if (!lib && !(lib = dlopen("libEGL.so.1", RTLD_NOW | RTLD_NOLOAD)))
            lib = dlopen("libEGL.so.1", RTLD_NOW);
        if (lib)
            p = dlsym(lib, name);
    }
    return p;
}

static int has_ext(const char *list, const char *name)
{
    size_t n = strlen(name);
    const char *p = list;
    while (p && (p = strstr(p, name)) != NULL) {
        if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0))
            return 1;
        p += n;
    }
    return 0;
}

void bw_hdmabuf_hint(void)
{
    const char *e = getenv("BW_DMABUF");
    if (e && *e == '0')
        return;
    /* SDL's OpenGL renderer on EGL, which can import dma-bufs (GLX can't). */
    SDL_SetHint(SDL_HINT_VIDEO_X11_FORCE_EGL, "1");
}

static void say(const char *why)
{
    fprintf(stderr, "[DMABUF] host: frames through memory (%s)\n", why);
}

int bw_hdmabuf_init(SDL_Renderer *ren)
{
    SDL_RendererInfo ri;
    SDL_Texture *probe;
    const char *e = getenv("BW_DMABUF"), *exts;
    s.ok = 0;
    if (e && *e == '0') {
        say("BW_DMABUF=0");
        return 0;
    }
    if (SDL_GetRendererInfo(ren, &ri) != 0 || !ri.name
            || (strcmp(ri.name, "opengl") != 0 && strcmp(ri.name, "opengles2") != 0)) {
        say("not an OpenGL renderer");
        return 0;
    }
    s.GetCurrentDisplay = (fn_GetCurrentDisplay)egl_fn("eglGetCurrentDisplay");
    s.GetCurrentContext = (fn_GetCurrentContext)egl_fn("eglGetCurrentContext");
    s.QueryString = (fn_QueryString)egl_fn("eglQueryString");
    s.CreateImage = (fn_CreateImageKHR)egl_fn("eglCreateImageKHR");
    s.DestroyImage = (fn_DestroyImageKHR)egl_fn("eglDestroyImageKHR");
    s.ImageTarget = (fn_ImageTargetTexture2DOES)egl_fn("glEGLImageTargetTexture2DOES");
    s.GetError = (fn_GetError)egl_fn("glGetError");
    if (!s.GetCurrentDisplay || !s.GetCurrentContext || !s.QueryString || !s.CreateImage
            || !s.DestroyImage || !s.ImageTarget || !s.GetError) {
        say("no EGL");
        return 0;
    }
    /* The renderer's context current, and is it EGL's? */
    probe = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, 4, 4);
    if (!probe) {
        say("no texture");
        return 0;
    }
    SDL_GL_BindTexture(probe, NULL, NULL);
    s.dpy = s.GetCurrentContext() != EGL_NO_CONTEXT ? s.GetCurrentDisplay() : EGL_NO_DISPLAY;
    SDL_GL_UnbindTexture(probe);
    SDL_DestroyTexture(probe);
    if (s.dpy == EGL_NO_DISPLAY) {
        say("the renderer isn't on EGL");
        return 0;
    }
    exts = s.QueryString(s.dpy, EGL_EXTENSIONS);
    if (!exts || !has_ext(exts, "EGL_EXT_image_dma_buf_import")) {
        say("no EGL_EXT_image_dma_buf_import");
        return 0;
    }
    s.modifiers = has_ext(exts, "EGL_EXT_image_dma_buf_import_modifiers");
    s.ren = ren;
    s.ok = 1;
    fprintf(stderr, "[DMABUF] host: can show shared GPU images (%s renderer on EGL%s)\n", ri.name,
            s.modifiers ? ", modifiers" : "");
    return 1;
}

int bw_hdmabuf_ok(void)
{
    return s.ok;
}

static void set_free(struct set *t)
{
    int i;
    for (i = 0; i < BW_RM_SLOTS; i++) {
        if (t->tex[i])
            SDL_DestroyTexture(t->tex[i]);
        if (t->img[i] && s.DestroyImage)
            s.DestroyImage(s.dpy, t->img[i]);
    }
    memset(t, 0, sizeof *t);
}

void bw_hdmabuf_new_boot(void)
{
    if (s_cur.gen) {                     /* stays shown until the new boot's first frame */
        set_free(&s_prev);
        s_prev = s_cur;
        memset(&s_cur, 0, sizeof s_cur);
    }
    s_cur.gen = 0;
}

/* A dma-buf, of at least `need` bytes? */
static int is_dmabuf(int fd, unsigned long long need)
{
    char path[64], link[128];
    ssize_t n;
    off_t size;
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    n = readlink(path, link, sizeof link - 1);
    if (n <= 0)
        return 0;
    link[n] = 0;
    if (strncmp(link, "/dmabuf:", 8) != 0 && strncmp(link, "anon_inode:dmabuf", 17) != 0)
        return 0;
    size = lseek(fd, 0, SEEK_END);
    return size > 0 && (unsigned long long)size >= need;
}

int bw_hdmabuf_import(const struct bw_rm_dmabuf *d0, int gen, const int *fds, int nfds)
{
    struct bw_rm_dmabuf d = *d0;         /* read once: the boot may write it meanwhile */
    struct set t;
    unsigned long long need;
    int i, ok = 0;
    memset(&t, 0, sizeof t);
    if (!s.ok || nfds != BW_RM_SLOTS || gen <= 0)
        goto out;
    if (d.gen != (uint32_t)gen) {
        /* Resized again before this was read: the shared memory describes a
         * newer set, whose own message follows. Not a failure. */
        if (d.gen > (uint32_t)gen)
            ok = -1;
        goto out;
    }
    if (!d.width || !d.height || d.width > BW_RM_FRAME_MAX_W || d.height > BW_RM_FRAME_MAX_H
            || d.fourcc != FOURCC_XRGB8888 || d.modifier != 0 || d.stride < d.width * 4u
            || d.stride > (1u << 20) || d.offset > (1u << 28)) {
        fprintf(stderr, "[DMABUF] host: images described wrongly, refused\n");
        goto out;
    }
    need = (unsigned long long)d.offset + (unsigned long long)d.stride * (d.height - 1) + d.width * 4ull;
    for (i = 0; i < nfds; i++)
        if (!is_dmabuf(fds[i], need)) {
            fprintf(stderr, "[DMABUF] host: descriptor %d isn't a dma-buf of the size given, refused\n", i);
            goto out;
        }
    t.gen = gen;
    t.w = (int)d.width;
    t.h = (int)d.height;
    for (i = 0; i < nfds; i++) {
        EGLint a[20], k = 0;
        a[k++] = EGL_WIDTH;                         a[k++] = (EGLint)d.width;
        a[k++] = EGL_HEIGHT;                        a[k++] = (EGLint)d.height;
        a[k++] = EGL_LINUX_DRM_FOURCC_EXT;          a[k++] = (EGLint)d.fourcc;
        a[k++] = EGL_DMA_BUF_PLANE0_FD_EXT;         a[k++] = fds[i];
        a[k++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT;     a[k++] = (EGLint)d.offset;
        a[k++] = EGL_DMA_BUF_PLANE0_PITCH_EXT;      a[k++] = (EGLint)d.stride;
        if (s.modifiers) {
            a[k++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; a[k++] = (EGLint)(d.modifier & 0xffffffffu);
            a[k++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; a[k++] = (EGLint)(d.modifier >> 32);
        }
        a[k++] = EGL_NONE;
        t.tex[i] = SDL_CreateTexture(s.ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, t.w, t.h);
        if (!t.tex[i])
            goto fail;
        SDL_SetTextureBlendMode(t.tex[i], SDL_BLENDMODE_NONE);
        SDL_GL_BindTexture(t.tex[i], NULL, NULL);
        t.img[i] = s.CreateImage(s.dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
        if (t.img[i] != EGL_NO_IMAGE_KHR) {
            while (s.GetError() != BW_GL_NO_ERROR)
                ;
            s.ImageTarget(BW_GL_TEXTURE_2D, t.img[i]);
        }
        if (t.img[i] == EGL_NO_IMAGE_KHR || s.GetError() != BW_GL_NO_ERROR) {
            SDL_GL_UnbindTexture(t.tex[i]);
            goto fail;
        }
        SDL_GL_UnbindTexture(t.tex[i]);
    }
    if (s_cur.gen) {                     /* this boot's last images (a resize): may be on screen */
        set_free(&s_prev);
        s_prev = s_cur;
    }
    s_cur = t;
    ok = 1;
    fprintf(stderr, "[DMABUF] host: shared images %dx%d (set %d)\n", t.w, t.h, gen);
    goto out;
fail:
    fprintf(stderr, "[DMABUF] host: the import failed; frames through memory from now on\n");
    set_free(&t);
    s.ok = 0;
out:
    for (i = 0; i < nfds; i++)
        close(fds[i]);                   /* EGL keeps what it needs */
    return ok;
}

SDL_Texture *bw_hdmabuf_texture(int slot, int gen, int *w, int *h)
{
    if (!s_cur.gen || gen != s_cur.gen || slot < 0 || slot >= BW_RM_SLOTS)
        return NULL;
    *w = s_cur.w;
    *h = s_cur.h;
    return s_cur.tex[slot];
}

int bw_hdmabuf_alive(const SDL_Texture *t)
{
    int i;
    for (i = 0; i < BW_RM_SLOTS; i++)
        if (t && (t == s_cur.tex[i] || t == s_prev.tex[i]))
            return 1;
    return 0;
}

void bw_hdmabuf_quit(void)
{
    set_free(&s_cur);
    set_free(&s_prev);
}
