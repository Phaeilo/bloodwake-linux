/*
 * Blood Wake carried patch of xboxrecomp v0.16.0 src/video/fb_present_sdl.c
 * (MIT License, Copyright (c) 2026 sp00nz -- see ../xboxrecomp/LICENSE). Built
 * in place of the toolkit's copy by our CMakeLists.txt; fb_present_sdl.c.diff
 * beside this file is the exact difference from the pinned original.
 *
 * linux-port: the game window on Linux, carrying what the Windows window
 * (carried fb_present.c) adds for Blood Wake:
 *
 *  - The window opens when the boot asks for it (xbox_FramebufferWindowStart,
 *    gated on RECOMP_FB_WINDOW), not before the guest runs as in the
 *    toolkit: main.c applies the settings file, which may set BW_GPU,
 *    RECOMP_FB_WINDOW and the widescreen aspect, on the guest thread first.
 *    xbox_HostWindowMain now always keeps the main thread for SDL (events,
 *    pads, the window) when SDL video comes up, window or none.
 *  - The GPU back end presents into the window itself (BW_GPU=d3d11 with
 *    BW_GPU_PRESENT not 0): the window is then created for Vulkan, which
 *    DXVK's SDL2 WSI draws into through bw_fb_window(), and has no SDL
 *    renderer of its own -- GL (or a software surface) and a Vulkan swap
 *    chain must not share one window. Otherwise the toolkit's SDL renderer
 *    shows the guest framebuffer, converted to 32-bit as the Windows window
 *    does (2x-wide AA surfaces, the quincunx resolve, the DAC gamma).
 *  - bw_fb_window, bw_fb_set_window_aspect (also resizing a window already
 *    open), bw_fb_external_present, the menus' mouse (bw_fb_mouse,
 *    bw_fb_mouse_clicks_take, bw_fb_mouse_wheel_take) and the cursor
 *    bw_menu_cursor_wanted asks for.
 *  - F11 or Alt+Enter toggles borderless fullscreen (neither reaches the key
 *    table), RECOMP_FULLSCREEN=1 starts in it.
 *  - Focus: rumble stops while the window hasn't it (xbox_InputSetFocus).
 *  - The display stays awake while the window has the focus (BW_UNATTENDED
 *    test runs leave it alone; BW_DISPLAY_AWAKE=1 or 0 overrides).
 *  - Closing the window ends the process as on Windows: rumble off, the exit
 *    hook, the log drained, then _exit -- the guest threads are still
 *    running, and exit()'s cleanup could wait on a lock one of them holds.
 *    RECOMP_CLOSE_KEEPS_RUNNING=1 only hides the window.
 *
 *  - Blood Wake (linux-port): in a boot of the play host (BW_HOST=1;
 *    src/linux/bw_remote.h) the window is the host's. No SDL video here:
 *    the main thread waits on the host's socket (size, keys, mouse, focus,
 *    close) and on a pipe the game's threads post commands to; frames go to
 *    the host (the GPU back end's through src/linux/bw_remote_swap.c).
 *
 * Not carried (yet): the PVIDEO overlay and RECOMP_FB_DUMP's BMP dumps.
 */
/**
 * Show the guest framebuffer in a window: the POSIX half of fb_present.c.
 *
 * fb_present.c is Win32 GDI and runs its window on a thread of its own. That
 * cannot work on macOS, where AppKit -- and so SDL's video and event pump --
 * only runs on the process main thread, and the guest would otherwise own
 * that thread for the whole run. So the shape is inverted here:
 *
 *   process main thread   SDL window, the one SDL event loop, the presents
 *   "guest-main" pthread  the boot sequence and the recompiled entry point
 *
 * A title opts in by handing its boot sequence to xbox_HostWindowMain()
 * from main(). With RECOMP_FB_WINDOW set (the same switch as the Win32
 * window) it opens the window, starts the guest on a pthread with at least
 * the main thread's stack and, on macOS, its QoS, and pumps events and
 * presents until the guest returns or the window is closed. Without it, or
 * with RECOMP_HEADLESS=1, no display, or SDL video failing, the guest runs
 * on the calling thread exactly as before.
 *
 * Frames come from the executor's flip (xbox_FramebufferWindowPresent, on
 * the executor's thread). The flip copies the finished surface into a free
 * slot of three and publishes it with an index swap under a mutex held for a
 * few instructions, so the executor never waits for the window and the
 * window never reads guest memory the rasteriser may be writing. The surface
 * format is the GDI window's: 640x480, bpp from pitch / 640, 2 = R5G6B5,
 * 4 = X8R8G8B8. Before the first flip the window reads the AvSetDisplayMode
 * surface directly, as the GDI window does, for a title that never flips.
 *
 * Closing the window ends the process: the window owns the main thread, and
 * lifted code cannot be stopped mid-flight. atexit handlers still run.
 *
 * Knobs: RECOMP_PRESENT_VSYNC=0 presents without waiting for the display;
 * RECOMP_WINDOW_SCALE=<n> sizes the window (default 2).
 */
#if !defined(_WIN32)

#include <SDL.h>
#include <SDL_vulkan.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/socket.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include "video_player.h"
#include "keyboard_sdl.h"     /* src/input: keys into the pad stand-in */
#include "keyboard.h"         /* src/input: xbox_InputKeySet, for the host's keys */
#include "../../linux/bw_remote.h"   /* Blood Wake (linux-port): a boot of the play host */
#include "../input/bw_input_ext.h"   /* Blood Wake: rumble off, focus */
#include "recomp_exit_hook.h"        /* src/platform */

extern ptrdiff_t xbox_GetMemoryOffset(void);
extern void xbox_InputSetMainPump(int on);   /* src/input/xinput_device.c */
extern int  xbox_InputAnyOpen(void);

/* Blood Wake, in the game's own sources. */
extern void bw_gamma_apply_xrgb(uint32_t *px, size_t n);   /* src/gpu/bw_gamma.c */
extern int  bw_menu_cursor_wanted(void);                   /* src/bw_menu_hooks.c */
extern void bw_log_drain(int wait_ms);                     /* src/main.c */

#define FB_W 640u
#define FB_H 480u

/* ── Handoff: three slots, one each for writer, reader and the ready frame ──
 * Blood Wake: every slot holds the frame converted to 32-bit X8R8G8B8. */

struct fb_slot {
    uint32_t *px;
};

/* What the window takes from SDL, and gives back on every way out. */
#define FBWIN_SDL_SUBSYSTEMS \
    (SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER)

/* Blood Wake: what the guest side asks of the main loop (SDL user event
 * codes on s_cmd_event). */
enum { CMD_FRAME = 1, CMD_OPEN, CMD_ASPECT, CMD_GUEST_DONE };

static struct fb_slot  s_slot[3];
static int             s_back = 0, s_ready = 1, s_front = 2;
static uint64_t        s_ready_seq;          /* frames published */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int    s_running;            /* window up: flips copy */
static Uint32          s_cmd_event;          /* wakes the main loop */
static volatile int    s_loop_up;            /* the main loop takes commands */
static volatile int    s_open_asked;
static volatile int    s_wake_pending;
static volatile int    s_in_present;         /* executor inside Present */
static volatile uint32_t s_fb_va, s_fb_pitch; /* AvSetDisplayMode surface */
static volatile uint32_t s_fb_aa_sy = 1;      /* 2 for 2x2 AA surfaces */

/* Counted at the flip, read once a second for the title bar. */
static uint64_t s_flips;
static uint32_t s_frame_draws;

/* Blood Wake: the window, once open (the HWND the game's sources see). */
static SDL_Window *volatile s_bw_win;
static volatile int s_bw_external;   /* the GPU back end presents */
static float s_bw_aspect;            /* widescreen: width / height, 0 = 4:3 */

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static int env_on(const char *name)
{
    const char *e = getenv(name);
    return e && *e && *e != '0';
}

/* linux-port: in a boot of the play host, the commands' pipe (remote_main). */
static int s_cmd_pipe[2] = { -1, -1 };

/* Push a command to the main loop; 0 when SDL would not queue it. */
static int push_cmd(int code)
{
    SDL_Event ev;
    if (!__atomic_load_n(&s_loop_up, __ATOMIC_ACQUIRE))
        return 0;
    if (s_cmd_pipe[1] >= 0) {
        unsigned char c = (unsigned char)code;
        return write(s_cmd_pipe[1], &c, 1) == 1;
    }
    memset(&ev, 0, sizeof ev);
    ev.type = s_cmd_event;
    ev.user.code = code;
    return SDL_PushEvent(&ev) > 0;
}

void xbox_FramebufferWindowSet(uint32_t fb_va, uint32_t pitch)
{
    /* RECOMP_FB_VA pins the window to one guest address (as on Windows). */
    const char *pin = getenv("RECOMP_FB_VA");

    s_fb_va = pin ? (uint32_t)strtoul(pin, NULL, 0) : fb_va;
    if (pitch)
        s_fb_pitch = pitch;
}

/* Vertical anti-aliasing factor of the surface being shown: 2 for 2x2, 1 for
 * everything else (2x1 included). Only the pushbuffer executor knows it. */
void xbox_FramebufferWindowSetAA(uint32_t sy)
{
    s_fb_aa_sy = sy ? sy : 1;
}

/* ── Blood Wake: the window's additions (as in carried fb_present.c) ────── */

void *bw_fb_window(void) { return (void *)s_bw_win; }

void bw_fb_external_present(int on)
{
    __atomic_store_n(&s_bw_external, on ? 1 : 0, __ATOMIC_RELEASE);
}

/* main.c sets it on the guest thread; the window may be open already. */
void bw_fb_set_window_aspect(float aspect)
{
    s_bw_aspect = aspect;
    push_cmd(CMD_ASPECT);
}

/* Where the mouse is, for the menus' mouse (src/bw_menu_hooks.c). Written by
 * the main loop, read by the game's thread; each value is one aligned int. */
static volatile int s_bw_mx = -1, s_bw_my = -1, s_bw_cw, s_bw_ch;
static volatile int s_bw_moves, s_bw_wheel, s_bw_lclicks, s_bw_rclicks;
static int s_bw_have_pt;             /* main loop only */

void bw_fb_mouse_clicks_take(int *left, int *right)
{
    *left = __atomic_exchange_n(&s_bw_lclicks, 0, __ATOMIC_ACQ_REL);
    *right = __atomic_exchange_n(&s_bw_rclicks, 0, __ATOMIC_ACQ_REL);
}

/* The cursor in window coordinates and the window's size in the same units;
 * *moves counts the pointer's real moves over the window so far. 0 when the
 * cursor isn't over the window. */
int bw_fb_mouse(int *x, int *y, int *cw, int *ch, int *moves)
{
    *x = s_bw_mx;
    *y = s_bw_my;
    *cw = s_bw_cw;
    *ch = s_bw_ch;
    *moves = s_bw_moves;
    return *x >= 0 && *y >= 0 && *cw > 0 && *ch > 0;
}

/* Whole wheel notches turned since the last call: positive away from the
 * player (up), negative towards. */
int bw_fb_mouse_wheel_take(void)
{
    return __atomic_exchange_n(&s_bw_wheel, 0, __ATOMIC_ACQ_REL);
}

/* While the GPU back end presents, or BW_FB_WINDOW_COPY=0 (test runs), the
 * flip's copy is skipped: nothing here would show it. */
static int bw_fb_nocopy(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("BW_FB_WINDOW_COPY");
        v = e && e[0] == '0';
    }
    return v;
}

/* TK-51: resolve a 2x-wide frame with the title's quincunx filter
 * (BW_GPU_CONV, default on). */
static int bw_resolve_conv(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("BW_GPU_CONV");
        on = !(e && e[0] == '0');
    }
    return on;
}

/* The guest surface to 32-bit X8R8G8B8, as carried fb_present.c converts it:
 * bpp 2 (R5G6B5), 4, or 8 (2x-wide anti-aliased 32-bit). */
static void fb_to_xrgb(uint32_t *out, const uint8_t *src, uint32_t pitch)
{
    uint32_t bpp = pitch / FB_W, sy = s_fb_aa_sy, x, y;

    for (y = 0; y < FB_H; y++) {
        const uint8_t *row = src + (size_t)y * pitch * (bpp == 8 ? sy : 1);
        uint32_t *dst = out + (size_t)y * FB_W;

        if (bpp == 4) {
            memcpy(dst, row, (size_t)FB_W * 4);
        } else if (bpp == 8 && sy == 1 && bw_resolve_conv()) {
            /* D3DTEXF_QUINCUNX as the GPU back end draws it: across,
             * [1 3 3 1]/8 over samples 2x-1..2x+2; down, [1 2 1]/4 over rows
             * y-1..y+1; edges clamp. */
            const uint32_t *rows[3];
            uint32_t w2 = FB_W * 2, k, ch;
            rows[0] = (const uint32_t *)(src + (size_t)(y ? y - 1 : 0) * pitch);
            rows[1] = (const uint32_t *)row;
            rows[2] = (const uint32_t *)(src + (size_t)(y + 1 < FB_H ? y + 1 : y) * pitch);
            for (x = 0; x < FB_W; x++) {
                uint32_t i0 = x ? 2 * x - 1 : 0, i3 = 2 * x + 2 < w2 ? 2 * x + 2 : w2 - 1, o = 0;
                for (ch = 0; ch < 24; ch += 8) {
                    uint32_t acc = 0;
                    for (k = 0; k < 3; k++) {
                        const uint32_t *p = rows[k];
                        uint32_t hsum = ((p[i0] >> ch) & 0xFF) + 3 * ((p[2 * x] >> ch) & 0xFF)
                                      + 3 * ((p[2 * x + 1] >> ch) & 0xFF) + ((p[i3] >> ch) & 0xFF);
                        acc += hsum * (k == 1 ? 2 : 1);
                    }
                    o |= ((acc + 16) / 32) << ch;
                }
                dst[x] = o;
            }
        } else if (bpp == 8) {
            const uint32_t *p = (const uint32_t *)row;
            for (x = 0; x < FB_W; x++)
                dst[x] = p[x * 2];
        } else if (bpp == 2) {
            const uint16_t *p = (const uint16_t *)row;
            for (x = 0; x < FB_W; x++) {
                uint16_t v = p[x];
                uint32_t r = (uint32_t)((v >> 11) & 0x1F) * 255u / 31u;
                uint32_t g = (uint32_t)((v >>  5) & 0x3F) * 255u / 63u;
                uint32_t b = (uint32_t)( v        & 0x1F) * 255u / 31u;
                dst[x] = (r << 16) | (g << 8) | b;
            }
        } else {
            memset(dst, 0, (size_t)FB_W * 4);
        }
    }
    /* The title's DAC gamma ramp (src/gpu/bw_gamma.c, BW_GPU_GAMMA). */
    bw_gamma_apply_xrgb(out, (size_t)FB_W * FB_H);
}

/* The window is opened by the main loop when the boot first asks for it,
 * as the Windows window opens then (Blood Wake: not before the guest runs). */
void xbox_FramebufferWindowStart(void)
{
    if (!getenv("RECOMP_FB_WINDOW") || env_on("RECOMP_HEADLESS"))
        return;
    if (__atomic_exchange_n(&s_open_asked, 1, __ATOMIC_ACQ_REL))
        return;
    if (!push_cmd(CMD_OPEN))
        fprintf(stderr, "  [FBWIN] no window: SDL's main loop is not running"
                " (no display, or SDL video failed)\n");
}

/* The back slot is filled: make it the ready one. An unshown ready frame is
 * overwritten (dropped), never waited for. */
static void publish(void)
{
    pthread_mutex_lock(&s_lock);
    {
        int t = s_ready;
        s_ready = s_back;
        s_back = t;
        s_ready_seq++;
    }
    pthread_mutex_unlock(&s_lock);

    /* Wake the main loop, once per batch of frames it has not looked at. */
    if (!__atomic_exchange_n(&s_wake_pending, 1, __ATOMIC_ACQ_REL)) {
        /* Not queued (full, or filtered): clear the latch, or no frame
         * would wake the loop again before its timeout. */
        if (!push_cmd(CMD_FRAME))
            __atomic_store_n(&s_wake_pending, 0, __ATOMIC_RELEASE);
    }
}

static void present_copy(uint32_t fb_va, uint32_t pitch)
{
    struct fb_slot *s = &s_slot[s_back];
    uint32_t bpp = pitch / FB_W;

    if (bpp != 2 && bpp != 4 && bpp != 8)
        return;
    if (!s->px) {
        s->px = (uint32_t *)calloc((size_t)FB_W * FB_H, 4);
        if (!s->px)
            return;
    }
    fb_to_xrgb(s->px, (const uint8_t *)((uintptr_t)fb_va + xbox_GetMemoryOffset()), pitch);
    publish();
}

/* Called by the pushbuffer executor when the title flips. */
void xbox_FramebufferWindowPresent(uint32_t fb_va, uint32_t pitch)
{
    /* Dekker-style handshake with the close path: each side stores its own
     * flag and then loads the other's, all seq_cst, so either the window sees
     * this present in flight or this present sees the window closing. */
    if (!__atomic_load_n(&s_running, __ATOMIC_SEQ_CST) || !fb_va || !pitch)
        return;
    /* Blood Wake: nothing here shows it while the GPU presents. */
    if (__atomic_load_n(&s_bw_external, __ATOMIC_ACQUIRE) || bw_fb_nocopy())
        return;
    __atomic_add_fetch(&s_in_present, 1, __ATOMIC_SEQ_CST);
    if (__atomic_load_n(&s_running, __ATOMIC_SEQ_CST))
        present_copy(fb_va, pitch);
    __atomic_sub_fetch(&s_in_present, 1, __ATOMIC_SEQ_CST);
}

/* Title bar: "<XBE title> | FPS: n | draws: n", as the GDI window shows it.
 * Written by the loader and the flip, read once a second by the main
 * thread; a torn read shows one stale value for a second. */
static char s_title[128] = "Xbox Recomp";

void xbox_FramebufferWindowSetTitle(const uint16_t *name, int max_chars)
{
    char buf[sizeof s_title];
    size_t o = 0;
    int i;

    /* UTF-16 (the certificate's title) to UTF-8 for SDL. BMP only: a lone
     * surrogate becomes '?'. */
    for (i = 0; i < max_chars && name[i]; i++) {
        uint32_t c = name[i];
        if (c >= 0xD800 && c <= 0xDFFF)
            c = '?';
        if (c < 0x80) {
            if (o + 1 >= sizeof buf) break;
            buf[o++] = (char)c;
        } else if (c < 0x800) {
            if (o + 2 >= sizeof buf) break;
            buf[o++] = (char)(0xC0 | (c >> 6));
            buf[o++] = (char)(0x80 | (c & 0x3F));
        } else {
            if (o + 3 >= sizeof buf) break;
            buf[o++] = (char)(0xE0 | (c >> 12));
            buf[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            buf[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    if (o) {
        buf[o] = 0;
        memcpy(s_title, buf, o + 1);
    }
}

void xbox_FramebufferWindowFrameStats(uint32_t draws)
{
    __atomic_add_fetch(&s_flips, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&s_frame_draws, draws, __ATOMIC_RELAXED);
}

/* ── The guest thread ─────────────────────────────────────────────────── */

static int (*s_guest_main)(void);
static volatile int s_guest_rc;

static void *guest_thread(void *arg)
{
    (void)arg;
    s_guest_rc = s_guest_main();
    push_cmd(CMD_GUEST_DONE);
    return NULL;
}

static int start_guest(void)
{
    pthread_attr_t attr;
    pthread_t th;
    struct rlimit rl;
    size_t stack = 64u << 20;
    int rc;

    /* At least the main thread's stack (8 MB by default), and generously
     * more: lifted code recurses on the native stack. */
    if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY
            && rl.rlim_cur > stack)
        stack = (size_t)rl.rlim_cur;

    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, stack);
#if defined(__APPLE__)
    /* Same scheduling class as the thread it replaces, so moving the guest
     * off the main thread does not move it to the efficiency cores. */
    {
        qos_class_t qos;
        int rel;
        if (pthread_get_qos_class_np(pthread_self(), &qos, &rel) == 0
                && qos != QOS_CLASS_UNSPECIFIED)
            pthread_attr_set_qos_class_np(&attr, qos, rel);
    }
#endif
    rc = pthread_create(&th, &attr, guest_thread, NULL);
    pthread_attr_destroy(&attr);
    if (rc != 0)
        return 0;
    pthread_detach(th);
    return 1;
}

/* ── The window, on the process main thread ───────────────────────────── */

/* Main-loop state for the open window. */
static SDL_Renderer *s_ren;          /* NULL while the GPU presents */
static SDL_Texture  *s_tex;
static uint32_t     *s_direct;       /* the display surface before any flip */
static int           s_vsync = 1;
static int           s_full;

/* The client size: the frame (4:3, or the widescreen aspect) times
 * RECOMP_WINDOW_SCALE, made smaller until it fits the display. */
static void window_size(int *w, int *h)
{
    const char *e = getenv("RECOMP_WINDOW_SCALE");
    int scale = e ? atoi(e) : 2, fw = (int)FB_W;
    SDL_Rect work;

    if (scale < 1 || scale > 8)
        scale = 2;
    if (s_bw_aspect > 0.0f)
        fw = (int)((float)FB_H * s_bw_aspect + 0.5f);
    if (SDL_GetDisplayUsableBounds(0, &work) != 0) {
        work.w = 1920;
        work.h = 1080;
    }
    while (scale > 1 && (fw * scale > work.w || (int)FB_H * scale > work.h))
        scale--;
    *w = fw * scale;
    *h = (int)FB_H * scale;
}

static void toggle_fullscreen(void)
{
    SDL_Window *win = s_bw_win;
    if (!win)
        return;
    s_full = !s_full;
    if (SDL_SetWindowFullscreen(win, s_full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
        fprintf(stderr, "  [FBWIN] fullscreen %s failed: %s\n", s_full ? "on" : "off",
                SDL_GetError());
        s_full = !s_full;
    }
}

/* The display stays awake while the window has the focus (carried
 * fb_present.c, 0.3.3). SDL keeps it awake from SDL_Init on; this undoes
 * that and holds it only while the game is in front. */
static int bw_awake_wanted(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("BW_DISPLAY_AWAKE");
        if (e && *e)
            on = e[0] != '0';
        else
            on = getenv("BW_UNATTENDED") == NULL;
        fprintf(stderr, "  [POWER] the display stays awake while the game is in front: %s\n",
                on ? "on" : (e && *e) ? "off (BW_DISPLAY_AWAKE=0)"
                   : "off in a test run (BW_UNATTENDED; BW_DISPLAY_AWAKE=1 holds it)");
    }
    return on;
}

static void bw_awake_set(int hold, const char *why)
{
    static int held = -1, logged;
    if (hold == held)
        return;
    if (hold)
        SDL_DisableScreenSaver();
    else
        SDL_EnableScreenSaver();
    held = hold;
    if (logged++ < 64)
        fprintf(stderr, "  [POWER] %s: %s\n",
                hold ? "display kept awake" : "display may sleep again", why);
}

static int open_window(void)
{
    const char *e = getenv("BW_GPU"), *p = getenv("BW_GPU_PRESENT");
    int gpu = e && !strcmp(e, "d3d11") && !(p && p[0] == '0');
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
    SDL_Window *win;
    int w, h;

    if (gpu)
        flags |= SDL_WINDOW_VULKAN;
    window_size(&w, &h);
    win = SDL_CreateWindow("Blood Wake", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           w, h, flags);
    if (!win) {
        fprintf(stderr, "  [FBWIN] SDL window failed (%s); no window\n", SDL_GetError());
        return 0;
    }
    if (!gpu) {
        s_ren = SDL_CreateRenderer(win, -1, s_vsync ? SDL_RENDERER_PRESENTVSYNC : 0);
        if (!s_ren) {
            fprintf(stderr, "  [FBWIN] SDL renderer failed (%s); no window\n", SDL_GetError());
            SDL_DestroyWindow(win);
            return 0;
        }
        SDL_RenderSetLogicalSize(s_ren, (int)FB_W, (int)FB_H);
    }
    {
        SDL_RendererInfo ri;
        fprintf(stderr, "  [FBWIN] framebuffer window open (%dx%d, %s, vsync %s)\n", w, h,
                gpu ? "the GPU back end presents (Vulkan)"
                    : (SDL_GetRendererInfo(s_ren, &ri) == 0 ? ri.name : "SDL renderer"),
                s_vsync ? "on" : "off");
    }
    __atomic_store_n(&s_bw_win, win, __ATOMIC_RELEASE);
    __atomic_store_n(&s_running, 1, __ATOMIC_SEQ_CST);
    if (env_on("RECOMP_FULLSCREEN"))
        toggle_fullscreen();
    return 1;
}

/* Closing the window ends the run, as on Windows. */
static void window_closed(void)
{
    __atomic_store_n(&s_running, 0, __ATOMIC_SEQ_CST);
    bw_awake_set(0, "the game is closing");
    if (getenv("RECOMP_CLOSE_KEEPS_RUNNING")) {
        if (s_bw_win)
            SDL_HideWindow(s_bw_win);
        fprintf(stderr, "  [FBWIN] window closed; the game runs on (RECOMP_CLOSE_KEEPS_RUNNING)\n");
        return;
    }
    fprintf(stderr, "  [FBWIN] window closed: exiting\n");
    xbox_InputRumbleAllOff("window closed");
    recomp_exit_hook_run("window");
    fflush(stdout);
    fflush(stderr);
    bw_log_drain(500);
    _exit(0);
}

/* The window's own events: fullscreen keys, the menus' mouse, focus. Returns
 * 1 when the event is used up here (not for the key table). */
static int window_event(const SDL_Event *ev, int *dirty)
{
    SDL_Window *win = s_bw_win;
    Uint32 id = win ? SDL_GetWindowID(win) : 0;

    switch (ev->type) {
    case SDL_KEYDOWN:
        if ((ev->key.keysym.sym == SDLK_RETURN && (ev->key.keysym.mod & KMOD_ALT))
            || ev->key.keysym.sym == SDLK_F11) {
            if (!ev->key.repeat)
                toggle_fullscreen();
            return 1;
        }
        return 0;
    case SDL_MOUSEMOTION:
        if (ev->motion.windowID != id || ev->motion.which == SDL_TOUCH_MOUSEID)
            return 0;
        SDL_GetWindowSize(win, (int *)&s_bw_cw, (int *)&s_bw_ch);
        /* The first event is where the pointer starts, not a move (0.3.3). */
        if (s_bw_have_pt && (ev->motion.xrel || ev->motion.yrel))
            __atomic_add_fetch(&s_bw_moves, 1, __ATOMIC_RELAXED);
        else if (!s_bw_have_pt && getenv("BW_MENU_MOUSE_TRACE"))
            fprintf(stderr, "[MENU] mouse trace: the window's first mouse event, at %d,%d"
                    " in the window: where the pointer starts, not a move\n",
                    ev->motion.x, ev->motion.y);
        s_bw_have_pt = 1;
        s_bw_mx = ev->motion.x;
        s_bw_my = ev->motion.y;
        return 0;
    case SDL_MOUSEBUTTONDOWN:
        if (ev->button.windowID == id && ev->button.button == SDL_BUTTON_LEFT)
            __atomic_add_fetch(&s_bw_lclicks, 1, __ATOMIC_RELAXED);
        else if (ev->button.windowID == id && ev->button.button == SDL_BUTTON_RIGHT)
            __atomic_add_fetch(&s_bw_rclicks, 1, __ATOMIC_RELAXED);
        return 0;
    case SDL_MOUSEWHEEL:
        if (ev->wheel.windowID == id && ev->wheel.y)
            __atomic_add_fetch(&s_bw_wheel,
                               ev->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev->wheel.y
                                                                              : ev->wheel.y,
                               __ATOMIC_RELAXED);
        return 0;
    case SDL_WINDOWEVENT:
        if (ev->window.windowID != id)
            return 0;
        switch (ev->window.event) {
        case SDL_WINDOWEVENT_EXPOSED:
        case SDL_WINDOWEVENT_SIZE_CHANGED:
            *dirty = 1;
            break;
        case SDL_WINDOWEVENT_LEAVE:
            /* BW_TEST_MOUSE=1 (tests): posted moves stay put. */
            if (!getenv("BW_TEST_MOUSE")) {
                s_bw_mx = -1;
                s_bw_my = -1;
            }
            break;
        case SDL_WINDOWEVENT_FOCUS_LOST:
            xbox_InputSetFocus(0);
            if (bw_awake_wanted())
                bw_awake_set(0, "the window is in the back");
            break;
        case SDL_WINDOWEVENT_FOCUS_GAINED:
            xbox_InputSetFocus(1);
            if (bw_awake_wanted())
                bw_awake_set(1, "the game is in front");
            break;
        case SDL_WINDOWEVENT_MINIMIZED:
            if (bw_awake_wanted())
                bw_awake_set(0, "the window is minimised");
            break;
        }
        return 0;
    }
    return 0;
}

/* The menus' cursor: shown or hidden as bw_menu_cursor_wanted asks, the
 * window's own (shown) otherwise. */
static void cursor_update(void)
{
    static int shown = -1;
    int want = bw_menu_cursor_wanted(), show = want < 0 ? 1 : want;
    if (show != shown) {
        SDL_ShowCursor(show ? SDL_ENABLE : SDL_DISABLE);
        shown = show;
    }
}

/* Show a 32-bit frame through the SDL renderer (not while the GPU presents). */
static void render(const uint32_t *px, int *dirty)
{
    if (!s_ren)
        return;
    if (px) {
        if (!s_tex)
            s_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_RGB888,
                                      SDL_TEXTUREACCESS_STREAMING, (int)FB_W, (int)FB_H);
        if (s_tex)
            SDL_UpdateTexture(s_tex, NULL, px, (int)FB_W * 4);
        *dirty = 1;
    }
    if (*dirty) {
        *dirty = 0;
        SDL_SetRenderDrawColor(s_ren, 0, 0, 0, 255);
        SDL_RenderClear(s_ren);
        if (s_tex)
            SDL_RenderCopy(s_ren, s_tex, NULL, NULL);
        SDL_RenderPresent(s_ren);
    }
}

/* ── Blood Wake (linux-port): a boot of the play host ───────────────────
 * The window is the host's (src/linux/bw_remote.h). This thread takes the
 * host's messages and the game's commands; nothing here opens a display. */

static void remote_message(const struct bw_rm_msg *m)
{
    switch (m->type) {
    case BW_RM_SIZE:
        bw_remote_set_window_size(m->a, m->b);
        break;
    case BW_RM_SLOT_FREE:
        bw_remote_slot_freed(m->a);
        break;
    case BW_RM_KEY:
        if (m->a > 0 && m->a < 256) {
            xbox_InputKeySet(m->a, m->b != 0);
            if (m->b && getenv("RECOMP_KEY_TRACE"))
                fprintf(stderr, "  [KEY] down vk=0x%02X (from the play host)\n", (unsigned)m->a);
        }
        break;
    case BW_RM_MOUSE:
        s_bw_cw = m->c;
        s_bw_ch = m->d;
        s_bw_mx = m->a;
        s_bw_my = m->b;
        break;
    case BW_RM_MOUSE_MOVED:
        __atomic_add_fetch(&s_bw_moves, 1, __ATOMIC_RELAXED);
        break;
    case BW_RM_CLICK:
        __atomic_add_fetch(m->a == 2 ? &s_bw_rclicks : &s_bw_lclicks, 1, __ATOMIC_RELAXED);
        break;
    case BW_RM_WHEEL:
        __atomic_add_fetch(&s_bw_wheel, m->a, __ATOMIC_RELAXED);
        break;
    case BW_RM_FOCUS:
        if (!m->a)
            xbox_InputKeysClear();      /* a held key would stay held for ever */
        break;
    case BW_RM_CLOSE:
        window_closed();                /* ends the process */
        break;
    }
}

static int remote_main(int (*guest_main)(void))
{
    uint64_t shown_seq = 0;
    int sock = bw_remote_socket(), guest_done = 0, cursor = -2;

    if (pipe(s_cmd_pipe) != 0
            || fcntl(s_cmd_pipe[0], F_SETFL, O_NONBLOCK) != 0
            || fcntl(s_cmd_pipe[0], F_SETFD, FD_CLOEXEC) != 0
            || fcntl(s_cmd_pipe[1], F_SETFD, FD_CLOEXEC) != 0) {
        fprintf(stderr, "  [FBWIN] no command pipe; running without the host's window\n");
        return guest_main();
    }
    /* DXVK must be named a window system (WSI) even with no window: its XCB
     * one connects to nothing until asked for a window's surface, which a
     * boot never asks (its swap chain is the host's; bw_remote_swap.c).
     * SDL's would need SDL video, and so a display. */
    setenv("DXVK_WSI_DRIVER", "XCB", 1);
    s_guest_main = guest_main;
    __atomic_store_n(&s_loop_up, 1, __ATOMIC_RELEASE);
    if (!start_guest()) {
        fprintf(stderr, "  [FBWIN] cannot start the guest thread; running on this one\n");
        __atomic_store_n(&s_loop_up, 0, __ATOMIC_RELEASE);
        return guest_main();
    }
    fprintf(stderr, "  [FBWIN] a boot of the play host: its window shows the game, which runs"
            " on a pthread\n");

    while (!guest_done) {
        struct pollfd pf[2];
        uint64_t seq;

        pf[0].fd = sock;
        pf[0].events = POLLIN;
        pf[1].fd = s_cmd_pipe[0];
        pf[1].events = POLLIN;
        if (poll(pf, 2, 100) < 0 && errno != EINTR)
            break;
        if (pf[1].revents & POLLIN) {
            unsigned char c[64];
            ssize_t n, i;
            while ((n = read(s_cmd_pipe[0], c, sizeof c)) > 0)
                for (i = 0; i < n; i++) {
                    if (c[i] == CMD_FRAME)
                        __atomic_store_n(&s_wake_pending, 0, __ATOMIC_RELEASE);
                    else if (c[i] == CMD_OPEN && !s_bw_win) {
                        int w, h;
                        bw_remote_window_size(&w, &h);
                        __atomic_store_n(&s_bw_win, (SDL_Window *)BW_REMOTE_HWND,
                                         __ATOMIC_RELEASE);
                        __atomic_store_n(&s_running, 1, __ATOMIC_SEQ_CST);
                        fprintf(stderr, "  [FBWIN] framebuffer window open (the play host's,"
                                " %dx%d)\n", w, h);
                    } else if (c[i] == CMD_GUEST_DONE)
                        guest_done = 1;
                }
        }
        if (pf[0].revents & POLLIN) {
            struct bw_rm_msg m;
            while (recv(sock, &m, sizeof m, MSG_DONTWAIT) == (ssize_t)sizeof m)
                remote_message(&m);
        }
        if (pf[0].revents & (POLLHUP | POLLERR)) {
            fprintf(stderr, "  [FBWIN] the play host went away\n");
            window_closed();            /* ends the process */
        }
        if (!s_bw_win)
            continue;
        if (s_bw_mx >= 0) {             /* the menus' cursor: the host shows or hides it */
            int want = bw_menu_cursor_wanted();
            if (want != cursor) {
                bw_remote_send(BW_RM_CURSOR, want, 0, 0, 0);
                cursor = want;
            }
        }
        /* The software path's frames (the GPU back end sends its own). */
        pthread_mutex_lock(&s_lock);
        seq = s_ready_seq;
        if (seq != shown_seq) {
            int t = s_front;
            s_front = s_ready;
            s_ready = t;
        }
        pthread_mutex_unlock(&s_lock);
        if (seq != shown_seq) {
            shown_seq = seq;
            if (s_slot[s_front].px)
                bw_remote_frame_xrgb(s_slot[s_front].px, (int)FB_W, (int)FB_H);
        }
    }

    __atomic_store_n(&s_loop_up, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_running, 0, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&s_in_present, __ATOMIC_SEQ_CST))
        sched_yield();
    fprintf(stderr, "  [FBWIN] guest returned\n");
    fflush(stdout);
    fflush(stderr);
    return s_guest_rc;
}

int xbox_HostWindowMain(int (*guest_main)(void))
{
    uint64_t shown_seq = 0, t_title = 0, flips_title = 0;
    const char *e;
    int quit = 0, guest_done = 0, dirty = 1;

    /* Ctrl-C and SIGTERM keep their default meaning; SDL would turn them
     * into an SDL_QUIT that a headless run never reads. Set before the
     * headless return: audio and input start SDL subsystems there too. */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (env_on("RECOMP_HEADLESS"))
        return guest_main();
    if (bw_remote_child())
        return remote_main(guest_main);

    e = getenv("RECOMP_PRESENT_VSYNC");
    s_vsync = !e || env_on("RECOMP_PRESENT_VSYNC");

    /* DXVK (native) finds its windows through SDL2. */
    setenv("DXVK_WSI_DRIVER", "SDL2", 0);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    if (SDL_Init(FBWIN_SDL_SUBSYSTEMS) != 0) {
        fprintf(stderr, "  [FBWIN] SDL video unavailable (%s); running headless\n",
                SDL_GetError());
        return guest_main();
    }
    /* The GPU back end's device may come up before any window: DXVK asks
     * SDL for the Vulkan loader then. Harmless when it is never used. */
    if (SDL_Vulkan_LoadLibrary(NULL) != 0)
        fprintf(stderr, "  [FBWIN] no Vulkan loader (%s): the GPU back end cannot start\n",
                SDL_GetError());
    SDL_EnableScreenSaver();          /* held only while the game is in front */

    s_cmd_event = SDL_RegisterEvents(1);
    if (s_cmd_event == (Uint32)-1) {
        fprintf(stderr, "  [FBWIN] SDL_RegisterEvents failed; running headless\n");
        SDL_QuitSubSystem(FBWIN_SDL_SUBSYSTEMS);
        return guest_main();
    }
    s_guest_main = guest_main;
    /* This thread pumps SDL events from here on, which also updates the
     * game controllers; the input layer then only reads them. */
    xbox_InputSetMainPump(1);
    xbox_InputSdlInit();
    __atomic_store_n(&s_loop_up, 1, __ATOMIC_RELEASE);
    if (!start_guest()) {
        fprintf(stderr, "  [FBWIN] cannot start the guest thread; running headless\n");
        __atomic_store_n(&s_loop_up, 0, __ATOMIC_RELEASE);
        xbox_InputSetMainPump(0);
        SDL_QuitSubSystem(FBWIN_SDL_SUBSYSTEMS);
        return guest_main();
    }
    fprintf(stderr, "  [FBWIN] SDL events on the main thread; the game runs on a pthread\n");

    while (!quit && !guest_done) {
        SDL_Event ev;
        uint64_t seq, now;
        const uint32_t *px = NULL;
        SDL_Window *win = s_bw_win;

        /* Before the first flip, poll at the display rate: the window then
         * reads the display surface itself. After, the flip's event wakes
         * the loop. */
        if (SDL_WaitEventTimeout(&ev, (win && s_ren && !shown_seq) ? 16 : 100)) {
            do {
                if (ev.type == s_cmd_event) {
                    switch (ev.user.code) {
                    case CMD_FRAME:
                        __atomic_store_n(&s_wake_pending, 0, __ATOMIC_RELEASE);
                        break;
                    case CMD_OPEN:
                        if (!s_bw_win && open_window())
                            win = s_bw_win;
                        break;
                    case CMD_ASPECT:
                        if (s_bw_win && !s_full) {
                            int w, h;
                            window_size(&w, &h);
                            SDL_SetWindowSize(s_bw_win, w, h);
                            SDL_SetWindowPosition(s_bw_win, SDL_WINDOWPOS_CENTERED,
                                                  SDL_WINDOWPOS_CENTERED);
                        }
                        break;
                    case CMD_GUEST_DONE:
                        guest_done = 1;
                        break;
                    }
                    continue;
                }
                if (ev.type == SDL_QUIT) {
                    if (s_bw_win)
                        window_closed();      /* ends the process */
                    else
                        quit = 1;
                    continue;
                }
                if (window_event(&ev, &dirty))
                    continue;
                /* Keys for the pad stand-in, and the window events that
                 * release them; it only reads the event. */
                xbox_InputSdlEvent(&ev);
            } while (SDL_PollEvent(&ev));
        }
        if (!win)
            continue;
        if (s_bw_mx >= 0)
            cursor_update();

        pthread_mutex_lock(&s_lock);
        seq = s_ready_seq;
        if (seq != shown_seq) {
            int t = s_front;
            s_front = s_ready;
            s_ready = t;
        }
        pthread_mutex_unlock(&s_lock);

        if (seq != shown_seq) {
            shown_seq = seq;
            px = s_slot[s_front].px;
        } else if (!shown_seq && s_ren && s_fb_va && s_fb_pitch) {
            /* No flip yet: the display surface, as the GDI window reads it. */
            uint32_t bpp = s_fb_pitch / FB_W;
            if (!s_direct)
                s_direct = (uint32_t *)calloc((size_t)FB_W * FB_H, 4);
            if (s_direct && (bpp == 2 || bpp == 4 || bpp == 8)) {
                fb_to_xrgb(s_direct, (const uint8_t *)((uintptr_t)s_fb_va
                                                       + xbox_GetMemoryOffset()), s_fb_pitch);
                px = s_direct;
            }
        }
        render(px, &dirty);

        now = now_ms();
        if (now - t_title >= 1000) {
            uint64_t f = __atomic_load_n(&s_flips, __ATOMIC_RELAXED);
            char tb[192];
            snprintf(tb, sizeof tb, "%s | FPS: %.1f | draws: %u", s_title,
                     t_title ? (double)(f - flips_title) * 1000.0 / (double)(now - t_title)
                             : 0.0,
                     (unsigned)__atomic_load_n(&s_frame_draws, __ATOMIC_RELAXED));
            SDL_SetWindowTitle(win, tb);
            t_title = now;
            flips_title = f;
        }
    }

    /* The guest returned (or, with no window, an SDL_QUIT came). No present
     * may be mid-publish (it pushes an SDL event) once SDL goes. */
    __atomic_store_n(&s_loop_up, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&s_running, 0, __ATOMIC_SEQ_CST);
    while (__atomic_load_n(&s_in_present, __ATOMIC_SEQ_CST))
        sched_yield();
    fprintf(stderr, "  [FBWIN] %s\n", quit ? "quit asked" : "guest returned");
    fflush(stdout);
    fflush(stderr);
    if (quit) {
        bw_log_drain(500);
        _exit(0);                     /* the guest is still running */
    }

    /* SDL_Quit is only safe once nothing else uses SDL: the USB and guest
     * threads read the game controllers, so with one open SDL stays up and
     * exit() reclaims it. The window stays too: the GPU back end may still
     * hold a swap chain on it. */
    if (s_tex)
        SDL_DestroyTexture(s_tex);
    if (s_ren)
        SDL_DestroyRenderer(s_ren);
    if (!xbox_InputAnyOpen() && !s_bw_win)
        SDL_Quit();
    return s_guest_rc;
}

#endif /* !_WIN32 */
