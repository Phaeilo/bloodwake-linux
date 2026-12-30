/* bw_linux_window.c - the User32 calls this project makes, on SDL
 * (linux-port branch). Declared in src/linux/include/bw_linux_win32.h.
 *
 * An HWND is the SDL_Window * of the game's window (carried
 * fb_present_sdl.c), which DXVK presents to; an HMONITOR is SDL's display
 * index + 1, so 0 stays "no monitor". A monitor's device name is Windows'
 * spelling, \\.\DISPLAY<n> (n = index + 1), so the logs and the settings that
 * name a display read as on Windows.
 *
 * In a boot of the play host (bw_remote.h) the game's window is the host's:
 * the HWND is a token, its client area the host window's size, and no
 * display is opened on this side (none may be reachable: sandboxing). */
#define _GNU_SOURCE
#include <windows.h>

#include <SDL.h>
#include <SDL_vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bw_remote.h"

BOOL IsWindow(HWND h)
{
    if (bw_remote_is_window(h))
        return TRUE;
    if (bw_remote_child())
        return FALSE;
    return h && SDL_GetWindowID((SDL_Window *)h) != 0;
}

/* The client area in the pixels the swap chain is made in (a HiDPI window's
 * drawable, not its logical size). */
BOOL GetClientRect(HWND h, RECT *r)
{
    int w = 0, hh = 0;
    if (!IsWindow(h) || !r)
        return FALSE;
    if (bw_remote_is_window(h)) {
        bw_remote_window_size(&w, &hh);
        r->left = r->top = 0;
        r->right = w;
        r->bottom = hh;
        return TRUE;
    }
    SDL_Vulkan_GetDrawableSize((SDL_Window *)h, &w, &hh);
    if (w <= 0 || hh <= 0)
        SDL_GetWindowSize((SDL_Window *)h, &w, &hh);
    r->left = r->top = 0;
    r->right = w;
    r->bottom = hh;
    return TRUE;
}

BOOL GetWindowRect(HWND h, RECT *r)
{
    int x = 0, y = 0, w = 0, hh = 0;
    if (!IsWindow(h) || !r)
        return FALSE;
    if (bw_remote_is_window(h))
        return GetClientRect(h, r);
    SDL_GetWindowPosition((SDL_Window *)h, &x, &y);
    SDL_GetWindowSize((SDL_Window *)h, &w, &hh);
    r->left = x;
    r->top = y;
    r->right = x + w;
    r->bottom = y + hh;
    return TRUE;
}

static int video_up(void)
{
    if (bw_remote_child())
        return 0;                       /* the host has the display */
    if (SDL_WasInit(SDL_INIT_VIDEO))
        return 1;
    return SDL_InitSubSystem(SDL_INIT_VIDEO) == 0;
}

static HMONITOR mon_of(int index)
{
    return index >= 0 ? (HMONITOR)(uintptr_t)(index + 1) : NULL;
}

/* A boot has no display: it sees one monitor, the one the host's window is
 * on, as the host described it (bw_remote.h); NULL if it didn't. */
static const struct bw_rm_shm *boot_display(void)
{
    const struct bw_rm_shm *m = bw_remote_child() ? bw_remote_shm() : NULL;
    return m && m->display_w && m->display_h ? m : NULL;
}

HMONITOR MonitorFromWindow(HWND h, DWORD flags)
{
    int i = IsWindow(h) && !bw_remote_is_window(h)
            ? SDL_GetWindowDisplayIndex((SDL_Window *)h) : -1;
    if (boot_display())
        return mon_of(0);
    if (i < 0 && flags != MONITOR_DEFAULTTONULL && video_up() && SDL_GetNumVideoDisplays() > 0)
        i = 0;
    return mon_of(i);
}

HMONITOR MonitorFromPoint(POINT pt, DWORD flags)
{
    int i, n, best = -1;
    long long best_d = -1;
    const struct bw_rm_shm *bd = boot_display();
    if (bd) {
        int in = pt.x >= 0 && pt.y >= 0 && pt.x < (long)bd->display_w && pt.y < (long)bd->display_h;
        return in || flags != MONITOR_DEFAULTTONULL ? mon_of(0) : NULL;
    }
    if (!video_up() || (n = SDL_GetNumVideoDisplays()) <= 0)
        return NULL;
    for (i = 0; i < n; i++) {
        SDL_Rect b;
        long long dx, dy, d;
        if (SDL_GetDisplayBounds(i, &b) != 0)
            continue;
        if (pt.x >= b.x && pt.x < b.x + b.w && pt.y >= b.y && pt.y < b.y + b.h)
            return mon_of(i);
        dx = pt.x < b.x ? b.x - pt.x : pt.x >= b.x + b.w ? pt.x - (b.x + b.w - 1) : 0;
        dy = pt.y < b.y ? b.y - pt.y : pt.y >= b.y + b.h ? pt.y - (b.y + b.h - 1) : 0;
        d = dx * dx + dy * dy;
        if (best < 0 || d < best_d) {
            best = i;
            best_d = d;
        }
    }
    if (flags == MONITOR_DEFAULTTONULL)
        return NULL;
    return mon_of(flags == MONITOR_DEFAULTTOPRIMARY ? 0 : best);
}

static void rect_of(const SDL_Rect *b, RECT *r)
{
    r->left = b->x;
    r->top = b->y;
    r->right = b->x + b->w;
    r->bottom = b->y + b->h;
}

/* cbSize says which: MONITORINFO, or the EX form with its device name. */
BOOL bw_linux_monitor_info(HMONITOR m, MONITORINFO *mi, int wide)
{
    int i = (int)(uintptr_t)m - 1;
    SDL_Rect b, u;
    const struct bw_rm_shm *bd = boot_display();
    if (bd && mi && i == 0) {
        b.x = b.y = 0;
        b.w = (int)bd->display_w;
        b.h = (int)bd->display_h;
        rect_of(&b, &mi->rcMonitor);
        rect_of(&b, &mi->rcWork);
        mi->dwFlags = MONITORINFOF_PRIMARY;
        if (!wide && mi->cbSize >= sizeof(MONITORINFOEXA))
            snprintf(((MONITORINFOEXA *)mi)->szDevice, 32, "\\\\.\\DISPLAY1");
        else if (wide && mi->cbSize >= sizeof(MONITORINFOEXW))
            swprintf(((MONITORINFOEXW *)mi)->szDevice, 32, L"\\\\.\\DISPLAY1");
        return TRUE;
    }
    if (!mi || i < 0 || !video_up() || i >= SDL_GetNumVideoDisplays() || SDL_GetDisplayBounds(i, &b) != 0)
        return FALSE;
    if (SDL_GetDisplayUsableBounds(i, &u) != 0)
        u = b;
    rect_of(&b, &mi->rcMonitor);
    rect_of(&u, &mi->rcWork);
    mi->dwFlags = i == 0 ? MONITORINFOF_PRIMARY : 0;
    if (!wide && mi->cbSize >= sizeof(MONITORINFOEXA))
        snprintf(((MONITORINFOEXA *)mi)->szDevice, 32, "\\\\.\\DISPLAY%d", i + 1);
    else if (wide && mi->cbSize >= sizeof(MONITORINFOEXW))
        swprintf(((MONITORINFOEXW *)mi)->szDevice, 32, L"\\\\.\\DISPLAY%d", i + 1);
    return TRUE;
}

BOOL EnumDisplaySettingsA(const char *dev, DWORD mode, DEVMODEA *dm)
{
    SDL_DisplayMode d;
    int i = 0;
    const struct bw_rm_shm *bd = boot_display();
    if (bd && dm && mode == ENUM_CURRENT_SETTINGS) {
        memset(dm, 0, sizeof *dm);
        dm->dmSize = sizeof *dm;
        dm->dmBitsPerPel = 32;
        dm->dmPelsWidth = bd->display_w;
        dm->dmPelsHeight = bd->display_h;
        dm->dmDisplayFrequency = bd->display_hz;
        return TRUE;
    }
    if (!dm || mode != ENUM_CURRENT_SETTINGS || !video_up())
        return FALSE;
    if (dev && strncmp(dev, "\\\\.\\DISPLAY", 11) == 0)
        i = atoi(dev + 11) - 1;
    if (i < 0 || SDL_GetCurrentDisplayMode(i, &d) != 0)
        return FALSE;
    memset(dm, 0, sizeof *dm);
    dm->dmSize = sizeof *dm;
    dm->dmBitsPerPel = SDL_BITSPERPIXEL(d.format);
    dm->dmPelsWidth = (DWORD)d.w;
    dm->dmPelsHeight = (DWORD)d.h;
    dm->dmDisplayFrequency = d.refresh_rate > 0 ? (DWORD)d.refresh_rate : 0;
    return TRUE;
}

/* WM_CLOSE to the game's window: as its close button, SDL's quit, which the
 * window's loop takes as the end of the game. */
BOOL PostMessageA(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    SDL_Event ev;
    (void)wp; (void)lp;
    if (msg != WM_CLOSE || !IsWindow(h))
        return FALSE;
    if (bw_remote_is_window(h))          /* Quit Game: the host ends the game (BW_RM_QUIT) */
        return bw_remote_send(BW_RM_QUIT, 0, 0, 0, 0);
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_QUIT;
    return SDL_PushEvent(&ev) == 1;
}

/* /proc/self/cmdline: the arguments, each ended by a NUL; joined with
 * spaces, quoted where one holds a space, as Windows hands it over. */
char *GetCommandLineA(void)
{
    static char *s_cmd;
    FILE *f;
    char buf[8192];
    size_t n, i, o = 0;
    if (s_cmd)
        return s_cmd;
    f = fopen("/proc/self/cmdline", "rb");
    n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    if (f)
        fclose(f);
    s_cmd = malloc(2 * n + 2);
    if (!s_cmd) {
        static char empty[1];
        return empty;
    }
    for (i = 0; i < n;) {
        size_t len = strnlen(buf + i, n - i);
        int quote = memchr(buf + i, ' ', len) != NULL;
        if (o)
            s_cmd[o++] = ' ';
        if (quote)
            s_cmd[o++] = '"';
        memcpy(s_cmd + o, buf + i, len);
        o += len;
        if (quote)
            s_cmd[o++] = '"';
        i += len + 1;
    }
    s_cmd[o] = 0;
    return s_cmd;
}

/* ---- shlobj.h: the known folder, made folders ---------------------------- */
#include <shlobj.h>
#include <errno.h>
#include <sys/stat.h>

HRESULT SHGetFolderPathW(HWND owner, int csidl, HANDLE token, DWORD flags, wchar_t *path)
{
    const char *x = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    char p[MAX_PATH];
    (void)owner; (void)token; (void)flags;
    if (csidl != CSIDL_LOCAL_APPDATA && csidl != CSIDL_APPDATA)
        return E_FAIL;
    if (x && x[0] == '/')
        snprintf(p, sizeof p, "%s", x);
    else if (home && *home)
        snprintf(p, sizeof p, "%s/.local/share", home);
    else
        return E_FAIL;
    if (bw_linux_utf8_to_wide(p, -1, path, MAX_PATH) <= 0)
        return E_FAIL;
    return S_OK;
}

int SHCreateDirectoryExW(HWND owner, const wchar_t *path, const void *sa)
{
    char p[4096];
    size_t i;
    int made = 0;
    (void)owner; (void)sa;
    bw_linux_wpath(path, p, sizeof p);
    if (!p[0])
        return 161;                             /* ERROR_BAD_PATHNAME */
    for (i = 1;; i++) {
        char c = p[i];
        if (c == '/' || c == 0) {
            p[i] = 0;
            if (mkdir(p, 0755) == 0)
                made = 1;
            else if (errno != EEXIST)
                return errno == ENOENT ? ERROR_PATH_NOT_FOUND : ERROR_ACCESS_DENIED;
            p[i] = c;
            if (!c)
                break;
        }
    }
    return made ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS;
}
