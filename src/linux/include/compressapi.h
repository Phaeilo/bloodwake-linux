/* compressapi.h - the Linux build's stand-in (linux-port branch).
 *
 * Windows' XPRESS compression, used only by test aids (the DSP trace,
 * BW_DSP_TRACE; the frame capture, BW_GFXCAP). Unavailable here: creating a
 * compressor fails, and those aids then store their data uncompressed. A
 * capture compressed on Windows cannot be read on Linux.
 */
#ifndef BW_LINUX_COMPRESSAPI_H
#define BW_LINUX_COMPRESSAPI_H

#include <windows.h>

typedef void *COMPRESSOR_HANDLE, **PCOMPRESSOR_HANDLE;
typedef void *DECOMPRESSOR_HANDLE, **PDECOMPRESSOR_HANDLE;
#define COMPRESS_ALGORITHM_XPRESS_HUFF 4

static inline BOOL CreateCompressor(DWORD alg, void *routines, PCOMPRESSOR_HANDLE h)
{
    (void)alg; (void)routines;
    *h = NULL;
    return FALSE;
}
static inline BOOL CreateDecompressor(DWORD alg, void *routines, PDECOMPRESSOR_HANDLE h)
{
    (void)alg; (void)routines;
    *h = NULL;
    return FALSE;
}
static inline BOOL CloseCompressor(COMPRESSOR_HANDLE h) { (void)h; return TRUE; }
static inline BOOL CloseDecompressor(DECOMPRESSOR_HANDLE h) { (void)h; return TRUE; }
static inline BOOL Compress(COMPRESSOR_HANDLE h, const void *in, SIZE_T n, void *out, SIZE_T cap,
                            SIZE_T *got)
{
    (void)h; (void)in; (void)n; (void)out; (void)cap;
    *got = 0;
    return FALSE;
}
static inline BOOL Decompress(DECOMPRESSOR_HANDLE h, const void *in, SIZE_T n, void *out,
                              SIZE_T cap, SIZE_T *got)
{
    (void)h; (void)in; (void)n; (void)out; (void)cap;
    *got = 0;
    return FALSE;
}

#endif
