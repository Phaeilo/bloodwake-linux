/* bw_linux_win32.h - Win32 names this project uses beyond the toolkit's
 * subset that need the Win32 types (linux-port branch). Included at the end
 * of the windows.h stand-in; the ones that need no types are in
 * bw_linux_compat.h (force-included). Bodies in src/linux/bw_linux_compat.c.
 *
 * Paths: this project builds its paths as Windows does, wide (wchar_t, which
 * is DXVK's WCHAR here) and with backslashes. The wide file functions below
 * take such a path and convert it at the boundary: to UTF-8, each '\' to '/'.
 */
#ifndef BW_LINUX_WIN32_H
#define BW_LINUX_WIN32_H

#include <stdio.h>
#include <wchar.h>

/* ---- paths -------------------------------------------------------------- */
/* A wide Windows path as a UTF-8 Linux path in out (n bytes, always ended).
 * Returns out. */
char *bw_linux_wpath(const wchar_t *w, char *out, size_t n);
/* The same for a narrow path: '\' to '/'. */
char *bw_linux_path(const char *p, char *out, size_t n);

/* fopen, narrow, converts its path the same way (the toolkit's CreateFileA
 * does too). stdio.h is in already, so its own declaration is untouched. */
FILE *bw_linux_fopen(const char *path, const char *mode);
#define fopen(path, mode) bw_linux_fopen((path), (mode))

void *bw_linux_wfopen(const wchar_t *path, const wchar_t *mode);
#define _wfopen(path, mode) ((FILE *)bw_linux_wfopen((path), (mode)))

/* MSVC's _snwprintf is C's swprintf, but for one case: it does not end a
 * string that fills the buffer. Every caller here sizes its buffer for the
 * whole string, so the difference never shows. (glibc's wide printf reads a
 * plain %s as a narrow string, as Windows' %hs does; %hs works too.) */
#define _snwprintf swprintf

/* ---- strings ------------------------------------------------------------ */
/* This project converts its own wide strings (wchar_t: paths, DXGI's
 * adapter names), never the guest's 16-bit ones: these take wchar_t, where
 * the toolkit's take its 16-bit WCHAR. UTF-8 only (every caller passes
 * CP_UTF8); flags, default char ignored. Windows' results: the length
 * written, the ending included for -1, or the size needed for n == 0. */
#ifdef BW_LINUX_DXVK_TYPES    /* the game's files, where WCHAR is wchar_t */
int bw_linux_wide_to_utf8(const wchar_t *w, int wn, char *out, int n);
int bw_linux_utf8_to_wide(const char *s, int sn, wchar_t *out, int n);
#undef WideCharToMultiByte
#undef MultiByteToWideChar
#define WideCharToMultiByte(cp, fl, w, wn, out, n, def, used) \
    ((void)(cp), (void)(fl), (void)(def), (void)(used), bw_linux_wide_to_utf8((w), (wn), (out), (n)))
#define MultiByteToWideChar(cp, fl, s, sn, out, n) \
    ((void)(cp), (void)(fl), bw_linux_utf8_to_wide((s), (sn), (out), (n)))
#endif

/* ---- message boxes -------------------------------------------------------- */
/* SDL's message box (and stderr), for the few errors the game shows before
 * it exits; OK only, so the answer is IDOK. */
#ifndef MB_SETFOREGROUND
#define MB_SETFOREGROUND 0x00010000u
#endif
#ifndef MB_TOPMOST
#define MB_TOPMOST       0x00040000u
#endif
#ifndef IDOK
#define IDOK 1
#endif
int bw_linux_message_box(const char *text, const char *caption, unsigned type);
int bw_linux_message_box_w(const wchar_t *text, const wchar_t *caption, unsigned type);
#undef MessageBoxA
#undef MessageBoxW
#define MessageBoxA(owner, text, caption, type) ((void)(owner), bw_linux_message_box((text), (caption), (type)))
#define MessageBoxW(owner, text, caption, type) ((void)(owner), bw_linux_message_box_w((text), (caption), (type)))

/* ---- time --------------------------------------------------------------- */
void bw_linux_system_time_ft(FILETIME *ft);    /* now, 100 ns since 1601 (UTC) */
#define GetSystemTimePreciseAsFileTime(ft) bw_linux_system_time_ft(ft)
#define GetSystemTimeAsFileTime(ft)        bw_linux_system_time_ft(ft)
/* The thread's CPU time in nanoseconds for its cycle count: both only count
 * up and are only compared with themselves, or calibrated against QPC. */
BOOL bw_linux_thread_cycle_time(HANDLE thread, ULONG64 *cycles);
#define QueryThreadCycleTime(thread, cycles) bw_linux_thread_cycle_time((thread), (cycles))

/* ---- the system --------------------------------------------------------- */
typedef struct _SYSTEM_INFO {
    WORD      wProcessorArchitecture;
    WORD      wReserved;
    DWORD     dwPageSize;
    LPVOID    lpMinimumApplicationAddress;
    LPVOID    lpMaximumApplicationAddress;
    DWORD_PTR dwActiveProcessorMask;
    DWORD     dwNumberOfProcessors;
    DWORD     dwProcessorType;
    DWORD     dwAllocationGranularity;
    WORD      wProcessorLevel;
    WORD      wProcessorRevision;
} SYSTEM_INFO, *LPSYSTEM_INFO;
void GetSystemInfo(LPSYSTEM_INFO si);

/* ---- file attributes ---------------------------------------------------- */
typedef enum _GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard } GET_FILEEX_INFO_LEVELS;
typedef struct _WIN32_FILE_ATTRIBUTE_DATA {
    DWORD    dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD    nFileSizeHigh;
    DWORD    nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA, *LPWIN32_FILE_ATTRIBUTE_DATA;
BOOL bw_linux_file_attributes_ex(const char *utf8_path, WIN32_FILE_ATTRIBUTE_DATA *fa);
#define GetFileAttributesExA(path, level, fa) \
    ((void)(level), bw_linux_file_attributes_ex(bw_linux_path((path), (char[4096]){0}, 4096), (fa)))
#define GetFileAttributesExW(path, level, fa) \
    ((void)(level), bw_linux_file_attributes_ex(bw_linux_wpath((path), (char[4096]){0}, 4096), (fa)))

/* ---- windows and monitors (src/linux/bw_linux_window.c) ------------------
 * The game's window is SDL's: an HWND here is the SDL_Window * that the
 * framebuffer window (carried fb_present_sdl.c) made, and DXVK presents to.
 * An HMONITOR is SDL's display index + 1. Only what this project calls. */
#ifdef BW_LINUX_DXVK_TYPES
typedef struct tagMONITORINFO {
    DWORD cbSize;
    RECT  rcMonitor;
    RECT  rcWork;
    DWORD dwFlags;
} MONITORINFO, *LPMONITORINFO;
typedef struct tagMONITORINFOEXA {     /* MONITORINFO's fields, then the name, as in C */
    DWORD   cbSize;
    RECT    rcMonitor;
    RECT    rcWork;
    DWORD   dwFlags;
    char    szDevice[32];
} MONITORINFOEXA;
typedef struct tagMONITORINFOEXW {
    DWORD   cbSize;
    RECT    rcMonitor;
    RECT    rcWork;
    DWORD   dwFlags;
    wchar_t szDevice[32];
} MONITORINFOEXW;
#define MONITORINFOF_PRIMARY     0x1u
#define MONITOR_DEFAULTTONULL    0x0u
#define MONITOR_DEFAULTTOPRIMARY 0x1u
#define MONITOR_DEFAULTTONEAREST 0x2u

/* The fields this project reads; nothing hands one to a real Windows. */
typedef struct _devicemodeA {
    WORD  dmSize;
    WORD  dmDriverExtra;
    DWORD dmFields;
    DWORD dmBitsPerPel;
    DWORD dmPelsWidth;
    DWORD dmPelsHeight;
    DWORD dmDisplayFrequency;
} DEVMODEA;
#define ENUM_CURRENT_SETTINGS ((DWORD)-1)

BOOL     IsWindow(HWND h);
BOOL     GetClientRect(HWND h, RECT *r);
BOOL     GetWindowRect(HWND h, RECT *r);
HMONITOR MonitorFromWindow(HWND h, DWORD flags);
HMONITOR MonitorFromPoint(POINT pt, DWORD flags);
BOOL     bw_linux_monitor_info(HMONITOR m, MONITORINFO *mi, int wide);
#define GetMonitorInfoA(m, mi) bw_linux_monitor_info((m), (mi), 0)
#define GetMonitorInfoW(m, mi) bw_linux_monitor_info((m), (mi), 1)
/* dev: NULL or a GetMonitorInfoA szDevice ("\\.\DISPLAY<n>") */
BOOL     EnumDisplaySettingsA(const char *dev, DWORD mode, DEVMODEA *dm);
/* Only WM_CLOSE, to the game's window: SDL's quit, the window's own exit. */
#ifndef WM_CLOSE
#define WM_CLOSE 0x0010u
#endif
BOOL     PostMessageA(HWND h, UINT msg, WPARAM wp, LPARAM lp);
#endif

/* ---- wide files (src/linux/bw_linux_files.c) -----------------------------
 * The game's own wide paths (wchar_t), converted as above. Windows' results
 * and error codes, as far as the callers read them. */
#ifdef BW_LINUX_DXVK_TYPES
typedef struct _WIN32_FIND_DATAW {
    DWORD    dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD    nFileSizeHigh;
    DWORD    nFileSizeLow;
    DWORD    dwReserved0;
    DWORD    dwReserved1;
    wchar_t  cFileName[MAX_PATH];
    wchar_t  cAlternateFileName[14];
} WIN32_FIND_DATAW, *LPWIN32_FIND_DATAW;
/* pattern: a folder, then a last part that may hold * and ? */
HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *fd);
BOOL   FindNextFileW(HANDLE h, WIN32_FIND_DATAW *fd);
BOOL   FindClose(HANDLE h);
DWORD  GetFileAttributesW(const wchar_t *path);
BOOL   SetFileAttributesW(const wchar_t *path, DWORD attrs);   /* no read-only bit here: TRUE */
BOOL   DeleteFileW(const wchar_t *path);
BOOL   CreateDirectoryW(const wchar_t *path, void *sa);
BOOL   RemoveDirectoryW(const wchar_t *path);
BOOL   CopyFileW(const wchar_t *from, const wchar_t *to, BOOL fail_if_exists);
BOOL   MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags);
#define MoveFileW(from, to) MoveFileExW((from), (to), 0)
/* The variable's value in buf (n wide characters): its length, or the size
 * needed when it does not fit, or 0 (ERROR_ENVVAR_NOT_FOUND) when unset. */
DWORD  GetEnvironmentVariableW(const wchar_t *name, wchar_t *buf, DWORD n);
/* Sets it for this process; the value is taken as a path ('\' to '/'):
 * the one caller hands the toolkit its save folder (RECOMP_SAVE_DIR). */
int    _wputenv_s(const wchar_t *name, const wchar_t *value);
#define _wcsicmp wcscasecmp
#endif
/* The narrow one, the same way: the length, the size needed, or 0 unset. */
DWORD  GetEnvironmentVariableA(const char *name, char *buf, DWORD n);
char *_strlwr(char *s);
#ifndef FILE_ATTRIBUTE_NORMAL
#define FILE_ATTRIBUTE_NORMAL 0x80u
#endif

/* The environment as one block, Windows' way: NAME=value strings, each
 * ended, then an empty one. Freed with FreeEnvironmentStringsA. */
typedef char *LPCH;
LPCH GetEnvironmentStringsA(void);
BOOL FreeEnvironmentStringsA(LPCH block);

/* The process's command line, as one string (/proc/self/cmdline). */
char *GetCommandLineA(void);

/* The wide module lookups: like the narrow ones, no Windows DLLs (but
 * d3dcompiler_47.dll's stand-in, bw_linux_compat.h). */
unsigned bw_linux_module_file_name_w(wchar_t *buf, unsigned n);
unsigned bw_linux_module_file_name_w_of(HMODULE mod, wchar_t *buf, unsigned n);
#define GetModuleFileNameW(mod, buf, n) bw_linux_module_file_name_w_of((mod), (buf), (unsigned)(n))

/* SetErrorMode, _set_abort_behavior, SetUnhandledExceptionFilter (main.c, an
 * unattended run):
 * accepted, nothing done. On Linux the fault handler (src/linux/
 * bw_main_fault.inc) ends an unattended run with its evidence instead. */
#define SEM_FAILCRITICALERRORS  0x0001
#define SEM_NOGPFAULTERRORBOX   0x0002
#define SEM_NOOPENFILEERRORBOX  0x8000
typedef LONG (*LPTOP_LEVEL_EXCEPTION_FILTER)(PEXCEPTION_POINTERS info);
#define _WRITE_ABORT_MSG        0x1
#define _CALL_REPORTFAULT       0x2
static inline UINT SetErrorMode(UINT mode) { (void)mode; return 0; }
static inline unsigned _set_abort_behavior(unsigned flags, unsigned mask)
{
    (void)flags; (void)mask;
    return 0;
}
static inline LPTOP_LEVEL_EXCEPTION_FILTER
SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) { (void)filter; return NULL; }

/* The process token (bw_d3d11.c's BW_TEST_GPUPRIO=<n>:priv test aid): Linux
 * has none, so it can't be opened (ERROR_CALL_NOT_IMPLEMENTED), as the test
 * aid then reports. (The LUID is this file's own: DXVK's may not be in yet.) */
#define TOKEN_QUERY             0x0008
#define TOKEN_ADJUST_PRIVILEGES 0x0020
#define SE_PRIVILEGE_ENABLED    0x00000002L
#define ERROR_NOT_ALL_ASSIGNED  1300L
typedef struct { DWORD LowPart; LONG HighPart; } bw_linux_luid;
typedef struct { bw_linux_luid Luid; DWORD Attributes; } bw_linux_luid_attr;
typedef struct { DWORD PrivilegeCount; bw_linux_luid_attr Privileges[1]; } TOKEN_PRIVILEGES;
static inline BOOL OpenProcessToken(HANDLE process, DWORD access, HANDLE *token)
{
    (void)process; (void)access;
    *token = NULL;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}
static inline BOOL LookupPrivilegeValueA(const char *system, const char *name, void *luid)
{
    (void)system; (void)name; (void)luid;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}
static inline BOOL AdjustTokenPrivileges(HANDLE token, BOOL all, TOKEN_PRIVILEGES *tp, DWORD n,
                                         TOKEN_PRIVILEGES *prev, DWORD *got)
{
    (void)token; (void)all; (void)tp; (void)n; (void)prev; (void)got;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

#endif
