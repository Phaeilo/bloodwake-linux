/* bw_linux_compat.c - bodies for bw_linux_compat.h (linux-port branch). */
#define _GNU_SOURCE
#include <windows.h>

#include <SDL.h>
#include <errno.h>
#include <stdlib.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <stdint.h>
#include <wchar.h>

/* GetFileAttributesA: only asked whether a path exists (test aids' start
 * files) and whether it is a folder. */
unsigned bw_linux_file_attributes(const char *path)
{
    struct stat st;
    char lp[4096];
    if (!path || stat(bw_linux_path(path, lp, sizeof lp), &st) != 0)
        return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? 0x10u /* FILE_ATTRIBUTE_DIRECTORY */
                               : 0x80u /* FILE_ATTRIBUTE_NORMAL */;
}

/* CreateDirectoryA: as Windows, fails (ERROR_ALREADY_EXISTS) on an existing
 * folder. */
int bw_linux_create_directory(const char *path)
{
    char lp[4096];
    if (mkdir(bw_linux_path(path, lp, sizeof lp), 0755) == 0)
        return 1;
    SetLastError(errno == EEXIST ? 183 /* ERROR_ALREADY_EXISTS */ : 3 /* ERROR_PATH_NOT_FOUND */);
    return 0;
}

unsigned bw_linux_module_file_name(char *buf, unsigned n)
{
    ssize_t got;
    if (!buf || !n)
        return 0;
    got = readlink("/proc/self/exe", buf, n - 1);
    if (got <= 0) {
        buf[0] = 0;
        return 0;
    }
    buf[got] = 0;
    return (unsigned)got;
}

int DeleteFileA(const char *name)
{
    char lp[4096];
    if (unlink(bw_linux_path(name, lp, sizeof lp)) == 0)
        return 1;
    SetLastError(errno == ENOENT ? 2 /* ERROR_FILE_NOT_FOUND */ : 5 /* ERROR_ACCESS_DENIED */);
    return 0;
}

/* MoveFileExA: rename(2) replaces an existing file, so without
 * MOVEFILE_REPLACE_EXISTING an existing target is refused first, as on
 * Windows. Within one file system, which is all the callers need. */
int MoveFileExA(const char *from, const char *to, unsigned long flags)
{
    struct stat st;
    char lf[4096], lt[4096];
    bw_linux_path(from, lf, sizeof lf);
    bw_linux_path(to, lt, sizeof lt);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && stat(lt, &st) == 0) {
        SetLastError(183);                      /* ERROR_ALREADY_EXISTS */
        return 0;
    }
    if (rename(lf, lt) == 0)
        return 1;
    SetLastError(errno == ENOENT ? 2 : 5);
    return 0;
}

/* TryAcquireSRWLockExclusive: the toolkit's SRW lock is a pthread rwlock made
 * on first use (lock->Ptr). One nobody has used yet is free: taking it the
 * ordinary way makes it, without waiting. */
int bw_linux_try_srw_exclusive(void *lockp)
{
    PSRWLOCK lock = (PSRWLOCK)lockp;
    if (!lock->Ptr) {
        AcquireSRWLockExclusive(lock);
        return 1;
    }
    return pthread_rwlock_trywrlock((pthread_rwlock_t *)lock->Ptr) == 0;
}

/* FILETIME from a duration in nanoseconds (100 ns units). */
static void ft_from_ns(void *ftp, unsigned long long ns)
{
    FILETIME *ft = (FILETIME *)ftp;
    unsigned long long t = ns / 100;
    if (!ft)
        return;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

static unsigned long long tv_ns(struct timeval tv)
{
    return (unsigned long long)tv.tv_sec * 1000000000ull + (unsigned long long)tv.tv_usec * 1000ull;
}

/* The calling thread's CPU time: user and system apart (RUSAGE_THREAD).
 * Creation and exit times are left zero: no caller reads them. */
int bw_linux_thread_times(void *creation, void *exitt, void *kernel, void *user)
{
    struct rusage ru;
    if (getrusage(RUSAGE_THREAD, &ru) != 0)
        return 0;
    ft_from_ns(creation, 0);
    ft_from_ns(exitt, 0);
    ft_from_ns(kernel, tv_ns(ru.ru_stime));
    ft_from_ns(user, tv_ns(ru.ru_utime));
    return 1;
}

int bw_linux_process_times(void *creation, void *exitt, void *kernel, void *user)
{
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return 0;
    ft_from_ns(creation, 0);
    ft_from_ns(exitt, 0);
    ft_from_ns(kernel, tv_ns(ru.ru_stime));
    ft_from_ns(user, tv_ns(ru.ru_utime));
    return 1;
}

/* SleepConditionVariableSRW on the toolkit's primitives: its SRW lock is a
 * pthread rwlock and its condition variable a pthread cond, both made on first
 * use, and a pthread cond cannot wait on an rwlock. So the wait takes a
 * mutex, s_cv_m, drops the SRW lock, and waits on the cond with that mutex.
 *
 * A wake must not land between the drop and the wait, or it is lost (the
 * sound's DSP thread, bw_apu_xdsp.c, hands off ~1500 frames a second this
 * way: each lost wake was a 5 ms stall, heard as a crackle). So every Wake
 * takes s_cv_m too: the toolkit's WakeConditionVariable and
 * WakeAllConditionVariable are wrapped at link time (-Wl,--wrap, linux.cmake)
 * by the two below. The cond is also made under s_cv_m, which closes the
 * toolkit's unlocked first-use race. An INFINITE wait still returns after a
 * 5 ms slice now and then (a spurious wake, which Windows allows; callers
 * re-check their condition), only as a safety net. */
static pthread_mutex_t s_cv_m = PTHREAD_MUTEX_INITIALIZER;

void __real_WakeConditionVariable(PCONDITION_VARIABLE cv);
void __real_WakeAllConditionVariable(PCONDITION_VARIABLE cv);
void __wrap_WakeConditionVariable(PCONDITION_VARIABLE cv);
void __wrap_WakeAllConditionVariable(PCONDITION_VARIABLE cv);

void __wrap_WakeConditionVariable(PCONDITION_VARIABLE cv)
{
    pthread_mutex_lock(&s_cv_m);
    __real_WakeConditionVariable(cv);
    pthread_mutex_unlock(&s_cv_m);
}

void __wrap_WakeAllConditionVariable(PCONDITION_VARIABLE cv)
{
    pthread_mutex_lock(&s_cv_m);
    __real_WakeAllConditionVariable(cv);
    pthread_mutex_unlock(&s_cv_m);
}

int bw_linux_sleep_cv_srw(void *cvp, void *lockp, unsigned ms, unsigned flags)
{
    PCONDITION_VARIABLE cv = (PCONDITION_VARIABLE)cvp;
    PSRWLOCK lock = (PSRWLOCK)lockp;
    const int shared = (flags & CONDITION_VARIABLE_LOCKMODE_SHARED) != 0;
    struct timespec now, end;
    int woken = 0;

    clock_gettime(CLOCK_REALTIME, &now);
    end = now;
    if (ms != INFINITE) {
        end.tv_sec += ms / 1000;
        end.tv_nsec += (long)(ms % 1000) * 1000000L;
        if (end.tv_nsec >= 1000000000L) {
            end.tv_sec++;
            end.tv_nsec -= 1000000000L;
        }
    }

    pthread_mutex_lock(&s_cv_m);
    if (!cv->Ptr)
        __real_WakeConditionVariable(cv);       /* the toolkit makes its cond */
    if (shared)
        ReleaseSRWLockShared(lock);
    else
        ReleaseSRWLockExclusive(lock);
    for (;;) {
        struct timespec slice;
        int rc;
        clock_gettime(CLOCK_REALTIME, &now);
        slice = now;
        slice.tv_nsec += 5000000L;
        if (slice.tv_nsec >= 1000000000L) {
            slice.tv_sec++;
            slice.tv_nsec -= 1000000000L;
        }
        if (ms != INFINITE && (slice.tv_sec > end.tv_sec
                               || (slice.tv_sec == end.tv_sec && slice.tv_nsec > end.tv_nsec)))
            slice = end;
        rc = pthread_cond_timedwait((pthread_cond_t *)cv->Ptr, &s_cv_m, &slice);
        if (rc == 0 || ms == INFINITE) {
            /* woken, or (INFINITE) a slice over: a spurious wake, so a missed
             * wake can never hang the caller, who re-checks its condition */
            woken = 1;
            break;
        }
        clock_gettime(CLOCK_REALTIME, &now);
        if (now.tv_sec > end.tv_sec || (now.tv_sec == end.tv_sec && now.tv_nsec >= end.tv_nsec))
            break;                              /* the timeout: FALSE, as on Windows */
    }
    pthread_mutex_unlock(&s_cv_m);
    if (shared)
        AcquireSRWLockShared(lock);
    else
        AcquireSRWLockExclusive(lock);
    if (!woken)
        SetLastError(WAIT_TIMEOUT);
    return woken;
}

/* ---- paths (bw_linux_win32.h) -------------------------------------------- */

char *bw_linux_path(const char *p, char *out, size_t n)
{
    size_t i;
    if (!out || !n)
        return out;
    for (i = 0; p && p[i] && i + 1 < n; i++)
        out[i] = p[i] == '\\' ? '/' : p[i];
    out[i] = 0;
    return out;
}

/* UTF-8 by hand: the C library's wcstombs follows the locale, which a game
 * does not set. A wchar_t is one code point here (UTF-32). */
char *bw_linux_wpath(const wchar_t *w, char *out, size_t n)
{
    size_t o = 0;
    if (!out || !n)
        return out;
    for (; w && *w; w++) {
        unsigned c = (unsigned)*w;
        unsigned char b[4];
        size_t k, len;
        if (c == '\\')
            c = '/';
        if (c < 0x80) {
            b[0] = (unsigned char)c; len = 1;
        } else if (c < 0x800) {
            b[0] = (unsigned char)(0xC0 | (c >> 6));
            b[1] = (unsigned char)(0x80 | (c & 0x3F)); len = 2;
        } else if (c < 0x10000) {
            b[0] = (unsigned char)(0xE0 | (c >> 12));
            b[1] = (unsigned char)(0x80 | ((c >> 6) & 0x3F));
            b[2] = (unsigned char)(0x80 | (c & 0x3F)); len = 3;
        } else {
            b[0] = (unsigned char)(0xF0 | ((c >> 18) & 0x07));
            b[1] = (unsigned char)(0x80 | ((c >> 12) & 0x3F));
            b[2] = (unsigned char)(0x80 | ((c >> 6) & 0x3F));
            b[3] = (unsigned char)(0x80 | (c & 0x3F)); len = 4;
        }
        if (o + len + 1 > n)
            break;
        for (k = 0; k < len; k++)
            out[o++] = (char)b[k];
    }
    out[o] = 0;
    return out;
}

/* The carried kernel_path.c: a path's components in the case they have on
 * disk (the disc's files are named in any case). */
void xbox_path_case_resolve(char *path);

void *bw_linux_wfopen(const wchar_t *path, const wchar_t *mode)
{
    char lp[4096], lm[16];
    if (!path || !mode)
        return NULL;
    bw_linux_wpath(mode, lm, sizeof lm);
    bw_linux_wpath(path, lp, sizeof lp);
    if (lp[0] == '/')
        xbox_path_case_resolve(lp);
    else {
        /* relative: resolved against the working folder */
        char abs[4096 + 512];
        if (getcwd(abs, 4096)) {
            size_t n = strlen(abs);
            snprintf(abs + n, sizeof abs - n, "/%s", lp);
            xbox_path_case_resolve(abs);
            snprintf(lp, sizeof lp, "%s", abs);
        }
    }
    return fopen(lp, lm);
}

/* d3dcompiler_47.dll's stand-in (bw_linux_compat.h): vkd3d-utils' file. */
#define BW_MODULE_D3DCOMPILER ((HMODULE)(uintptr_t)0xBD3DC047u)
const char *bw_vkd3d_library_path(void);       /* bw_vkd3d_bridge.c */

void *bw_linux_module_handle_w(const void *name)
{
    if (name && !wcscasecmp((const wchar_t *)name, L"d3dcompiler_47.dll") && bw_vkd3d_library_path())
        return (void *)BW_MODULE_D3DCOMPILER;
    return NULL;
}

unsigned bw_linux_module_file_name_w_of(HMODULE mod, wchar_t *buf, unsigned n)
{
    const char *p;
    size_t got;
    if (mod != BW_MODULE_D3DCOMPILER)
        return bw_linux_module_file_name_w(buf, n);
    if (!buf || !n)
        return 0;
    p = bw_vkd3d_library_path();
    got = p ? mbstowcs(buf, p, n - 1) : (size_t)-1;
    if (got == (size_t)-1)
        got = 0;
    buf[got] = 0;
    return (unsigned)got;
}

unsigned bw_linux_module_file_name_w(wchar_t *buf, unsigned n)
{
    char p[4096];
    size_t got;
    if (!buf || !n)
        return 0;
    if (!bw_linux_module_file_name(p, sizeof p)) {
        buf[0] = 0;
        return 0;
    }
    got = mbstowcs(buf, p, n - 1);              /* the path is ASCII in practice */
    if (got == (size_t)-1)
        got = 0;
    buf[got] = 0;
    return (unsigned)got;
}

/* ---- time ------------------------------------------------------------------ */

/* 1601-01-01 to 1970-01-01, in 100 ns units */
#define BW_FT_EPOCH 116444736000000000ull

void bw_linux_system_time_ft(FILETIME *ft)
{
    struct timespec ts;
    unsigned long long t;
    clock_gettime(CLOCK_REALTIME, &ts);
    t = BW_FT_EPOCH + (unsigned long long)ts.tv_sec * 10000000ull
        + (unsigned long long)ts.tv_nsec / 100;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}

/* ---- the system ------------------------------------------------------------- */

void GetSystemInfo(LPSYSTEM_INFO si)
{
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    long page = sysconf(_SC_PAGESIZE);
    memset(si, 0, sizeof *si);
    si->wProcessorArchitecture = 9;             /* PROCESSOR_ARCHITECTURE_AMD64 */
    si->dwPageSize = page > 0 ? (DWORD)page : 4096;
    si->dwAllocationGranularity = 65536;
    si->dwNumberOfProcessors = cpus > 0 ? (DWORD)cpus : 1;
    si->dwActiveProcessorMask = cpus >= 64 ? ~(DWORD_PTR)0 : (((DWORD_PTR)1 << si->dwNumberOfProcessors) - 1);
}

/* ---- file attributes ------------------------------------------------------- */

BOOL bw_linux_file_attributes_ex(const char *utf8_path, WIN32_FILE_ATTRIBUTE_DATA *fa)
{
    struct stat st;
    unsigned long long w;
    memset(fa, 0, sizeof *fa);
    if (stat(utf8_path, &st) != 0) {
        SetLastError(2);                        /* ERROR_FILE_NOT_FOUND */
        return FALSE;
    }
    fa->dwFileAttributes = S_ISDIR(st.st_mode) ? 0x10u : 0x80u;
    fa->nFileSizeHigh = (DWORD)((unsigned long long)st.st_size >> 32);
    fa->nFileSizeLow = (DWORD)st.st_size;
    w = BW_FT_EPOCH + (unsigned long long)st.st_mtim.tv_sec * 10000000ull
        + (unsigned long long)st.st_mtim.tv_nsec / 100;
    fa->ftLastWriteTime.dwLowDateTime = (DWORD)w;
    fa->ftLastWriteTime.dwHighDateTime = (DWORD)(w >> 32);
    fa->ftCreationTime = fa->ftLastAccessTime = fa->ftLastWriteTime;
    return TRUE;
}

#undef fopen
FILE *bw_linux_fopen(const char *path, const char *mode)
{
    char lp[4096];
    if (!path || !mode)
        return NULL;
    return fopen(bw_linux_path(path, lp, sizeof lp), mode);
}

/* ---- strings ---------------------------------------------------------------- */

static int utf8_put(unsigned c, char *b)
{
    if (c < 0x80) { b[0] = (char)c; return 1; }
    if (c < 0x800) {
        b[0] = (char)(0xC0 | (c >> 6)); b[1] = (char)(0x80 | (c & 0x3F)); return 2;
    }
    if (c < 0x10000) {
        b[0] = (char)(0xE0 | (c >> 12)); b[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        b[2] = (char)(0x80 | (c & 0x3F)); return 3;
    }
    b[0] = (char)(0xF0 | ((c >> 18) & 0x07)); b[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    b[2] = (char)(0x80 | ((c >> 6) & 0x3F)); b[3] = (char)(0x80 | (c & 0x3F)); return 4;
}

int bw_linux_wide_to_utf8(const wchar_t *w, int wn, char *out, int n)
{
    int i, o = 0;
    if (!w) {
        SetLastError(87);                       /* ERROR_INVALID_PARAMETER */
        return 0;
    }
    if (wn < 0)
        wn = (int)wcslen(w) + 1;                /* the ending too, as Windows */
    for (i = 0; i < wn; i++) {
        char b[4];
        int k, len = utf8_put((unsigned)w[i], b);
        if (n > 0) {
            if (o + len > n) {
                SetLastError(122);              /* ERROR_INSUFFICIENT_BUFFER */
                return 0;
            }
            for (k = 0; k < len; k++)
                out[o + k] = b[k];
        }
        o += len;
    }
    return o;
}

int bw_linux_utf8_to_wide(const char *s, int sn, wchar_t *out, int n)
{
    const unsigned char *p = (const unsigned char *)s;
    int i = 0, o = 0;
    if (!s) {
        SetLastError(87);
        return 0;
    }
    if (sn < 0)
        sn = (int)strlen(s) + 1;
    while (i < sn) {
        unsigned c = p[i], need = 0;
        if (c >= 0xF0) { c &= 0x07; need = 3; }
        else if (c >= 0xE0) { c &= 0x0F; need = 2; }
        else if (c >= 0xC0) { c &= 0x1F; need = 1; }
        else if (c >= 0x80) { c = 0xFFFD; }     /* a stray continuation byte */
        i++;
        while (need && i < sn && (p[i] & 0xC0) == 0x80) {
            c = (c << 6) | (p[i++] & 0x3F);
            need--;
        }
        if (need)
            c = 0xFFFD;
        if (n > 0) {
            if (o >= n) {
                SetLastError(122);
                return 0;
            }
            out[o] = (wchar_t)c;
        }
        o++;
    }
    return o;
}

/* ---- message boxes ------------------------------------------------------------ */

int bw_linux_message_box(const char *text, const char *caption, unsigned type)
{
    Uint32 fl = (type & 0xF0u) == 0x10u ? SDL_MESSAGEBOX_ERROR
              : (type & 0xF0u) == 0x30u ? SDL_MESSAGEBOX_WARNING
              : SDL_MESSAGEBOX_INFORMATION;
    fprintf(stderr, "[%s] %s\n", caption ? caption : "Blood Wake", text ? text : "");
    SDL_ShowSimpleMessageBox(fl, caption ? caption : "Blood Wake", text ? text : "", NULL);
    return IDOK;
}

int bw_linux_message_box_w(const wchar_t *text, const wchar_t *caption, unsigned type)
{
    char t[4096], c[256];
    t[0] = c[0] = 0;
    if (text && !bw_linux_wide_to_utf8(text, -1, t, sizeof t))
        t[0] = 0;
    if (caption && !bw_linux_wide_to_utf8(caption, -1, c, sizeof c))
        c[0] = 0;
    return bw_linux_message_box(t, c[0] ? c : NULL, type);
}

/* ---- the thread's cycles ------------------------------------------------------- */

BOOL bw_linux_thread_cycle_time(HANDLE thread, ULONG64 *cycles)
{
    struct timespec ts;
    (void)thread;           /* the callers ask for their own thread */
    if (!cycles || clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
        return FALSE;
    *cycles = (ULONG64)ts.tv_sec * 1000000000ull + (ULONG64)ts.tv_nsec;
    return TRUE;
}

/* ---- the environment as one block -------------------------------------------- */

extern char **environ;

LPCH GetEnvironmentStringsA(void)
{
    size_t n = 1, o = 0;
    char **e, *b;
    for (e = environ; e && *e; e++)
        n += strlen(*e) + 1;
    b = malloc(n);
    if (!b)
        return NULL;
    for (e = environ; e && *e; e++) {
        size_t len = strlen(*e) + 1;
        memcpy(b + o, *e, len);
        o += len;
    }
    b[o] = 0;
    return b;
}

BOOL FreeEnvironmentStringsA(LPCH block)
{
    free(block);
    return TRUE;
}

/* ---- dbghelp.h: address to symbol (dladdr) -------------------------------------- */
#include <dbghelp.h>
#include <dlfcn.h>

BOOL SymFromAddr(HANDLE proc, DWORD64 addr, DWORD64 *disp, SYMBOL_INFO *si)
{
    Dl_info di;
    size_t n;
    (void)proc;
    if (!si || !dladdr((void *)(uintptr_t)addr, &di) || !di.dli_sname)
        return FALSE;
    n = strlen(di.dli_sname);
    if (n > si->MaxNameLen)
        n = si->MaxNameLen;
    memcpy(si->Name, di.dli_sname, n);
    si->Name[n] = 0;
    si->NameLen = (ULONG)n;
    si->Address = (ULONG64)(uintptr_t)di.dli_saddr;
    si->ModBase = (ULONG64)(uintptr_t)di.dli_fbase;
    if (disp)
        *disp = addr - si->Address;
    return TRUE;
}

BOOL SymGetModuleInfo64(HANDLE proc, DWORD64 addr, IMAGEHLP_MODULE64 *mi)
{
    Dl_info di;
    const char *base;
    (void)proc;
    if (!mi || !dladdr((void *)(uintptr_t)addr, &di) || !di.dli_fname)
        return FALSE;
    base = strrchr(di.dli_fname, '/');
    base = base ? base + 1 : di.dli_fname;
    mi->BaseOfImage = (DWORD64)(uintptr_t)di.dli_fbase;
    snprintf(mi->ModuleName, sizeof mi->ModuleName, "%s", base);
    snprintf(mi->ImageName, sizeof mi->ImageName, "%s", di.dli_fname);
    snprintf(mi->LoadedImageName, sizeof mi->LoadedImageName, "%s", di.dli_fname);
    return TRUE;
}
