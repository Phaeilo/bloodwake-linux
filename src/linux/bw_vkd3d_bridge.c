/* bw_vkd3d_bridge.c - D3DCompile across two calling conventions (linux-port
 * branch). See src/linux/include/d3dcompiler.h.
 *
 * vkd3d-utils' D3DCompile and its blobs' methods use the Windows x64
 * convention (ms_abi); the rest of this project calls with the System V one,
 * as DXVK-native's headers declare. This file includes neither project's
 * COM headers: it declares vkd3d's entry point and blob layout itself, with
 * ms_abi spelled out, and returns blobs of its own that hold a copy of the
 * bytes, with System V methods in the standard ID3D10Blob vtable order
 * (QueryInterface, AddRef, Release, GetBufferPointer, GetBufferSize).
 * Nothing in this project passes an include handler, asks a blob for an
 * interface or adds a reference to one; those are refused or counted.
 *
 * Two HLSL features vkd3d's compiler doesn't have yet are rewritten in the
 * source first (the same text MSVC's compiler gets otherwise):
 *   - isinf/isfinite, as bit tests on the float ("E5017: not yet implemented
 *     feature: SM4 isinf expression"; every one of the game's vertex
 *     programs uses isinf, so all failed and the GPU path fell back);
 *   - `precise` on a function's return type (E5001), dropped there; it
 *     stays on the variables, where vkd3d takes it. */
#define _GNU_SOURCE                    /* dladdr */
#include <dlfcn.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define BW_MSABI __attribute__((ms_abi))

/* vkd3d's blob: a COM object, its vtable in the order above */
struct vk_blob;
struct vk_blob_vtbl {
    int32_t (BW_MSABI *QueryInterface)(struct vk_blob *, const void *, void **);
    uint32_t (BW_MSABI *AddRef)(struct vk_blob *);
    uint32_t (BW_MSABI *Release)(struct vk_blob *);
    void *(BW_MSABI *GetBufferPointer)(struct vk_blob *);
    size_t (BW_MSABI *GetBufferSize)(struct vk_blob *);
};
struct vk_blob { const struct vk_blob_vtbl *vtbl; };

/* vkd3d-utils' export (vkd3d_d3dcompiler.h), with the convention it is built with */
extern int32_t BW_MSABI D3DCompile(const void *data, size_t data_size, const char *filename,
                                   const void *defines, void *include, const char *entrypoint,
                                   const char *target, uint32_t sflags, uint32_t eflags,
                                   struct vk_blob **shader, struct vk_blob **error_messages);

/* Our blob: the same layout, System V methods */
struct bw_blob;
struct bw_blob_vtbl {
    int32_t (*QueryInterface)(struct bw_blob *, const void *, void **);
    uint32_t (*AddRef)(struct bw_blob *);
    uint32_t (*Release)(struct bw_blob *);
    void *(*GetBufferPointer)(struct bw_blob *);
    size_t (*GetBufferSize)(struct bw_blob *);
};
struct bw_blob {
    const struct bw_blob_vtbl *vtbl;
    uint32_t refs;
    size_t size;
    unsigned char data[];
};

/* The source with the rewrites above, NUL-terminated, in *out_len bytes;
 * NULL when memory runs out. The definitions go first, then `#line 1`, so a
 * compile error's line numbers are the original source's. */
static const char s_head[] =
    "#define isinf(x) ((asuint(x) & 0x7fffffffu) == 0x7f800000u)\n"
    "#define isfinite(x) ((asuint(x) & 0x7f800000u) != 0x7f800000u)\n"
    "#line 1\n";

static char *rewrite_source(const void *data, size_t len, size_t *out_len)
{
    static const char from[] = "precise float luma(", to[] = "float luma(";
    size_t nh = sizeof s_head - 1, cut = sizeof from - sizeof to;
    char *s = malloc(nh + len + 1), *p;
    if (!s)
        return NULL;
    memcpy(s, s_head, nh);
    memcpy(s + nh, data, len);
    s[nh + len] = 0;
    *out_len = nh + len;
    for (p = strstr(s + nh, from); p; p = strstr(p, from)) {
        memmove(p, p + cut, strlen(p + cut) + 1);
        *out_len -= cut;
    }
    return s;
}

#define BW_E_NOINTERFACE  ((int32_t)0x80004002)
#define BW_E_OUTOFMEMORY  ((int32_t)0x8007000E)
#define BW_E_NOTIMPL      ((int32_t)0x80004001)
#define BW_E_INVALIDARG   ((int32_t)0x80070057)

static int32_t blob_qi(struct bw_blob *b, const void *iid, void **out)
{
    (void)b; (void)iid;
    if (out)
        *out = NULL;
    return BW_E_NOINTERFACE;
}

static uint32_t blob_addref(struct bw_blob *b)
{
    return __atomic_add_fetch(&b->refs, 1, __ATOMIC_ACQ_REL);
}

static uint32_t blob_release(struct bw_blob *b)
{
    uint32_t n = __atomic_sub_fetch(&b->refs, 1, __ATOMIC_ACQ_REL);
    if (!n)
        free(b);
    return n;
}

static void *blob_ptr(struct bw_blob *b) { return b->data; }
static size_t blob_size(struct bw_blob *b) { return b->size; }

static const struct bw_blob_vtbl s_blob_vtbl = {
    blob_qi, blob_addref, blob_release, blob_ptr, blob_size
};

/* A copy of vkd3d's blob in one of ours; vkd3d's is released. NULL in, NULL
 * out; NULL also when memory runs out (the copy is then lost). */
static struct bw_blob *blob_take(struct vk_blob *v)
{
    struct bw_blob *b;
    size_t n;
    if (!v)
        return NULL;
    n = v->vtbl->GetBufferSize(v);
    b = malloc(sizeof *b + n);
    if (b) {
        b->vtbl = &s_blob_vtbl;
        b->refs = 1;
        b->size = n;
        memcpy(b->data, v->vtbl->GetBufferPointer(v), n);
    }
    v->vtbl->Release(v);
    return b;
}

/* Declared in src/linux/include/d3dcompiler.h with DXVK's types; the same
 * argument layout here in plain C types. */
int32_t bw_D3DCompile(const void *data, size_t data_size, const char *filename,
                      const void *defines, void *include, const char *entrypoint,
                      const char *target, uint32_t sflags, uint32_t eflags,
                      struct bw_blob **shader, struct bw_blob **error_messages);

int32_t bw_D3DCompile(const void *data, size_t data_size, const char *filename,
                      const void *defines, void *include, const char *entrypoint,
                      const char *target, uint32_t sflags, uint32_t eflags,
                      struct bw_blob **shader, struct bw_blob **error_messages)
{
    struct vk_blob *vs = NULL, *ve = NULL;
    char *src;
    size_t src_len;
    int32_t hr;
    if (shader)
        *shader = NULL;
    if (error_messages)
        *error_messages = NULL;
    if (include)
        return BW_E_NOTIMPL;    /* an ID3DInclude would need its methods bridged too */
    if (!data)
        return BW_E_INVALIDARG;
    if (!(src = rewrite_source(data, data_size, &src_len)))
        return BW_E_OUTOFMEMORY;
    hr = D3DCompile(src, src_len, filename, defines, NULL, entrypoint, target, sflags,
                    eflags, shader ? &vs : NULL, &ve);
    free(src);
    if (shader) {
        *shader = blob_take(vs);
        if (vs && !*shader && hr >= 0)
            hr = BW_E_OUTOFMEMORY;
    } else if (vs) {
        vs->vtbl->Release(vs);
    }
    if (error_messages)
        *error_messages = blob_take(ve);
    else if (ve)
        ve->vtbl->Release(ve);
    return hr;
}

/* The file vkd3d-utils was loaded from (the shader cache's compiler tag,
 * bw_linux_compat.h), and its identity, "size:mtime" (the warm-up's record,
 * bw_host_linux.c). NULL / 0 when unknown. */
const char *bw_vkd3d_library_path(void)
{
    static char path[4096];
    Dl_info info;
    if (!path[0] && dladdr((void *)D3DCompile, &info) && info.dli_fname && info.dli_fname[0])
        snprintf(path, sizeof path, "%s", info.dli_fname);
    return path[0] ? path : NULL;
}

int bw_vkd3d_identity(char *out, size_t n)
{
    const char *p = bw_vkd3d_library_path();
    struct stat st;
    if (!out || !n || !p || stat(p, &st) != 0)
        return 0;
    return snprintf(out, n, "%lld:%lld", (long long)st.st_size, (long long)st.st_mtime) > 0;
}
