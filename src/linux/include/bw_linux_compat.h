/* bw_linux_compat.h - Win32 names this project uses that the toolkit's
 * platform layer (platform/win32_compat.h) does not provide (linux-port
 * branch).
 *
 * Force-included into every C file (through bw_linux_predef.h), before the
 * file's own includes, because toolkit-style files reach the Win32 vocabulary
 * through platform/xbox_winnt.h rather than windows.h. So this header:
 *   - includes no system header (a file's own #define _GNU_SOURCE must still
 *     come first), and spells its types with the compiler's built-in macros
 *     (__INT64_TYPE__ is int64_t, the toolkit's LONGLONG/LONG64);
 *   - maps functions that take Win32 types, by macro, onto bw_linux_*
 *     functions declared with void * (bodies: src/linux/bw_linux_compat.c).
 */
#ifndef BW_LINUX_COMPAT_H
#define BW_LINUX_COMPAT_H

#ifndef _WIN32

#ifdef __cplusplus
extern "C" {
#endif

typedef __UINT64_TYPE__ DWORD64, *PDWORD64;
typedef long long (*FARPROC)(void);     /* as Windows: a function pointer callers cast */

/* ---- the CRT's MSVC spellings ------------------------------------------- */
#define _snprintf snprintf
#define _vsnprintf vsnprintf

/* ---- 64-bit interlocked operations (the toolkit has the 32-bit ones) ----- */
/* Full barriers, as on Windows. */
static inline __INT64_TYPE__ InterlockedIncrement64(volatile __INT64_TYPE__ *p)
{
    return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST);
}
static inline __INT64_TYPE__ InterlockedDecrement64(volatile __INT64_TYPE__ *p)
{
    return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST);
}
static inline __INT64_TYPE__ InterlockedAdd64(volatile __INT64_TYPE__ *p, __INT64_TYPE__ v)
{
    return __atomic_add_fetch(p, v, __ATOMIC_SEQ_CST);      /* the new value */
}
static inline __INT64_TYPE__ InterlockedExchangeAdd64(volatile __INT64_TYPE__ *p, __INT64_TYPE__ v)
{
    return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST);      /* the old value */
}
static inline __INT64_TYPE__ InterlockedExchange64(volatile __INT64_TYPE__ *p, __INT64_TYPE__ v)
{
    return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST);
}

/* ---- structured exception handling --------------------------------------
 * There is no __try/__except in GCC. The guarded block runs unguarded: a
 * fault in it ends the program instead of being skipped. Used by test aids
 * (bw_framelog.c, bw_apu_hot.c) and by the DSP thread's frame guard
 * (bw_apu_xdsp.c, bw_dsp_fast.c). TODO(linux): a sigsetjmp-based guard for
 * the DSP thread. */
#define __try if (1)
#define __except(...) else if (0)
#define GetExceptionCode() 0u

/* ---- SRW locks: what the toolkit's set lacks ----------------------------- */
int bw_linux_sleep_cv_srw(void *cv, void *lock, unsigned ms, unsigned flags);
#define SleepConditionVariableSRW(cv, lock, ms, flags) \
    bw_linux_sleep_cv_srw((void *)(cv), (void *)(lock), (unsigned)(ms), (unsigned)(flags))
#ifndef CONDITION_VARIABLE_LOCKMODE_SHARED
#define CONDITION_VARIABLE_LOCKMODE_SHARED 0x1
#endif
int bw_linux_try_srw_exclusive(void *lock);
#define TryAcquireSRWLockExclusive(lock) bw_linux_try_srw_exclusive((void *)(lock))

/* ---- CPU times (FILETIME: 100 ns units) ---------------------------------
 * The calling thread's and process's, whatever handle is passed: the only
 * callers (ohci.c's latency counters) ask for their own. */
int bw_linux_thread_times(void *creation, void *exit, void *kernel, void *user);
int bw_linux_process_times(void *creation, void *exit, void *kernel, void *user);
#define GetThreadTimes(h, c, e, k, u) \
    ((void)(h), bw_linux_thread_times((void *)(c), (void *)(e), (void *)(k), (void *)(u)))
#define GetProcessTimes(h, c, e, k, u) \
    ((void)(h), bw_linux_process_times((void *)(c), (void *)(e), (void *)(k), (void *)(u)))

/* ---- timers -------------------------------------------------------------
 * The toolkit has CreateWaitableTimerW (its timers are precise as they are);
 * flag bit 0 is CREATE_WAITABLE_TIMER_MANUAL_RESET, the access is unused. */
#define CreateWaitableTimerExW(sa, name, flags, access) \
    CreateWaitableTimerW((sa), ((flags) & 1) ? 1 : 0, (name))

/* ---- files -------------------------------------------------------------- */
unsigned bw_linux_file_attributes(const char *path);
#define GetFileAttributesA(path) bw_linux_file_attributes(path)
#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#endif
int bw_linux_create_directory(const char *path);     /* 1 made, 0 not (errno) */
#define CreateDirectoryA(path, sa) ((void)(sa), bw_linux_create_directory(path))
/* Real functions, spelled exactly as recomp_manual.c declares them itself
 * (it cannot include windows.h), so both declarations agree. */
int DeleteFileA(const char *name);
int MoveFileExA(const char *from, const char *to, unsigned long flags);
#ifndef MOVEFILE_REPLACE_EXISTING
#define MOVEFILE_REPLACE_EXISTING 0x1
#endif

/* ---- the C library's Microsoft names ------------------------------------- */
#define _strtoui64 strtoull
#define _strtoi64  strtoll

/* ---- the environment ---------------------------------------------------- */
#define _putenv_s(name, value) (setenv((name), (value), 1) == 0 ? 0 : -1)

/* ---- modules ------------------------------------------------------------
 * No Windows DLLs to look into: every lookup fails, and the optional features
 * that use one (a newer API, a vendor's switch) stay off. But for one:
 * d3dcompiler_47.dll is vkd3d-utils here (bw_vkd3d_bridge.c), whose file the
 * shader cache tags its entries with (src/gpu/bw_pscache.c: a new compiler
 * misses); GetProcAddress on it still finds nothing. */
void *bw_linux_module_handle_w(const void *name);     /* name: a wide string */
#define GetModuleHandleA(name) ((void)(name), (HMODULE)0)
#define GetModuleHandleW(name) ((HMODULE)bw_linux_module_handle_w(name))
#define GetModuleHandle(name)  ((void)(name), (HMODULE)0)
#ifndef SW_SHOW
#define SW_SHOW 5
#endif
#define GetProcAddress(mod, name) ((void)(mod), (void)(name), (FARPROC)0)
#define LoadLibraryA(name) ((void)(name), (HMODULE)0)
#define LoadLibraryW(name) ((void)(name), (HMODULE)0)
/* nothing here allocates with LocalAlloc, so nothing reaches this */
#define LocalFree(mem) ((void)(mem), (void *)0)
/* The program's own path (/proc/self/exe), whatever module is named: the
 * callers ask for the executable's. The length written, 0 on failure. */
unsigned bw_linux_module_file_name(char *buf, unsigned n);
#define GetModuleFileNameA(mod, buf, n) ((void)(mod), bw_linux_module_file_name((buf), (unsigned)(n)))

/* ---- COM: nothing to start on Linux ------------------------------------- */
#define CoInitializeEx(reserved, model) ((void)(reserved), 0)
#define CoUninitialize() ((void)0)
#ifndef COINIT_MULTITHREADED
#define COINIT_MULTITHREADED 0
#endif

/* ---- MSVC's interlocked intrinsics (intrin.h), any operand width ---------- */
#define _InterlockedIncrement(p)  __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define _InterlockedDecrement(p)  __atomic_sub_fetch((p), 1, __ATOMIC_SEQ_CST)
#define _InterlockedCompareExchange(p, x, c) __extension__ ({                   \
        __typeof__(+*(p)) bw_ice_c = (c);                                   \
        __atomic_compare_exchange_n((p), &bw_ice_c, (x), 0,                 \
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);    \
        bw_ice_c; })

/* ---- memory and access constants the toolkit does not spell -------------- */
#ifndef PAGE_EXECUTE_WRITECOPY
#define PAGE_EXECUTE_WRITECOPY 0x80u
#endif
#ifndef PAGE_GUARD
#define PAGE_GUARD             0x100u   /* never set here: the toolkit's VirtualQuery
                                           reports no guard pages */
#endif
#ifndef THREAD_ALL_ACCESS
#define THREAD_ALL_ACCESS      0x001FFFFFu
#endif

/* ---- the CPU ------------------------------------------------------------ */
#define MemoryBarrier() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#define YieldProcessor() __builtin_ia32_pause()
/* x86 keeps its instruction cache coherent with stores. */
#define FlushInstructionCache(process, base, size) ((void)(process), (void)(base), (void)(size), 1)

/* ---- x64 unwind tables (the DSP JIT's, bw_dsp_jit.inc) -------------------
 * The JIT is off on Linux (bw_dsp_jit.inc jit_wanted): it emits the Windows
 * x64 calling convention. These only let it compile. */
typedef struct { unsigned BeginAddress, EndAddress, UnwindData; } RUNTIME_FUNCTION, *PRUNTIME_FUNCTION;
#define RtlInstallFunctionTableCallback(...) 0
#define RtlAddFunctionTable(...) 0
#define RtlDeleteFunctionTable(...) 0
#ifndef CALLBACK
#define CALLBACK
#endif

#ifdef __cplusplus
}
#endif

#endif /* !_WIN32 */

#endif
