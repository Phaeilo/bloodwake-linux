/* bw_host_linux.c - the Linux build's bw_host.c (linux-port branch).
 *
 * A plain start of the exe makes this process the play host (BW_HOST=1, set
 * by bw_host_args.c with play.py's defaults and the command line). Blood Wake
 * reboots itself between the title, the attract demo and a match; the port
 * ends the process there. So this process runs no game: it owns the one
 * "Blood Wake" window, the keyboard, the mouse, the controllers and the
 * sound device, and runs each boot as a child process of the same exe,
 * following the game's reboot requests as src/bw_host.c does on Windows,
 * but in memory: a boot hands its request over (BW_RM_RELAUNCH) and the
 * next boot gets it as an in-memory file, never a file on the disk.
 * A boot draws into this window and plays
 * through this sound device, and takes its input from here, through a socket
 * pair and shared memory (bw_remote.h): it needs no display, input device or
 * sound server of its own, so it works the same under X11 and Wayland, and
 * can be sandboxed. The window, the pads and the sound stay open across
 * reboots; between boots the window is black, as the console's screen is.
 *
 * A boot is not trusted: every message it sends and every index, size and
 * position it can write in the shared memory is checked before use.
 *
 *   - F11 / Alt+Enter: borderless fullscreen; the cursor is hidden there
 *     unless the game's menus want it (Remastered's menu mouse);
 *   - focus: rumble is held back while the window hasn't it (the input
 *     layer, here), the boot's keys are released, the display may sleep;
 *   - closing the window closes the game: the boot is told (BW_RM_CLOSE) and
 *     ends through its exit path; after 5 s it is killed;
 *   - holding Back+Start on a controller, or Esc, for 1.5 s ends the game
 *     the same way and goes back to the launcher screen (the game itself has
 *     no way to quit; BW_QUIT_HOLD_MS: how long, 0 off); so does
 *     Remastered's Quit Game on the main menu (BW_RM_QUIT);
 *   - the boots run in the state folder ($XDG_STATE_HOME/bloodwake), where
 *     their output goes to play.log (BW_HOST_LOG), one header per boot; the
 *     last two sessions' logs are kept as play.log.1 and play.log.2;
 *   - the host's own output (the settings, the window, the sandbox, the
 *     launcher) goes to host.log there, kept the same way, and the terminal
 *     gets one line saying where the logs are, and one more if the game ends
 *     with an error. --verbose (BW_VERBOSE=1) prints it on the terminal
 *     instead, as before; so does --warm-up (run to be watched);
 *   - exit codes 20 and 21 (no usable graphics device, device lost) end the
 *     session; a boot that stops without asking to reboot ends it too, and
 *     the window stays, titled so, until closed (BW_HOST_LINGER=0: exit at
 *     once, for scripts);
 *   - BW_HOST_BOOTS=<n> caps the boots (test runs).
 *   - start_state.ini beside the settings records each start and whether it
 *     reached the title (the boot says, BW_RM_TITLE), as on Windows; after
 *     two that didn't, Play on the launcher screen offers safe mode:
 *     Original, in a window, nothing extra (settings_safe.ini; --safe,
 *     BW_SAFE=1, for the first game). BW_TEST_FAILSTART=1 ends each boot
 *     before the title (test switch);
 *   - the graphics warm-up (bw_warmup.h): before a game, when the settings
 *     the pixel shaders depend on have no warm-up on record in the shader
 *     cache, a few short scenes play hidden first (about 4 minutes, once),
 *     the launcher screen showing how far; B or Esc skips it (and it isn't
 *     offered again for those settings). Their frames, sound and rumble go
 *     nowhere and they get no input; their output goes to warmup.log.
 *     BW_WARMUP=0: never by itself; bloodwake --warm-up (BW_WARMUP=only):
 *     the warm-up alone, whatever the record says, then exit.
 *
 *   - one game at a time (session.lock in the runtime folder; a second start
 *     raises this window); BW_ALLOW_MULTIPLE=1 lifts it;
 *
 * Not carried over from Windows (yet): the once-more start of a boot that crashed
 * before the title, bw_copy.txt, and the stopped window's message text. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <SDL.h>
#include "bw_launcher_sound.h"
#include "../bw_host.h"
#include "../bw_edition.h"
#include "../bw_widescreen.h"
#include "../toolkit_patches/input/bw_input_ext.h"   /* focus, rumble off */
#include "../bw_settings.h"
#include "bw_remote.h"
#include "bw_sandbox.h"
#include "bw_build_info.h"
#include "bw_paths_linux.h"
#include "bw_launcher.h"
#include "bw_host_dmabuf.h"
#include "bw_warmup.h"
#include "bw_settings_table.h"
#include "bw_settings_file.h"
#include "bw_spawner.h"
#include <strings.h>

#define BW_EXIT_NO_GPU     20                 /* src/gpu: no usable graphics device */
#define BW_EXIT_GPU_LOST   21                 /* src/gpu: the device was lost */
#define BW_PAD_START       0x0010             /* XBOX_GAMEPAD_START, _BACK (xinput_xbox.h) */
#define BW_PAD_BACK        0x0020

/* The input layer (carried xinput_device.c, keyboard_sdl.c). */
extern int  bw_pad_read(int port, struct bw_rm_pad *out);
extern void bw_pad_rumble(int port, int left, int right);
extern void xbox_InputSetMainPump(int on);
extern int  xbox_InputSdlKeyToVk(int sdl_keycode);
extern int  xbox_InputSdlKeyToSideVk(int sdl_keycode);
extern int  xbox_InputSdlButtonToVk(int sdl_button);

static SDL_Window *s_win;
static SDL_Renderer *s_ren;
static SDL_Texture *s_tex;
static char s_title[64];
static int s_tex_w, s_tex_h, s_have_frame;
/* The frame on screen: s_tex (through memory) or a boot's shared image
 * (bw_host_dmabuf.c), whose slot the boot gets back once a newer one shows. */
static SDL_Texture *s_show;
static int s_show_w, s_show_h, s_show_slot = -1;
static int s_full, s_focus, s_quit;
static int s_end;                        /* the game ended without a reboot: 1 the quit hold
                                         * (hold_check), 2 the game's Quit Game */
static int s_held_pad;                   /* a pad holds Back+Start (pads_publish) */
static int s_cursor_want = -1;          /* the boot's: 1 show, 0 hide, -1 no wish */
static volatile int s_warming;          /* a warm-up scene runs: unseen, unheard, no input */
static volatile sig_atomic_t s_raise;   /* a second start asked for the window (take_session) */
static int s_log = -1;
static pid_t s_child;

/* This boot's channel. */
static int s_sock = -1;
static struct bw_rm_shm *s_shm;
static int s_pending = -1;               /* a frame received, not shown yet: its slot */
static int s_pend_w, s_pend_h, s_pend_stride;
static int s_pend_dmabuf, s_pend_gen;   /* ... a shared image's, of that set */
static unsigned s_frames, s_bad_msgs;
static int s_mouse_seen;

/* The game's reboot request: received from a boot (BW_RM_RELAUNCH), checked,
 * and handed to the next boot as an in-memory file. Never on the disk. */
static uint8_t s_launch[BW_RM_LAUNCH_MAX];
static uint32_t s_launch_len;
/* --start's file, read before the sandbox (which may not reach it): the
 * first game's first boot gets it as the reboots get theirs, a sealed copy. */
static uint8_t s_start[BW_RM_LAUNCH_MAX];
static uint32_t s_start_len;
static int s_launch_is_start;            /* s_launch holds --start's file, not a reboot's */

static void read_start(void)
{
    const char *p = getenv("BW_LAUNCH_DATA_FILE");
    int fd = p && *p ? open(p, O_RDONLY | O_CLOEXEC) : -1;
    ssize_t n;
    if (fd < 0)
        return;
    n = read(fd, s_start, sizeof s_start);
    if (n > 0 && (size_t)n < sizeof s_start)    /* a bigger one: the boot reads the path */
        s_start_len = (uint32_t)n;
    close(fd);
}
static int s_launch_new;                 /* this boot asked to reboot */
static int s_boot;                       /* the game's boot running now (the start record) */
static int s_play_safe;                  /* the next game in safe mode (launcher, --safe) */
int bw_vkd3d_identity(char *out, size_t n);   /* bw_vkd3d_bridge.c */
static int s_boot_unboxed;               /* this game's boots without their sandbox (the fallback) */
static int s_sandbox_off_now;            /* the fallback turned the setting off: the screen says */

/* Sound: the device's callback reads the boot's ring. */
static SDL_AudioDeviceID s_audio;
static int s_audio_rate = BW_RM_AUDIO_RATE;
static struct bw_rm_shm *volatile s_audio_shm;
static uint64_t s_audio_r;               /* where the host plays from (its own, not the boot's) */

static int env_int(const char *name, int dflt)
{
    const char *e = getenv(name);
    return e && *e ? atoi(e) : dflt;
}

int bw_host_wanted(void)
{
    const char *e = getenv("BW_HOST");
    return e && e[0] == '1';
}

static void logf_host(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (n >= (int)sizeof line)
        n = (int)sizeof line - 1;
    if (s_log >= 0 && write(s_log, line, (size_t)n) < 0)
        n = 0;
}

static void send_msg(int type, int a, int b, int c, int d)
{
    struct bw_rm_msg m;
    if (s_sock < 0)
        return;
    m.type = type;
    m.a = a;
    m.b = b;
    m.c = c;
    m.d = d;
    /* Never block on a boot that stopped reading: a lost input message is
     * better than a frozen window. */
    (void)send(s_sock, &m, sizeof m, MSG_DONTWAIT | MSG_NOSIGNAL);
}

/* ---- sound --------------------------------------------------------------- */

static void SDLCALL audio_cb(void *ud, Uint8 *stream, int len)
{
    struct bw_rm_shm *m = s_audio_shm;
    int16_t *out = (int16_t *)stream;
    int want = len / 4, n = 0, i;
    (void)ud;
    if (m) {
        uint64_t w = __atomic_load_n(&m->audio_write, __ATOMIC_ACQUIRE);
        uint64_t avail = w - s_audio_r;
        if (w < s_audio_r || avail > BW_RM_AUDIO_FRAMES) {
            s_audio_r = w;              /* not a position the boot could have written: skip */
            avail = 0;
        }
        n = avail < (uint64_t)want ? (int)avail : want;
        for (i = 0; i < n; i++) {
            uint32_t k = (uint32_t)((s_audio_r + (uint64_t)i) & (BW_RM_AUDIO_FRAMES - 1));
            out[2 * i] = m->audio[2 * k];
            out[2 * i + 1] = m->audio[2 * k + 1];
        }
        s_audio_r += (uint64_t)n;
        __atomic_store_n(&m->audio_read, s_audio_r, __ATOMIC_RELEASE);
    }
    if (n < want)
        memset(out + 2 * n, 0, (size_t)(want - n) * 4u);
    /* The launcher's music and sounds (on a game's too while they fade out:
     * Play's sound, the music's last moment). */
    bw_lsound_mix(out, want);
    if (s_warming)                      /* read (the boot paces by it), not played */
        memset(stream, 0, (size_t)len);
}

static void audio_open(void)
{
    SDL_AudioSpec want, have;
    const char *drv;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[HOST] no sound (%s)\n", SDL_GetError());
        return;
    }
    memset(&want, 0, sizeof want);
    want.freq = BW_RM_AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 512;
    want.callback = audio_cb;
    s_audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!s_audio) {
        fprintf(stderr, "[HOST] no sound device (%s)\n", SDL_GetError());
        return;
    }
    s_audio_rate = have.freq;
    drv = SDL_GetCurrentAudioDriver();
    fprintf(stderr, "[HOST] sound: %s, %d Hz stereo 16-bit, %d-sample buffers\n",
            drv ? drv : "?", have.freq, have.samples);
    SDL_PauseAudioDevice(s_audio, 0);
}

static void audio_use(struct bw_rm_shm *m)
{
    if (s_audio)
        SDL_LockAudioDevice(s_audio);
    s_audio_shm = m;
    s_audio_r = 0;
    if (s_audio)
        SDL_UnlockAudioDevice(s_audio);
}

/* ---- the window ---------------------------------------------------------- */

static void show(void)
{
    int ow, oh;
    SDL_SetRenderDrawColor(s_ren, 0, 0, 0, 255);
    SDL_RenderClear(s_ren);
    if (s_show && s_show != s_tex && !bw_hdmabuf_alive(s_show))
        s_show = NULL;                    /* its images are gone (a resize, a new boot) */
    if (s_have_frame && s_show && SDL_GetRendererOutputSize(s_ren, &ow, &oh) == 0) {
        /* The frame fitted, its shape kept: the boot draws at the window's
         * size, so this is 1:1 but while a resize is on its way. */
        SDL_Rect d;
        if ((long)ow * s_show_h > (long)oh * s_show_w) {
            d.h = oh;
            d.w = (int)((long)oh * s_show_w / s_show_h);
        } else {
            d.w = ow;
            d.h = (int)((long)ow * s_show_h / s_show_w);
        }
        d.x = (ow - d.w) / 2;
        d.y = (oh - d.h) / 2;
        SDL_RenderCopy(s_ren, s_show, NULL, &d);
    }
    SDL_RenderPresent(s_ren);
}

static void black(void)
{
    s_have_frame = 0;
    if (s_ren)
        show();
}

/* The cursor over the window: as the game's menus want it (Remastered's
 * menu mouse), else shown in a window and hidden in fullscreen. */
static void cursor_apply(void)
{
    int show = s_cursor_want >= 0 ? s_cursor_want : !s_full;
    SDL_ShowCursor(show ? SDL_ENABLE : SDL_DISABLE);
}

static void toggle_fullscreen(void)
{
    s_full = !s_full;
    if (SDL_SetWindowFullscreen(s_win, s_full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
        fprintf(stderr, "[HOST] fullscreen %s failed: %s\n", s_full ? "on" : "off",
                SDL_GetError());
        s_full = !s_full;
        return;
    }
    fprintf(stderr, "[HOST] fullscreen %s\n", s_full ? "on" : "off");
    cursor_apply();
}

static void send_size(void)
{
    int w, h;
    if (s_ren && SDL_GetRendererOutputSize(s_ren, &w, &h) == 0)
        send_msg(BW_RM_SIZE, w, h, 0, 0);
}

static void set_focus(int on)
{
    s_focus = on;
    xbox_InputSetFocus(on);              /* rumble held back while unfocused */
    send_msg(BW_RM_FOCUS, on, 0, 0, 0);
    if (on)
        SDL_DisableScreenSaver();
    else
        SDL_EnableScreenSaver();
}

static int make_window(void)
{
    const char *e = getenv("RECOMP_WINDOW_SCALE");
    int scale = e ? atoi(e) : 2, fw = 640, w, h;
    float aspect = bw_ws_aspect();
    SDL_Rect work;

    if (scale < 1 || scale > 8)
        scale = 2;
    if (aspect > 4.0f / 3.0f + 0.001f)
        fw = (int)(480.0f * aspect + 0.5f);
    if (SDL_GetDisplayUsableBounds(0, &work) != 0) {
        work.w = 1920;
        work.h = 1080;
    }
    while (scale > 1 && (fw * scale > work.w || 480 * scale > work.h))
        scale--;
    w = fw * scale;
    h = 480 * scale;
    s_win = SDL_CreateWindow(s_title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                             SDL_WINDOW_RESIZABLE);
    if (!s_win) {
        fprintf(stderr, "[HOST] could not open the window: %s\n", SDL_GetError());
        return 0;
    }
    s_ren = SDL_CreateRenderer(s_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!s_ren)
        s_ren = SDL_CreateRenderer(s_win, -1, 0);
    if (!s_ren) {
        fprintf(stderr, "[HOST] no renderer for the window: %s\n", SDL_GetError());
        SDL_DestroyWindow(s_win);
        s_win = NULL;
        return 0;
    }
    {
        SDL_RendererInfo ri;
        if (SDL_GetRendererInfo(s_ren, &ri) == 0)
            fprintf(stderr, "[HOST] window %dx%d (%s renderer%s) on %s\n", w, h, ri.name,
                    (ri.flags & SDL_RENDERER_PRESENTVSYNC) ? ", vsync" : "",
                    SDL_GetCurrentVideoDriver());
    }
    bw_hdmabuf_init(s_ren);
    black();
    e = getenv("RECOMP_FULLSCREEN");
    if (e && *e && *e != '0')
        toggle_fullscreen();
    return 1;
}

/* Closing the window closes the game: the boot is told, and the wait loop
 * kills it after 5 s if it doesn't end. */
static void request_quit(void)
{
    s_quit = 1;
    send_msg(BW_RM_CLOSE, 0, 0, 0, 0);
}

/* ---- the start record (start_state.ini; src/bw_host.c's, contract 4) ------
 * Beside the settings file: one digit per start, oldest first, the newest 8;
 * 1 when the start reached the title (or a launched mission: the boot's
 * BW_RM_TITLE), 0 when it didn't. Two 0s in a row and the launcher offers
 * safe mode on Play. BW_TEST_FAILSTART=1 ends each boot after a second,
 * before the title (test switch). No settings file in use: no record. */
#define BW_STATE_MAX 8
static char s_state[4096];               /* empty: no record */
static char s_hist[BW_STATE_MAX + 1];
static char s_last[96];
static int s_reached;

static void state_write(void)
{
    char tmp[4200];
    FILE *f;
    int i;
    if (!s_state[0])
        return;
    snprintf(tmp, sizeof tmp, "%s.tmp", s_state);
    f = fopen(tmp, "w");
    if (!f) {
        logf_host("[HOST] start state: could not write %s (%s)\n", s_state, strerror(errno));
        return;
    }
    fputs("[start]\n; one digit per start, oldest first: 1 = reached the title (or a launched "
          "mission), 0 = didn't\nhistory = ", f);
    for (i = 0; s_hist[i]; i++)
        fprintf(f, "%s%c", i ? "," : "", s_hist[i]);
    fprintf(f, "\nlast = %s\n", s_last);
    if (fclose(f) != 0 || rename(tmp, s_state) != 0) {
        logf_host("[HOST] start state: could not write %s (%s)\n", s_state, strerror(errno));
        remove(tmp);
    }
}

/* The settings file's folder (else the config folder) + name, into out. */
static int beside_settings(const char *name, char *out, size_t n)
{
    const char *set = bw_settings_path(), *slash = set ? strrchr(set, '/') : NULL;
    if (set && slash)
        snprintf(out, n, "%.*s/%s", (int)(slash - set), set, name);
    else if (bw_dir(BW_DIR_CONFIG))
        snprintf(out, n, "%s/%s", bw_dir(BW_DIR_CONFIG), name);
    else
        return 0;
    return 1;
}

static void state_begin(const char *edition)
{
    char line[256];
    FILE *f;
    size_t n = 0;
    time_t now = time(NULL);
    struct tm tm;
    s_reached = 0;
    s_state[0] = 0;
    if (!bw_settings_path() || !beside_settings("start_state.ini", s_state, sizeof s_state)) {
        s_state[0] = 0;
        return;                          /* BW_SETTINGS=none: no file in use, so none */
    }
    s_hist[0] = 0;
    f = fopen(s_state, "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *v = line, *c;
            while (*v == ' ' || *v == '\t')
                v++;
            if (strncasecmp(v, "history", 7) || !(c = strchr(v, '=')))
                continue;
            for (n = 0, c++; *c && *c != ';' && *c != '\n'; c++)
                if ((*c == '0' || *c == '1') && n < sizeof s_hist - 1)
                    s_hist[n++] = *c;
            s_hist[n] = 0;
        }
        fclose(f);
    }
    n = strlen(s_hist);
    if (n >= BW_STATE_MAX) {              /* keep the newest: drop the oldest */
        memmove(s_hist, s_hist + (n - (BW_STATE_MAX - 1)), BW_STATE_MAX - 1);
        n = BW_STATE_MAX - 1;
    }
    s_hist[n++] = '0';
    s_hist[n] = 0;
    localtime_r(&now, &tm);
    snprintf(s_last, sizeof s_last, "%04d-%02d-%02d %02d:%02d:%02d edition=%s", tm.tm_year + 1900,
             tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, edition);
    state_write();
    logf_host("[HOST] start state: %s, history %s (the last digit becomes 1 when the title "
              "shows)\n", s_state, s_hist);
}

static void state_reached(int boot)
{
    size_t n = strlen(s_hist);
    if (s_reached)
        return;
    s_reached = boot;
    logf_host("\n=== [HOST] boot %d reached the title (or its mission) ===\n", boot);
    if (s_boot_unboxed) {
        /* It started only without its sandbox: off from now on, as the
         * player can see (and undo) in Settings > Launcher > Sandbox. */
        s_sandbox_off_now = bw_sandbox_turn_off();
        logf_host("=== [HOST] the game started only without its sandbox: Sandbox %s ===\n",
                  s_sandbox_off_now ? "is off in the settings now" : "stays on (no settings file)");
        printf("The game started only without its sandbox%s.\n",
               s_sandbox_off_now ? ": it is off from now on (Settings > Launcher > Sandbox)" : "");
        fflush(stdout);
    }
    if (!s_state[0] || !n)
        return;
    s_hist[n - 1] = '1';
    state_write();
}

/* Safe mode's settings (tools/launcher.pyw's): Original, in a window, the
 * keyboard as controller 1, nothing else. The player's file is untouched.
 * Its path into out; 0 if it couldn't be written. */
static int write_safe_settings(const char *player, char *out, size_t n)
{
    FILE *f;
    bw_ini *own = player ? bw_ini_load(player) : NULL;
    const char *disc = own ? bw_ini_get(own, "game", "disc") : NULL;
    int ok = 0;
    if (!beside_settings("settings_safe.ini", out, n) || !(f = fopen(out, "w")))
        goto out;
    fprintf(f, "; Blood Wake safe mode, written by the play host (Start in safe mode).\n"
               "; Your own settings stay in settings.ini; this file is only for safe mode.\n\n"
               "[edition]\nedition = original\n\n[display]\nmode = window\n\n"
               "[controls]\nkeyboard = on\n\n[launcher]\nformat = %d\n", bw_settings_format());
    /* The player's disc, still (the sandbox setting is read from their own
     * file: BW_SETTINGS_PLAYER, bw_sandbox.c). */
    if (disc && *disc && !strpbrk(disc, "\r\n"))
        fprintf(f, "\n[game]\ndisc = %s\n", disc);
    ok = fclose(f) == 0;
out:
    bw_ini_free(own);
    return ok;
}

/* ---- pads ---------------------------------------------------------------- */

static void pads_publish(void)
{
    static struct bw_rm_pad last[BW_RM_PADS];
    static uint32_t packet[BW_RM_PADS];
    struct bw_rm_pad now[BW_RM_PADS];
    uint32_t seq;
    int i, held = 0;
    if (!s_shm)
        return;
    for (i = 0; i < BW_RM_PADS; i++) {
        bw_pad_read(i, &now[i]);
        if (s_warming)                  /* read (keeps them open), not passed on */
            memset(&now[i], 0, sizeof now[i]);
        if (memcmp(&now[i], &last[i], sizeof now[i]) != 0) {
            last[i] = now[i];
            packet[i]++;
        }
        now[i].packet = packet[i];
        if (now[i].connected && (now[i].buttons & (BW_PAD_BACK | BW_PAD_START))
                                    == (BW_PAD_BACK | BW_PAD_START))
            held = 1;
    }
    s_held_pad = held;
    seq = s_shm->pad_seq;
    __atomic_store_n(&s_shm->pad_seq, seq + 1, __ATOMIC_RELEASE);   /* odd: writing */
    __atomic_thread_fence(__ATOMIC_RELEASE);
    memcpy((void *)s_shm->pads, now, sizeof now);
    __atomic_store_n(&s_shm->pad_seq, seq + 2, __ATOMIC_RELEASE);   /* even: done */
}

/* The quit hold: Back+Start on any controller, or Esc while the window has
 * the focus, held for BW_QUIT_HOLD_MS (1.5 s) ends the game as closing the
 * window does, but back to the launcher screen. The game has no quit of its
 * own (Remastered's Quit Game aside). */
static void hold_check(void)
{
    static Uint32 since;
    static int ms = -1;
    int held;
    if (ms < 0)
        ms = env_int("BW_QUIT_HOLD_MS", 1500);
    held = s_child > 0 && !s_quit && !s_end && ms > 0
        && (s_held_pad || (s_focus && SDL_GetKeyboardState(NULL)[SDL_SCANCODE_ESCAPE]));
    if (!held) {
        since = 0;
        return;
    }
    if (!since)
        since = SDL_GetTicks() | 1;
    else if (SDL_GetTicks() - since >= (Uint32)ms) {
        since = 0;
        s_end = 1;
        logf_host("\n=== [HOST] the quit hold: ending the game ===\n");
        send_msg(BW_RM_CLOSE, 0, 0, 0, 0);
    }
}

/* ---- the boot's messages ------------------------------------------------- */

static void bad_msg(const char *why, const struct bw_rm_msg *m)
{
    if (s_bad_msgs++ < 16)
        logf_host("[HOST] refused a message from the boot (%s): type %d, %d %d %d %d\n", why,
                  m->type, m->a, m->b, m->c, m->d);
}

/* A reboot request: copied out of the shared block first (the boot could
 * change it while it is read), then checked as main.c checks the file:
 * "BWRL", version 1, a path under 261 bytes, launch data of 0 or 3072 bytes,
 * and nothing more or less than that. */
static void relaunch_message(const struct bw_rm_msg *m)
{
    uint8_t rec[BW_RM_LAUNCH_MAX];
    uint32_t n, ver, plen, dlen;
    if (!s_shm || m->a < 16 || (uint32_t)m->a > BW_RM_LAUNCH_MAX) {
        bad_msg("a reboot request of a wrong size", m);
        return;
    }
    n = (uint32_t)m->a;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    memcpy(rec, s_shm->launch, n);
    memcpy(&ver, rec + 4, 4);
    memcpy(&plen, rec + 8, 4);
    if (memcmp(rec, "BWRL", 4) || ver != 1 || plen > 260 || 16 + plen > n) {
        bad_msg("a reboot request that is not a BWRL record", m);
        return;
    }
    memcpy(&dlen, rec + 12 + plen, 4);
    if ((dlen != 0 && dlen != 3072) || 16 + plen + dlen != n) {
        bad_msg("a reboot request with wrong lengths", m);
        return;
    }
    memcpy(s_launch, rec, n);
    s_launch_len = n;
    s_launch_new = 1;
    s_launch_is_start = 0;
}

/* The next boot's copy of the request: a sealed in-memory file. -1 if none. */
static int launch_fd(void)
{
    int fd;
    if (!s_launch_len)
        return -1;
    fd = memfd_create("bw-launch", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0)
        return -1;
    if (write(fd, s_launch, s_launch_len) != (ssize_t)s_launch_len) {
        close(fd);
        return -1;
    }
    (void)fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
    return fd;
}

static void boot_message(const struct bw_rm_msg *m)
{
    switch (m->type) {
    case BW_RM_FRAME: {
        unsigned long long need;
        if (m->a < 0 || m->a >= BW_RM_SLOTS || m->b <= 0 || m->c <= 0
                || (unsigned)m->b > BW_RM_FRAME_MAX_W || (unsigned)m->c > BW_RM_FRAME_MAX_H
                || m->d < m->b * 4) {
            bad_msg("a frame outside the slots", m);
            return;
        }
        need = (unsigned long long)m->d * (unsigned long long)(m->c - 1) + (unsigned)m->b * 4u;
        if (need > BW_RM_SLOT_BYTES) {
            bad_msg("a frame larger than its slot", m);
            return;
        }
        if (s_warming) {                  /* a warm-up scene: never shown */
            send_msg(BW_RM_SLOT_FREE, m->a, 0, 0, 0);
            return;
        }
        if (s_pending >= 0 && s_pending != m->a)
            send_msg(BW_RM_SLOT_FREE, s_pending, 0, 0, 0);   /* a newer one came: dropped */
        s_pending = m->a;
        s_pend_w = m->b;
        s_pend_h = m->c;
        s_pend_stride = m->d;
        s_pend_dmabuf = 0;
        return;
    }
    case BW_RM_FRAME_DMABUF:
        if (m->a < 0 || m->a >= BW_RM_SLOTS) {
            bad_msg("a frame outside the slots", m);
            return;
        }
        if (s_warming || m->a == s_show_slot) {   /* unseen; or one the host still shows */
            if (m->a != s_show_slot)
                send_msg(BW_RM_SLOT_FREE, m->a, 0, 0, 0);
            return;
        }
        if (s_pending >= 0 && s_pending != m->a)
            send_msg(BW_RM_SLOT_FREE, s_pending, 0, 0, 0);
        s_pending = m->a;
        s_pend_gen = m->b;
        s_pend_dmabuf = 1;
        return;
    case BW_RM_DMABUF:
        bad_msg("shared images without their descriptors", m);
        return;
    case BW_RM_RUMBLE:
        if (s_warming)
            return;
        if (m->a < 0 || m->a >= BW_RM_PADS) {
            bad_msg("rumble for no port", m);
            return;
        }
        bw_pad_rumble(m->a, m->b < 0 ? 0 : m->b > 65535 ? 65535 : m->b,
                      m->c < 0 ? 0 : m->c > 65535 ? 65535 : m->c);
        return;
    case BW_RM_RUMBLE_OFF:
        if (s_warming)
            return;
        xbox_InputRumbleAllOff("the game asked");
        return;
    case BW_RM_CURSOR:
        if (s_warming)
            return;
        s_cursor_want = m->a > 0 ? 1 : m->a == 0 ? 0 : -1;
        cursor_apply();
        return;
    case BW_RM_QUIT:
        if (s_warming)
            return;
        if (s_end)
            return;
        /* Quit Game ends the game, not the session: back to the launcher
         * screen, as the quit hold does (without the launcher: exit). */
        logf_host("[HOST] the game's Quit Game: ending the game\n");
        s_end = 2;
        send_msg(BW_RM_CLOSE, 0, 0, 0, 0);
        return;
    case BW_RM_RELAUNCH:
        relaunch_message(m);
        return;
    case BW_RM_TITLE:
        if (!s_warming)
            state_reached(s_boot);
        return;
    default:
        bad_msg("an unknown type", m);
        return;
    }
}

/* BW_FRAMESTAT=1: every 600 frames shown, the average upload (UpdateTexture)
 * and draw-and-present times, to stderr as [FRAMESTAT]. */
static double fs_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static void show_pending(void)
{
    static int stat = -1;
    static double t_up, t_show, t_last;
    static unsigned n;
    double t0 = 0, t1 = 0;
    const uint8_t *px;
    if (s_pending < 0 || !s_shm)
        return;
    if (stat < 0) {
        const char *e = getenv("BW_FRAMESTAT");
        stat = e && *e == '1';
    }
    if (stat)
        t0 = fs_ms();
    if (s_pend_dmabuf) {                 /* a shared image: shown as it is */
        int w, h, slot = s_pending, before = s_show_slot;
        SDL_Texture *t = bw_hdmabuf_texture(slot, s_pend_gen, &w, &h);
        s_pending = -1;
        if (!t) {                         /* not this boot's current images */
            send_msg(BW_RM_SLOT_FREE, slot, 0, 0, 0);
            return;
        }
        s_show = t;
        s_show_w = w;
        s_show_h = h;
        s_show_slot = slot;
        s_have_frame = 1;
        s_frames++;
        if (stat)
            t1 = fs_ms();
        show();
        if (before >= 0 && before != slot)   /* off screen now: the boot may draw into it */
            send_msg(BW_RM_SLOT_FREE, before, 0, 0, 0);
        goto stats;
    }
    px = (const uint8_t *)s_shm + BW_RM_SHM_HEADER + (size_t)s_pending * BW_RM_SLOT_BYTES;
    if (!s_tex || s_tex_w != s_pend_w || s_tex_h != s_pend_h) {
        if (s_tex) {
            if (s_show == s_tex)
                s_show = NULL;
            SDL_DestroyTexture(s_tex);
        }
        s_tex = SDL_CreateTexture(s_ren, SDL_PIXELFORMAT_RGB888, SDL_TEXTUREACCESS_STREAMING,
                                  s_pend_w, s_pend_h);
        s_tex_w = s_pend_w;
        s_tex_h = s_pend_h;
    }
    if (s_tex && SDL_UpdateTexture(s_tex, NULL, px, s_pend_stride) == 0) {
        s_have_frame = 1;
        s_frames++;
        s_show = s_tex;
        s_show_w = s_tex_w;
        s_show_h = s_tex_h;
        if (s_show_slot >= 0) {           /* a shared image was on screen: the boot's again */
            send_msg(BW_RM_SLOT_FREE, s_show_slot, 0, 0, 0);
            s_show_slot = -1;
        }
    }
    if (stat)
        t1 = fs_ms();
    send_msg(BW_RM_SLOT_FREE, s_pending, 0, 0, 0);
    s_pending = -1;
    show();
stats:
    if (stat) {
        double t2 = fs_ms();
        t_up += t1 - t0;
        t_show += t2 - t1;
        if (++n == 600) {
            fprintf(stderr, "[FRAMESTAT] host %dx%d%s: %.1f fps shown, upload %.2f ms, draw+present %.2f ms\n",
                    s_show_w, s_show_h, s_show_slot >= 0 ? " (shared)" : "", t_last > 0 ? 600e3 / (t2 - t_last) : 0.0, t_up / 600, t_show / 600);
            t_last = t2;
            t_up = t_show = 0;
            n = 0;
        }
    }
}

/* ---- events -------------------------------------------------------------- */

static void key(int sym, int down)
{
    int vk = xbox_InputSdlKeyToVk(sym), side = xbox_InputSdlKeyToSideVk(sym);
    if (vk)
        send_msg(BW_RM_KEY, vk, down, 0, 0);
    if (side)
        send_msg(BW_RM_KEY, side, down, 0, 0);
}

static void event(const SDL_Event *ev)
{
    int w, h, vk;
    switch (ev->type) {
    case SDL_QUIT:
        request_quit();
        break;
    case SDL_KEYDOWN:
        if (ev->key.keysym.sym == SDLK_F11
                || (ev->key.keysym.sym == SDLK_RETURN && (ev->key.keysym.mod & KMOD_ALT))) {
            if (!ev->key.repeat)
                toggle_fullscreen();
            break;
        }
        if (!ev->key.repeat && !(ev->key.keysym.mod & KMOD_GUI))
            key(ev->key.keysym.sym, 1);
        break;
    case SDL_KEYUP:
        key(ev->key.keysym.sym, 0);
        break;
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        vk = xbox_InputSdlButtonToVk(ev->button.button);
        if (vk)
            send_msg(BW_RM_KEY, vk, ev->type == SDL_MOUSEBUTTONDOWN, 0, 0);
        if (ev->type == SDL_MOUSEBUTTONDOWN && ev->button.button == SDL_BUTTON_LEFT)
            send_msg(BW_RM_CLICK, 1, 0, 0, 0);
        else if (ev->type == SDL_MOUSEBUTTONDOWN && ev->button.button == SDL_BUTTON_RIGHT)
            send_msg(BW_RM_CLICK, 2, 0, 0, 0);
        break;
    case SDL_MOUSEMOTION:
        if (ev->motion.which == SDL_TOUCH_MOUSEID)
            break;
        SDL_GetWindowSize(s_win, &w, &h);
        /* The first event is where the pointer starts, not a move. */
        if (s_mouse_seen && (ev->motion.xrel || ev->motion.yrel))
            send_msg(BW_RM_MOUSE_MOVED, 0, 0, 0, 0);
        s_mouse_seen = 1;
        send_msg(BW_RM_MOUSE, ev->motion.x, ev->motion.y, w, h);
        break;
    case SDL_MOUSEWHEEL:
        if (ev->wheel.y)
            send_msg(BW_RM_WHEEL, ev->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev->wheel.y
                                                                                : ev->wheel.y,
                     0, 0, 0);
        break;
    case SDL_WINDOWEVENT:
        switch (ev->window.event) {
        case SDL_WINDOWEVENT_SIZE_CHANGED:
            send_size();
            show();
            break;
        case SDL_WINDOWEVENT_EXPOSED:
            show();
            break;
        case SDL_WINDOWEVENT_FOCUS_GAINED:
            set_focus(1);
            break;
        case SDL_WINDOWEVENT_FOCUS_LOST:
        case SDL_WINDOWEVENT_MINIMIZED:
            set_focus(0);
            break;
        case SDL_WINDOWEVENT_LEAVE:
            SDL_GetWindowSize(s_win, &w, &h);
            send_msg(BW_RM_MOUSE, -1, -1, w, h);
            break;
        }
        break;
    }
}

/* One turn of the loop: events, the boot's messages, the newest frame, the
 * pads. Waits up to wait_ms for an event. */
/* Every message the boot has queued, now. A boot's last ones (its reboot
 * request above all) can still be read after it has exited. */
/* What the boot sent: at most 256 messages a call, then the window's turn
 * (a boot can't hold the host here); with all set, once the boot has ended,
 * what is left (bounded all the same: a child it left could keep sending). */
static void read_messages_n(int all)
{
    struct bw_rm_msg m;
    ssize_t n;
    int left = all ? 65536 : 256;
    if (s_sock < 0)
        return;
    while (left-- > 0) {
        union {
            char buf[CMSG_SPACE(sizeof(int) * BW_RM_SLOTS)];
            struct cmsghdr align;
        } u;
        struct iovec iov = { &m, sizeof m };
        struct msghdr mh;
        struct cmsghdr *c;
        int fds[BW_RM_SLOTS], nfds = 0, i;
        memset(&mh, 0, sizeof mh);
        mh.msg_iov = &iov;
        mh.msg_iovlen = 1;
        mh.msg_control = u.buf;
        mh.msg_controllen = sizeof u.buf;
        n = recvmsg(s_sock, &mh, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
        if (n <= 0)
            break;
        /* Descriptors only with BW_RM_DMABUF; any others are closed. */
        for (c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c)) {
            if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                int k = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                int *p = (int *)(void *)CMSG_DATA(c);
                for (i = 0; i < k; i++) {
                    if (nfds < BW_RM_SLOTS)
                        fds[nfds++] = p[i];
                    else
                        close(p[i]);
                }
            }
        }
        if (n == (ssize_t)sizeof m && m.type == BW_RM_DMABUF && !(mh.msg_flags & MSG_CTRUNC)) {
            if (!bw_hdmabuf_import(&s_shm->dmabuf, m.a, fds, nfds))   /* closes them */
                s_shm->host_dmabuf = 0;    /* the boot sends frames through memory now */
            continue;
        }
        for (i = 0; i < nfds; i++)
            close(fds[i]);
        if (n == (ssize_t)sizeof m)
            boot_message(&m);
        else
            bad_msg("a short message", &m);
    }
}

static void read_messages(void)
{
    read_messages_n(0);
}

static void pump(int wait_ms)
{
    static Uint32 t_title;
    static unsigned f_title;
    SDL_Event ev;
    Uint32 now;
    if (s_raise) {                      /* a second start (take_session) */
        s_raise = 0;
        SDL_RestoreWindow(s_win);
        SDL_RaiseWindow(s_win);
    }
    if (SDL_WaitEventTimeout(&ev, wait_ms)) {
        do
            event(&ev);
        while (SDL_PollEvent(&ev));
    }
    read_messages();
    show_pending();
    pads_publish();
    hold_check();
    now = SDL_GetTicks();
    if (s_child > 0 && !s_quit && now - t_title >= 1000) {
        char tb[96];
        snprintf(tb, sizeof tb, "%s | FPS: %.1f", s_title,
                 t_title ? (double)(s_frames - f_title) * 1000.0 / (double)(now - t_title) : 0.0);
        SDL_SetWindowTitle(s_win, tb);
        t_title = now;
        f_title = s_frames;
    }
}

/* ---- the boots ----------------------------------------------------------- */

/* A new channel for a boot: the socket pair and the shared memory. Gives
 * the boot's ends (socket, memory); 0 on failure. */
static int channel_open(int *child_sock, int *child_mem)
{
    int sv[2], mem;
    void *p;
    mem = memfd_create("bw-remote", MFD_CLOEXEC);
    if (mem < 0 || ftruncate(mem, (off_t)BW_RM_SHM_BYTES) != 0) {
        fprintf(stderr, "[HOST] no shared memory for the boot: %s\n", strerror(errno));
        if (mem >= 0)
            close(mem);
        return 0;
    }
    p = mmap(NULL, BW_RM_SHM_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, mem, 0);
    if (p == MAP_FAILED || socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) {
        fprintf(stderr, "[HOST] no channel for the boot: %s\n", strerror(errno));
        if (p != MAP_FAILED)
            munmap(p, BW_RM_SHM_BYTES);
        close(mem);
        return 0;
    }
    s_shm = (struct bw_rm_shm *)p;
    s_shm->magic = BW_RM_MAGIC;
    s_shm->version = BW_RM_VERSION;
    s_shm->slot_offset = (uint32_t)BW_RM_SHM_HEADER;
    s_shm->host_dmabuf = (uint32_t)bw_hdmabuf_ok();
    {
        SDL_DisplayMode dm;
        int di = s_win ? SDL_GetWindowDisplayIndex(s_win) : 0;
        if (SDL_GetCurrentDisplayMode(di < 0 ? 0 : di, &dm) == 0 && dm.w > 0 && dm.h > 0) {
            s_shm->display_w = (uint32_t)dm.w;
            s_shm->display_h = (uint32_t)dm.h;
            s_shm->display_hz = dm.refresh_rate > 0 ? (uint32_t)dm.refresh_rate : 0;
        }
    }
    bw_hdmabuf_new_boot();
    s_show_slot = -1;
    pads_publish();                      /* the boot counts its pads at start */
    audio_use(s_shm);
    s_sock = sv[0];
    s_pending = -1;
    s_bad_msgs = 0;
    *child_sock = sv[1];
    *child_mem = mem;
    return 1;
}

static void channel_close(void)
{
    audio_use(NULL);
    if (s_sock >= 0)
        close(s_sock);
    s_sock = -1;
    if (s_shm)
        munmap(s_shm, BW_RM_SHM_BYTES);
    s_shm = NULL;
    s_pending = -1;
}

/* The session's folders. The boots run in the state folder
 * ($XDG_STATE_HOME/bloodwake), so everything the game writes to its working
 * folder by a relative name (play.log, xbox_kernel.log, the indirect-call
 * records) lands there, and not where the host was started (the repo, from
 * the launcher). The disc folder is made absolute first, so the boots still
 * find it, and DXVK's log and pipeline cache get their folders. */
static void session_folders(void)
{
    char path[4096];
    const char *disc = getenv("BW_GAME_DIR"), *state;
    if (realpath(disc && *disc ? disc : "game/disc", path))
        setenv("BW_GAME_DIR", path, 1);
    if (!getenv("DXVK_SHADER_CACHE_PATH") && bw_dir_sub(BW_DIR_CACHE, "dxvk", path, sizeof path))
        setenv("DXVK_SHADER_CACHE_PATH", path, 1);
    state = bw_dir(BW_DIR_STATE);
    if (!state)
        return;
    if (chdir(state) != 0) {
        fprintf(stderr, "[HOST] cannot work in %s (%s): the boots work here\n", state,
                strerror(errno));
        return;
    }
    if (!getenv("DXVK_LOG_PATH"))
        setenv("DXVK_LOG_PATH", state, 1);
}

/* One game at a time, as on Windows (src/bw_host.c's mutex): the host holds
 * an flock on session.lock in the runtime folder until it exits (a crash
 * lets go of it too), with its process id in it. A second start asks the
 * running host to raise its window (SIGUSR1) and ends with 0, as on Windows.
 * BW_ALLOW_MULTIPLE=1 starts anyway (two sessions then share the saves and
 * caches; tests that run side by side give each their own XDG_* folders);
 * BW_TEST_MUTEX=<word> names a test session's own lock, as on Windows. */
static void on_raise(int sig)
{
    (void)sig;
    s_raise = 1;
}

/* The process `pid` runs this program (its name, as /proc gives it): the
 * pid in the lock is only a hint, never a reason to signal anything else. */
static int same_program(pid_t pid)
{
    char p[64], a[32] = "", b[32] = "";
    FILE *f;
    snprintf(p, sizeof p, "/proc/%ld/comm", (long)pid);
    if ((f = fopen(p, "r"))) {
        if (!fgets(a, sizeof a, f))
            a[0] = 0;
        fclose(f);
    }
    if ((f = fopen("/proc/self/comm", "r"))) {
        if (!fgets(b, sizeof b, f))
            b[0] = 0;
        fclose(f);
    }
    return a[0] && strcmp(a, b) == 0;
}

static int take_session(void)
{
    struct stat st;
    char path[4096], buf[32];
    const char *dir = bw_dir(BW_DIR_RUNTIME), *test = getenv("BW_TEST_MUTEX");
    const char *any = getenv("BW_ALLOW_MULTIPLE");
    int fd, n;
    long pid;
    if (any && *any && strcmp(any, "0")) {
        fprintf(stderr, "[HOST] BW_ALLOW_MULTIPLE: no one-session check (sessions share the "
                "saves and caches)\n");
        return 1;
    }
    if (!dir) {
        fprintf(stderr, "[HOST] no runtime folder: starting without the one-session check\n");
        return 1;
    }
    if (test && *test && !strchr(test, '/'))
        snprintf(path, sizeof path, "%s/session.%s.lock", dir, test);
    else
        snprintf(path, sizeof path, "%s/session.lock", dir);
    /* Our own plain file, never through a link (the folder may be one the
     * games can write, if the system's runtime folder is a shared one). */
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0 || fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid()) {
        fprintf(stderr, "[HOST] cannot use %s (%s): starting without the one-session check\n",
                path, fd < 0 ? strerror(errno) : "not a file of ours");
        if (fd >= 0)
            close(fd);
        return 1;
    }
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
        signal(SIGUSR1, on_raise);
        n = snprintf(buf, sizeof buf, "%ld\n", (long)getpid());
        if (ftruncate(fd, 0) != 0 || pwrite(fd, buf, (size_t)n, 0) != n)
            fprintf(stderr, "[HOST] could not write %s; a second start can't raise this window\n",
                    path);
        return 1;                       /* held until this process ends (not inherited: CLOEXEC) */
    }
    n = (int)pread(fd, buf, sizeof buf - 1, 0);
    close(fd);
    buf[n > 0 ? n : 0] = 0;
    pid = strtol(buf, NULL, 10);
    if (pid > 1 && same_program((pid_t)pid) && kill((pid_t)pid, SIGUSR1) == 0)
        printf("Blood Wake is already running: asked its window to come to the front.\n");
    else
        printf("Blood Wake is already running.\n");
    fflush(stdout);
    return 0;
}

/* The last sessions' logs kept: <log>.1 and <log>.2, the newest first. */
static void rotate_log(const char *name)
{
    char a[4096], b[4096];
    snprintf(a, sizeof a, "%s.1", name);
    snprintf(b, sizeof b, "%s.2", name);
    (void)rename(a, b);
    (void)rename(name, a);
}

/* ---- the terminal --------------------------------------------------------
 * The host's stdout and stderr go to host.log in the state folder (the last
 * two kept as host.log.1 and .2); s_tty keeps the terminal for the few lines
 * meant for it. Before the spawner starts, so it and the boots inherit the
 * log, not the terminal (the boots then write their own play.log). Left on
 * the terminal: BW_VERBOSE=1 (--verbose), --warm-up, and when there is no
 * state folder to write in. */
static int s_tty = -1;
static char s_host_log[4096];

static void quiet_terminal(int warm_only)
{
    const char *v = getenv("BW_VERBOSE"), *state = bw_dir(BW_DIR_STATE);
    int fd;
    if ((v && *v && strcmp(v, "0")) || warm_only || !state)
        return;
    if (snprintf(s_host_log, sizeof s_host_log, "%s/host.log", state) >= (int)sizeof s_host_log)
        return;
    rotate_log(s_host_log);
    fd = open(s_host_log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
        return;
    fflush(stdout);
    fflush(stderr);
    s_tty = fcntl(2, F_DUPFD_CLOEXEC, 3);
    if (s_tty < 0 || dup2(fd, 1) != 1 || dup2(fd, 2) != 2) {
        close(fd);
        if (s_tty >= 0)
            close(s_tty);
        s_tty = -1;
        return;
    }
    close(fd);
    setvbuf(stdout, NULL, _IOLBF, 0);       /* a file now: a line at a time, as on a terminal */
    dprintf(s_tty, "Blood Wake %s. Logs: %s (host.log, play.log); --verbose prints them "
            "here.\n", bw_build_version(), state);
}

/* Where the details are, for the messages that point at them. */
static const char *details(void)
{
    return s_tty >= 0 ? "host.log" : "the terminal";
}

/* The terminal's last line, when the session ends with an error. */
static int tty_end(int result)
{
    if (s_tty >= 0 && result != 0)
        dprintf(s_tty, "Blood Wake ended with an error (%d): see %s and play.log beside it.\n",
                result, s_host_log);
    return result;
}

/* ---- the environment of each game -------------------------------------------
 * Every game starts from the environment the host started with: the command
 * line's and play.py's defaults (bw_host_args.c), and what the player set.
 * The settings file is applied on top of a copy of it for each game, so a
 * choice changed on the launcher screen takes effect at the next Play. */
static char **s_env0;

/* --no-settings with the launcher: the game's defaults, and what is changed
 * on the launcher screen lasts until the host ends. So the session gets a
 * file of its own, empty at each start, beside settings.ini (where the games
 * may read it); BW_SETTINGS_SESSION tells the launcher. */
static void session_settings_file(void)
{
    const char *s = getenv("BW_SETTINGS");
    char path[4096];
    FILE *f;
    if (!s || !(!strcmp(s, "0") || !strcasecmp(s, "none") || !strcasecmp(s, "off")))
        return;
    if (!bw_dir(BW_DIR_CONFIG)
            || (size_t)snprintf(path, sizeof path, "%s/settings_session.ini",
                                bw_dir(BW_DIR_CONFIG)) >= sizeof path
            || !(f = fopen(path, "w")))
        return;                             /* then changes aren't used at all */
    fputs("; Blood Wake, started with --no-settings: this session's settings only,\n"
          "; emptied at the next start. Your own settings stay in settings.ini.\n", f);
    if (fclose(f) == 0) {
        setenv("BW_SETTINGS", path, 1);
        setenv("BW_SETTINGS_SESSION", "1", 1);
    }
}

/* No disc named (--disc, BW_GAME_DIR, [game] disc): the one the package
 * carries, if it does (build.sh). After bw_settings_apply, for a game's
 * boots (session_settings) and the warm-up's (warm_scene) alike. */
static void package_disc(void)
{
    if (!getenv("BW_GAME_DIR") || !*getenv("BW_GAME_DIR")) {
        char disc[4096];
        if (bw_linux_embedded_disc(disc, sizeof disc))
            setenv("BW_GAME_DIR", disc, 1);
    }
}

static void env_snapshot(void)
{
    extern char **environ;
    int n = 0, i;
    while (environ[n])
        n++;
    s_env0 = calloc((size_t)n + 1, sizeof *s_env0);
    for (i = 0; s_env0 && i < n; i++)
        s_env0[i] = strdup(environ[i]);
}

static void env_restore(void)
{
    int i;
    if (!s_env0)
        return;
    clearenv();
    for (i = 0; s_env0[i]; i++) {
        char *eq = strchr(s_env0[i], '=');
        if (!eq || eq == s_env0[i])
            continue;
        *eq = 0;
        setenv(s_env0[i], eq + 1, 1);
        *eq = '=';
    }
}

/* The settings for the next game: the file over the host's environment,
 * then the edition and the window's shape and title from them. 0, or -1 for
 * an edition name the game doesn't know (said on stderr). */
static int session_settings(int game)
{
    char err[256];
    bw_edition_t ed;
    int ok = 0;
    env_restore();
    if (game > 1)
        unsetenv("BW_LAUNCH_DATA_FILE");    /* --start was for the first game */
    unsetenv("BW_SETTINGS_PLAYER");         /* set again below for a safe game */
    if (s_play_safe) {
        /* Safe mode: its own file, and the switches that could make a start
         * fail pinned over whatever the command line said. */
        char safe[4096], player[4096];
        const char *pp = bw_settings_path();
        snprintf(player, sizeof player, "%s", pp ? pp : "");
        if (player[0])
            setenv("BW_SETTINGS_PLAYER", player, 1);
        if (write_safe_settings(player[0] ? player : NULL, safe, sizeof safe))
            setenv("BW_SETTINGS", safe, 1);
        else
            setenv("BW_SETTINGS", "none", 1);
        setenv("BW_EDITION", "original", 1);
        setenv("RECOMP_FULLSCREEN", "0", 1);
        setenv("RECOMP_KEYBOARD", "1", 1);
        unsetenv("BW_FIX");
        unsetenv("BW_LAUNCH_DATA_FILE");
    }
    bw_settings_apply();
    /* The window always syncs (PRESENTVSYNC), whatever [display] vsync says:
     * the game's frame cap follows that (bw_hifps_hooks.c), not variable
     * refresh, which it would assume with vsync off. */
    setenv("BW_HIFPS_VSYNC", "1", 1);
    package_disc();
    if (bw_edition_init(err, sizeof err) != 0) {
        fprintf(stderr, "[HOST] %s\nEditions: original or remastered\n", err);
        ok = -1;
        ed = BW_ED_ORIGINAL;
    } else {
        ed = bw_edition();
        bw_ws_init(0, 0);               /* the window's shape (Remastered widescreen) */
    }
    if (ed == BW_ED_ORIGINAL)
        snprintf(s_title, sizeof s_title, "Blood Wake");
    else
        snprintf(s_title, sizeof s_title, "Blood Wake (%s)", bw_edition_title(ed));
    return ok;
}

/* ---- the launcher screen ------------------------------------------------- */

static int launcher_wanted(void)
{
    const char *e = getenv("BW_LAUNCHER");
    return !(e && e[0] == '0');
}

/* The controllers, opened and looked for again (every 500 ms) by the input
 * layer's first and later reads: without a boot nothing else reads them, and
 * the launcher screen (Dear ImGui) needs them open. */
static void pads_poll(void)
{
    struct bw_rm_pad p;
    int i;
    for (i = 0; i < BW_RM_PADS; i++)
        bw_pad_read(i, &p);
}

/* Shows the launcher screen until Play (1) or Quit or a closed window (0). */
static int launcher_loop(int countdown, const char *note)
{
    int action = BW_LAUNCH_NONE;
    SDL_SetWindowTitle(s_win, s_title);
    pads_poll();                        /* before the screen looks for them */
    if (!bw_launcher_open(s_win, s_ren, countdown))
        return 1;                       /* no screen: play, as before */
    bw_launcher_note(note);
    if (s_audio)
        bw_lsound_start(s_audio_rate);
    SDL_ShowCursor(SDL_ENABLE);
    while (action == BW_LAUNCH_NONE && !s_quit) {
        SDL_Event ev;
        if (s_raise) {
            s_raise = 0;
            SDL_RestoreWindow(s_win);
            SDL_RaiseWindow(s_win);
        }
        /* Minimized: nothing to draw, so wait for an event. */
        if (SDL_GetWindowFlags(s_win) & SDL_WINDOW_MINIMIZED) {
            if (SDL_WaitEventTimeout(&ev, 250))
                SDL_PushEvent(&ev);
        }
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                s_quit = 1;
                break;
            }
            if (ev.type == SDL_KEYDOWN && !ev.key.repeat
                    && (ev.key.keysym.sym == SDLK_F11
                        || (ev.key.keysym.sym == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT)))) {
                toggle_fullscreen();
                continue;
            }
            if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
                set_focus(1);
            else if (ev.type == SDL_WINDOWEVENT
                     && (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST
                         || ev.window.event == SDL_WINDOWEVENT_MINIMIZED))
                set_focus(0);
            bw_launcher_event(&ev);
        }
        pads_poll();
        if (!s_quit)
            action = bw_launcher_frame();   /* presents with vsync: paces the loop */
    }
    bw_launcher_close();
    bw_lsound_stop();
    black();
    s_cursor_want = -1;
    cursor_apply();
    if (action == BW_LAUNCH_PLAY_SAFE)
        s_play_safe = 1;                /* (--safe's stays for the first game either way) */
    return (action == BW_LAUNCH_PLAY || action == BW_LAUNCH_PLAY_SAFE) && !s_quit;
}

/* ---- one game: the boots, following the game's reboots ---------------------- */

/* A boot's environment: the host's, with its channel (BW_REMOTE_FDS), its
 * launch request, the sandbox fallback, and no display. NULL-terminated,
 * freed by env_free. */
static char **boot_env(int lfd, int boot)
{
    extern char **environ;
    static const char *const drop[] = { "BW_REMOTE_FDS=", "BW_SANDBOX=", "DISPLAY=",
                                        "WAYLAND_DISPLAY=", "XAUTHORITY=",
                                        "BW_LAUNCH_DATA_FILE=" };
    int n = 0, i, k, keep_lf = lfd < 0 && boot == 1;
    char **e;
    char lf[64];
    while (environ[n])
        n++;
    e = calloc((size_t)n + 4, sizeof *e);
    if (!e)
        return NULL;
    for (i = 0, k = 0; i < n; i++) {
        size_t d;
        int skip = 0;
        for (d = 0; d < sizeof drop / sizeof drop[0]; d++)
            if (!strncmp(environ[i], drop[d], strlen(drop[d])))
                skip = !(keep_lf && d == sizeof drop / sizeof drop[0] - 1)
                       && !(d == 1 && !s_boot_unboxed);   /* BW_SANDBOX: the player's own */
        if (!skip)
            e[k++] = strdup(environ[i]);
    }
    e[k++] = strdup("BW_REMOTE_FDS=3,4");
    if (s_boot_unboxed)
        e[k++] = strdup("BW_SANDBOX=0");
    if (lfd >= 0) {
        /* The same descriptor either way; /proc/self/fd/ says "a reboot" to
         * the game's first-boot check (bw_cheat_hooks.c), /dev/fd/ is
         * --start's file, a first boot. */
        snprintf(lf, sizeof lf, "BW_LAUNCH_DATA_FILE=%s%d",
                 s_launch_is_start ? "/dev/fd/" : "/proc/self/fd/", BW_RM_LAUNCH_FD);
        e[k++] = strdup(lf);
    }
    e[k] = NULL;
    for (i = 0; i < k; i++)
        if (!e[i]) {
            while (k--)
                free(e[k]);
            free(e);
            return NULL;
        }
    return e;
}

static void env_free(char **e)
{
    int i;
    for (i = 0; e && e[i]; i++)
        free(e[i]);
    free(e);
}

/* A boot: the executable again, with its end of the channel at fd 3 and 4
 * (BW_REMOTE_FDS), its launch request at BW_RM_LAUNCH_FD (lfd, -1: none;
 * boot 1 then keeps the environment's BW_LAUNCH_DATA_FILE), stdin from nul
 * and its output to the log. A boot has no display of its own (its frames
 * are the host's): it isn't told of one, so nothing in it (Mesa's
 * device_select layer) connects to the desktop. Started by the spawner,
 * outside the host's sandbox (bw_spawner.h), else forked here. Its process
 * id, or -1. */
static pid_t spawn_boot(const char *exe, int csock, int cmem, int lfd, int nul, int boot)
{
    char **env = boot_env(lfd, boot);
    pid_t pid;
    if (!env)
        return -1;
    if (bw_spawner_up()) {
        pid = bw_spawner_spawn(env, csock, cmem, lfd, nul, s_log, s_boot_unboxed);
        if (pid > 0 || bw_spawner_up()) {
            env_free(env);
            return pid;
        }
        /* the helper is gone: forked here, as without one */
    }
    pid = fork();
    if (pid == 0) {
        char *argv[] = { (char *)exe, NULL };
        int hs, hm;
        /* A boot doesn't outlive the host (a crash of the host's own). */
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1)
            _exit(1);
        /* By way of high numbers (closed on exec), so none overwrites
         * another; dup2's copies stay open across exec, every other
         * descriptor here closes there (CLOEXEC). */
        hs = fcntl(csock, F_DUPFD_CLOEXEC, 100);
        hm = fcntl(cmem, F_DUPFD_CLOEXEC, 100);
        if (hs < 0 || hm < 0 || dup2(hs, 3) != 3 || dup2(hm, 4) != 4)
            _exit(126);
        if (lfd >= 0) {
            int hl = fcntl(lfd, F_DUPFD_CLOEXEC, 100);
            if (hl < 0 || dup2(hl, BW_RM_LAUNCH_FD) != BW_RM_LAUNCH_FD)
                _exit(126);
        }
        if (nul >= 0)
            dup2(nul, 0);
        if (s_log >= 0) {
            dup2(s_log, 1);
            dup2(s_log, 2);
        }
        execve(exe, argv, env);
        _exit(127);
    }
    env_free(env);
    return pid;
}

/* waitpid(pid, status, WNOHANG) and kill, for a boot from either. */
static pid_t boot_poll(pid_t pid, int *status)
{
    return bw_spawner_up() ? bw_spawner_poll(pid, status) : waitpid(pid, status, WNOHANG);
}

static void boot_kill(pid_t pid, int sig)
{
    if (bw_spawner_up())
        bw_spawner_kill(pid, sig);
    else
        kill(pid, sig);
}

enum { GAME_QUIT, GAME_ENDED, GAME_STOPPED, GAME_GPU, GAME_NOSTART };

static int run_game(const char *exe, const char *logname, const char *logfull, int boots,
                    int nul, int *code_out)
{
    int boot, result = GAME_ENDED, code = 0, failstart = env_int("BW_TEST_FAILSTART", 0);

    rotate_log(logname);
    s_log = open(logname, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (s_log < 0)
        fprintf(stderr, "[HOST] cannot write %s (%s): the boots' output goes here\n",
                logfull, strerror(errno));
    logf_host("=== [HOST] %s ===\n", bw_build_line());
    s_launch_len = 0;
    s_launch_is_start = 0;
    if (s_start_len && getenv("BW_LAUNCH_DATA_FILE")) {   /* the first game, --start */
        memcpy(s_launch, s_start, s_start_len);
        s_launch_len = s_start_len;
        s_launch_is_start = 1;
    }
    if (s_play_safe)
        logf_host("=== [HOST] safe mode: Original, in a window, nothing extra (%s) ===\n",
                  bw_settings_path() ? bw_settings_path() : "no file");
    state_begin(bw_edition() == BW_ED_ORIGINAL ? "original" : "remastered");
    s_boot_unboxed = 0;

    for (boot = 1; !s_quit && (boots <= 0 || boot <= boots); boot++) {
        int status = 0, csock, cmem, lfd;
        time_t quit_at = 0;
        s_launch_new = 0;
        s_boot = boot;
        logf_host("\n=== [HOST] boot %d%s ===\n", boot,
                  boot > 1 ? " (the game's own reboot)" : "");
        printf("Boot %d%s ...\n", boot, boot > 1 ? " (the game's own reboot)" : "");
        fflush(stdout);
        fflush(stderr);
        if (!channel_open(&csock, &cmem)) {
            result = GAME_NOSTART;
            break;
        }
        /* The last boot's reboot request, for this one (the first boot:
         * --start's file, if any, read before the sandbox; else
         * BW_LAUNCH_DATA_FILE as it is). */
        lfd = launch_fd();
        if (boot > 1 && lfd < 0)
            logf_host("[HOST] boot %d: the reboot request could not be passed on (%s); "
                      "a cold boot\n", boot, strerror(errno));
        s_child = spawn_boot(exe, csock, cmem, lfd, nul, boot);
        close(csock);
        close(cmem);
        if (lfd >= 0)
            close(lfd);
        if (s_child < 0) {
            logf_host("\n=== [HOST] could not start %s (%s) ===\n", exe, strerror(errno));
            fprintf(stderr, "[HOST] could not start the game: %s\n", strerror(errno));
            s_child = 0;
            channel_close();
            result = GAME_NOSTART;
            break;
        }
        send_size();
        send_msg(BW_RM_FOCUS, s_focus, 0, 0, 0);
        if (failstart) {
            /* BW_TEST_FAILSTART=1: a start that never reaches the title
             * (contract 4's test switch, for the safe-mode offer). */
            Uint32 t0 = SDL_GetTicks();
            while (boot_poll(s_child, &status) == 0 && SDL_GetTicks() - t0 < 1000)
                pump(20);
            boot_kill(s_child, SIGKILL);
            logf_host("\n=== [HOST] BW_TEST_FAILSTART=1: ended boot %d before the title "
                      "(test switch) ===\n", boot);
        }
        for (;;) {
            pid_t r = boot_poll(s_child, &status);
            if (r == s_child || (r < 0 && errno != EINTR))
                break;
            pump(2);
            if (s_quit || s_end) {
                if (!quit_at)
                    quit_at = time(NULL);
                else if (time(NULL) - quit_at > 5)
                    boot_kill(s_child, SIGKILL);       /* it didn't close itself */
            }
        }
        s_child = 0;
        read_messages_n(1);               /* what it sent just before it ended */
        channel_close();
        /* A pad keeps its last rumble until someone sets it, so a boot that
         * ends mid-rumble (a crash above all) could leave it buzzing. */
        xbox_InputRumbleAllOff("boot ended");
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        logf_host("[HOST] boot %d ended (%s %d)\n", boot,
                  WIFEXITED(status) ? "exit code" : "signal",
                  WIFEXITED(status) ? code : WTERMSIG(status));
        black();
        SDL_SetWindowTitle(s_win, s_title);
        s_cursor_want = -1;
        cursor_apply();
        if (s_quit) {
            result = GAME_QUIT;
            break;
        }
        if (s_end) {                      /* the quit hold, Quit Game: no reboot, whatever it asked */
            printf("The game ended (%s).\n", s_end == 2 ? "Quit Game" : "quit hold");
            s_end = 0;
            fflush(stdout);
            result = GAME_ENDED;
            code = 0;
            break;
        }
        /* The sandbox's fallback, as safe mode is the settings': a boot that
         * stopped before the title with its sandbox gets one more try
         * without it (the same boot, the same reboot request). Graphics
         * drivers and overlays differ more than any test covers. Not when
         * BW_SANDBOX says what it wants, nor for the failed-start test. */
        if (!s_launch_new && !s_reached && !s_boot_unboxed && !failstart
                && (code != 0 || !WIFEXITED(status)) && !getenv("BW_SANDBOX")
                && bw_sandbox_wanted()) {
            logf_host("\n=== [HOST] boot %d stopped before the title: once more without its "
                      "sandbox ===\n", boot);
            printf("The game stopped before its title: once more without the sandbox ...\n");
            fflush(stdout);
            s_boot_unboxed = 1;
            boot--;                       /* (launch_fd: the last request again) */
            continue;
        }
        if (!s_launch_new) {
            if (code == BW_EXIT_NO_GPU || code == BW_EXIT_GPU_LOST) {
                logf_host("\n=== [HOST] boot %d ended: graphics device %s (exit %d) ===\n", boot,
                          code == BW_EXIT_NO_GPU ? "unsupported" : "lost", code);
                printf("The game ended: graphics device %s (exit code %d).\n",
                       code == BW_EXIT_NO_GPU ? "unsupported" : "lost", code);
                result = GAME_GPU;
                break;
            }
            /* The game ended without asking to reboot: Quit Game (Remastered,
             * exit code 0), or a crash or failure. */
            logf_host("\n=== [HOST] boot %d %s (%s %d) ===\n", boot,
                      code == 0 && WIFEXITED(status) ? "ended" : "stopped",
                      WIFEXITED(status) ? "exit code" : "signal",
                      WIFEXITED(status) ? code : WTERMSIG(status));
            if (code != 0 || !WIFEXITED(status)) {
                printf("The game stopped (%s %d) without asking to reboot. Its log: %s\n",
                       WIFEXITED(status) ? "exit code" : "signal",
                       WIFEXITED(status) ? code : WTERMSIG(status), logfull);
                result = GAME_STOPPED;
            } else
                printf("The game ended.\n");
            break;
        }
    }
    if (!s_quit && result == GAME_ENDED && boots > 0 && boot > boots) {
        logf_host("\n=== [HOST] stopped after %d boots (BW_HOST_BOOTS, a test cap) ===\n", boots);
        printf("Stopped after %d boots (BW_HOST_BOOTS).\n", boots);
    }
    if (s_log >= 0)
        close(s_log);
    s_log = -1;
    *code_out = code;
    return result;
}

/* ---- the graphics warm-up (bw_warmup.h) ---------------------------------- */

enum { WARM_OK, WARM_FAILED, WARM_SKIP };

/* The warm-up screen: its events and one frame. 1 if B or Esc skipped. */
static int warm_frame(float frac, int scene, int scenes)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            s_quit = 1;
            continue;
        }
        if (ev.type == SDL_KEYDOWN && !ev.key.repeat
                && (ev.key.keysym.sym == SDLK_F11
                    || (ev.key.keysym.sym == SDLK_RETURN && (ev.key.keysym.mod & KMOD_ALT)))) {
            toggle_fullscreen();
            continue;
        }
        if (ev.type == SDL_WINDOWEVENT && ev.window.event == SDL_WINDOWEVENT_FOCUS_GAINED)
            set_focus(1);
        else if (ev.type == SDL_WINDOWEVENT
                 && (ev.window.event == SDL_WINDOWEVENT_FOCUS_LOST
                     || ev.window.event == SDL_WINDOWEVENT_MINIMIZED))
            set_focus(0);
        bw_launcher_event(&ev);
    }
    if (s_raise) {
        s_raise = 0;
        SDL_RestoreWindow(s_win);
        SDL_RaiseWindow(s_win);
    }
    if (SDL_GetWindowFlags(s_win) & SDL_WINDOW_MINIMIZED) {
        SDL_Delay(30);                  /* nothing to draw; vsync wouldn't pace the loop */
        return 0;
    }
    bw_launcher_warmup(frac, scene, scenes);
    return bw_launcher_frame() == BW_LAUNCH_SKIP;
}

/* One scene: its boots (the first from its launch record, then the game's
 * own reboots it follows) until its time is up. done_s: the scenes' time
 * before it, for the progress; this scene's is added. */
static int warm_scene(const char *exe, int nul, int i, const char *root, int *done_s, int total)
{
    const bw_warm_scene *sc = bw_warm_scene_at(i);
    char dir[4096], saves[4200], num[16];
    Uint32 t0 = SDL_GetTicks();
    int boot, result = WARM_OK;

    snprintf(dir, sizeof dir, "%s/%s-%s", root, sc->edition, sc->name);
    bw_warm_remove_tree(dir);
    if (mkdir(dir, 0700) != 0) {
        logf_host("[HOST] warm-up: cannot make %s (%s)\n", dir, strerror(errno));
        *done_s += sc->seconds;
        return WARM_FAILED;
    }
    snprintf(saves, sizeof saves, "%s/saves", dir);
    /* As a game starts (session_settings), the scene's switches first so they
     * win over the settings file: its own saves (the player's are never
     * touched), silent, the same scene on every PC. */
    env_restore();
    unsetenv("BW_LAUNCH_DATA_FILE");
    unsetenv("RECOMP_PAD_LIVE");
    setenv("BW_UNATTENDED", "1", 1);
    setenv("BW_EDITION", sc->edition, 1);
    setenv("RECOMP_SAVE_DIR", saves, 1);
    setenv("BW_EDITION_SAVE_ROOT", saves, 1);
    snprintf(num, sizeof num, "%d", sc->pads);
    setenv("RECOMP_USB_PADS", num, 1);
    setenv("BW_AUDIO_GAIN_DB", "-120", 1);
    setenv("BW_SEED", "1", 1);
    setenv("RECOMP_FULLSCREEN", "0", 1);
    if (sc->script)
        setenv("RECOMP_PAD_SCRIPT", sc->script, 1);
    else
        unsetenv("RECOMP_PAD_SCRIPT");
    bw_settings_apply();
    package_disc();
    s_launch_len = bw_warm_record(i, s_launch, sizeof s_launch);
    s_launch_is_start = 0;

    for (boot = 1; boot <= 1 + sc->follow && result == WARM_OK; boot++) {
        int left = sc->seconds - (int)((SDL_GetTicks() - t0) / 1000), status = 0, code;
        int csock, cmem, lfd, closing = 0, over = 0;
        Uint32 b0 = SDL_GetTicks(), close_t = 0;
        if (left < 5)
            break;
        snprintf(num, sizeof num, "%d", left);
        setenv("BW_RUN_SECONDS", num, 1);   /* the game's own limit (exit code 124) */
        s_launch_new = 0;
        logf_host("\n=== [HOST] warm-up: %s %s, boot %d (%d s left) ===\n", sc->edition,
                  sc->name, boot, left);
        if (!channel_open(&csock, &cmem)) {
            result = WARM_FAILED;
            break;
        }
        lfd = launch_fd();
        if (lfd < 0) {
            logf_host("[HOST] warm-up: no launch record for the boot (%s)\n", strerror(errno));
            close(csock);
            close(cmem);
            channel_close();
            result = WARM_FAILED;
            break;
        }
        s_child = spawn_boot(exe, csock, cmem, lfd, nul, boot);
        close(csock);
        close(cmem);
        close(lfd);
        if (s_child < 0) {
            logf_host("[HOST] warm-up: could not start %s (%s)\n", exe, strerror(errno));
            s_child = 0;
            channel_close();
            result = WARM_FAILED;
            break;
        }
        send_size();
        send_msg(BW_RM_FOCUS, 1, 0, 0, 0);
        for (;;) {
            pid_t r = boot_poll(s_child, &status);
            Uint32 now = SDL_GetTicks();
            int el = (int)((now - t0) / 1000);
            if (r == s_child || (r < 0 && errno != EINTR))
                break;
            read_messages();
            pads_publish();
            if (el > sc->seconds)
                el = sc->seconds;
            if (warm_frame((float)(*done_s + el) / (float)total, i + 1, bw_warm_scenes()) || s_quit)
                result = WARM_SKIP;
            if (result == WARM_SKIP && !closing) {
                closing = 1;
                close_t = now;
                send_msg(BW_RM_CLOSE, 0, 0, 0, 0);
            } else if (!closing && now - b0 > (Uint32)(left + 45) * 1000u) {
                logf_host("[HOST] warm-up: ran over time; stopped (its shaders so far are kept)\n");
                over = closing = 1;
                close_t = now;
                boot_kill(s_child, SIGKILL);
            }
            if (closing && now - close_t > 5000)
                boot_kill(s_child, SIGKILL);       /* it didn't close itself */
        }
        s_child = 0;
        read_messages_n(1);
        channel_close();
        code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        logf_host("[HOST] warm-up boot ended (%s %d)\n", WIFEXITED(status) ? "exit code" : "signal",
                  WIFEXITED(status) ? code : WTERMSIG(status));
        if (result != WARM_OK || over)
            break;
        if (code != 0 && code != 124) {     /* 124: the run limit (main.c) */
            result = WARM_FAILED;
            break;
        }
        if (!s_launch_new)
            break;
    }
    *done_s += sc->seconds;
    bw_warm_remove_tree(dir);
    return result;
}

/* The warm-up, when the record lacks the settings' signature (forced:
 * whatever it says). 0 if the window was closed, else 1 (go on). Leaves the
 * environment as the host started (the caller applies the settings). */
static int warm_up(const char *exe, int nul, int forced)
{
    char sig[1024], root[4096];
    const char *dir = bw_warm_cache_dir(), *e = getenv("BW_WARMUP");
    int before, after, i, n = bw_warm_scenes(), total = bw_warm_total_seconds(), done = 0;
    int failed = 0, failed_rem = 0, skipped = 0;
    Uint32 t0;

    if (!forced && e && !strcmp(e, "0"))
        return 1;
    if (!dir) {
        if (forced)
            printf("The shader cache is off (BW_GPU_PSCACHE=0): there is nothing to prepare.\n");
        return 1;
    }
    if (!bw_launcher_signature(sig, sizeof sig))
        snprintf(sig, sizeof sig, "none");
    /* and the shader compiler's file: another vkd3d misses in the shader
     * cache (its tag, bw_linux_compat.h), so it gets a warm-up again */
    {
        char id[64];
        size_t len = strlen(sig);
        if (bw_vkd3d_identity(id, sizeof id) && len + strlen(id) + 8 < sizeof sig)
            snprintf(sig + len, sizeof sig - len, "|vkd3d:%s", id);
    }
    if (!forced && (bw_warm_stamp_has(dir, "warmed", sig) || bw_warm_stamp_has(dir, "declined", sig)))
        return 1;
    /* No record yet, but shaders already cached: games were played before
     * there was a warm-up, so these settings count as prepared (recorded);
     * a later change to them still gets one. */
    if (!forced && !bw_warm_stamp_any(dir) && bw_warm_cache_count(dir) > 0) {
        bw_warm_stamp_add(dir, "warmed", sig);
        printf("Shaders already cached by earlier games: no compiling now.\n");
        return 1;
    }
    if (!bw_dir_sub(BW_DIR_STATE, "warmup", root, sizeof root))
        snprintf(root, sizeof root, "%s", "warmup");
    mkdir(root, 0700);
    if (!bw_launcher_open(s_win, s_ren, 0))
        return 1;
    SDL_SetWindowTitle(s_win, "Blood Wake - compiling shaders");
    SDL_ShowCursor(SDL_ENABLE);
    rotate_log("warmup.log");
    s_log = open("warmup.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    printf("Compiling shaders (once): %d short scenes, about %d minutes; B or Esc skips.\n", n,
           (total + 59) / 60);
    fflush(stdout);
    logf_host("=== [HOST] the graphics warm-up: %d scenes, shader cache %s, settings: %s ===\n", n,
              dir, sig);
    before = bw_warm_cache_count(dir);
    t0 = SDL_GetTicks();
    s_warming = 1;
    for (i = 0; i < n && !skipped && !s_quit; i++) {
        int r = warm_scene(exe, nul, i, root, &done, total);
        if (r == WARM_FAILED) {
            failed++;
            failed_rem += strcmp(bw_warm_scene_at(i)->edition, "original") != 0;
            logf_host("[HOST] warm-up: %s %s had a problem\n", bw_warm_scene_at(i)->edition,
                      bw_warm_scene_at(i)->name);
        }
        skipped = r == WARM_SKIP;
    }
    s_warming = 0;
    after = bw_warm_cache_count(dir);
    env_restore();
    s_launch_len = 0;
    if (s_quit)
        ;
    else if (skipped) {
        if (!forced)
            bw_warm_stamp_add(dir, "declined", sig);
        printf("Shader compiling skipped (bloodwake --warm-up runs it).\n");
        logf_host("\n=== [HOST] warm-up skipped ===\n");
    } else {
        /* On record when every Remastered scene ran (a scene stopped for
         * time still counts: its shaders so far are kept). */
        int recorded = !failed_rem && after >= 0 && bw_warm_stamp_add(dir, "warmed", sig);
        char msg[256];
        snprintf(msg, sizeof msg, "Shaders compiled: %d new (%d in the cache), in %u s%s",
                 before >= 0 && after >= 0 ? after - before : 0, after < 0 ? 0 : after,
                 (SDL_GetTicks() - t0) / 1000,
                 failed ? "; a scene had a problem (see warmup.log)" : "");
        printf("%s.\n", msg);
        logf_host("\n=== [HOST] %s%s ===\n", msg, recorded ? "" : " (not recorded)");
    }
    fflush(stdout);
    if (s_log >= 0)
        close(s_log);
    s_log = -1;
    rmdir(root);
    bw_launcher_close();
    black();
    SDL_SetWindowTitle(s_win, s_title);
    s_cursor_want = -1;
    cursor_apply();
    return !s_quit;
}

int bw_host_main(void)
{
    char exe[4096], logfull[4096], note[512] = "";
    const char *logname = getenv("BW_HOST_LOG");
    int boots = env_int("BW_HOST_BOOTS", 0), linger = env_int("BW_HOST_LINGER", 1);
    int launcher = launcher_wanted(), at_launch, game, result = 0, nul, code = 0;
    int start_none;
    const char *wu = getenv("BW_WARMUP");
    int warm_only = wu && !strcmp(wu, "only");
    ssize_t n;

    /* This process is no boot, whatever it inherited: settled once here,
     * before the input layer asks. */
    unsetenv("BW_REMOTE_FDS");
    (void)bw_remote_child();
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0 || n >= (ssize_t)sizeof exe - 1) {
        fprintf(stderr, "[HOST] cannot find the game's own executable\n");
        return 1;
    }
    exe[n] = 0;
    session_folders();
    if (!take_session())
        return 0;
    quiet_terminal(warm_only);
    fprintf(stderr, "[HOST] %s\n", bw_build_line());   /* host.log's first line */
    /* The boots' spawner, before anything else starts a thread, and before
     * the host's sandbox: the boots then aren't in it (bw_spawner.h). */
    if (!bw_spawner_start())
        fprintf(stderr, "[SPAWN] no spawner: the boots start from the host, inside its sandbox\n");
    if (!logname || !*logname)
        logname = "play.log";
    if (logname[0] == '/' || !realpath(".", logfull)
            || strlen(logfull) + strlen(logname) + 2 > sizeof logfull)
        snprintf(logfull, sizeof logfull, "%s", logname);
    else
        strcat(strcat(logfull, "/"), logname);

    /* The environment every game starts from (no BW_HOST: a boot must not
     * become a host). The settings file goes on top for each game. */
    unsetenv("BW_HOST");
    if (launcher)
        session_settings_file();
    env_snapshot();
    at_launch = launcher ? bw_launcher_at_launch() : BW_AT_LAUNCH_START;
    if (launcher && getenv("BW_LAUNCHER_MENU"))
        at_launch = BW_AT_LAUNCH_MENU;      /* --menu */
    s_play_safe = env_int("BW_SAFE", 0) != 0;   /* --safe: the first game */
    if (launcher && !s_play_safe && at_launch != BW_AT_LAUNCH_MENU && bw_launcher_safe_offer())
        at_launch = BW_AT_LAUNCH_MENU;      /* the last two starts failed: Play asks first */
    start_none = session_settings(1) != 0;

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    bw_hdmabuf_hint();                   /* OpenGL on EGL: shared images (bw_host_dmabuf.h) */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[HOST] no display: %s\n", SDL_GetError());
        return tty_end(1);
    }
    if (!make_window()) {
        SDL_Quit();
        return tty_end(1);
    }
    xbox_InputSetMainPump(1);            /* this thread pumps SDL's events */
    audio_open();
    /* The host's sandbox (bw_sandbox.h), once its window and sound are open:
     * whatever the desktop is, it can't stop the game from showing. */
    read_start();
    bw_sandbox_apply(BW_SANDBOX_HOST);
    SDL_EnableScreenSaver();
    nul = open("/dev/null", O_RDONLY | O_CLOEXEC);

    if (warm_only) {                    /* --warm-up: that alone */
        warm_up(exe, nul, 1);
        s_quit = 1;
    }
    for (game = 1; !s_quit; game++) {
        int r;
        /* The launcher screen: at the start as [launcher] at_launch says,
         * after a game always. A wrong edition from the command line shows
         * it too, with the reason. */
        if (launcher && (game > 1 || at_launch != BW_AT_LAUNCH_START || start_none)) {
            if (start_none && !note[0])
                snprintf(note, sizeof note, "Unknown edition (BW_EDITION): see %s.", details());
            if (!launcher_loop(game == 1 && at_launch == BW_AT_LAUNCH_COUNTDOWN && !start_none,
                               note[0] ? note : NULL))
                break;
            note[0] = 0;
            if (!s_play_safe && !warm_up(exe, nul, 0))   /* once per shader settings */
                break;
            start_none = session_settings(game) != 0;
            if (start_none)
                continue;
            {
                const char *fs = getenv("RECOMP_FULLSCREEN");
                int want = fs && *fs && *fs != '0';
                if (want != s_full)
                    toggle_fullscreen();
            }
        } else if (game > 1)
            break;                          /* no launcher: one game, as before */
        else if (launcher && !start_none && !s_play_safe) {  /* At launch: start: warm-up first */
            if (!warm_up(exe, nul, 0))
                break;
            start_none = session_settings(game) != 0;
        }
        if (start_none)
            break;
        r = run_game(exe, logname, logfull, boots, nul, &code);
        s_play_safe = 0;                    /* safe mode is for one game */
        if (s_sandbox_off_now && launcher && r != GAME_QUIT) {
            snprintf(note, sizeof note, "The game started only without its sandbox, so it is off "
                     "now: Settings > Launcher > Sandbox.");
            s_sandbox_off_now = 0;
        }
        if (r == GAME_QUIT)
            break;
        if (r == GAME_GPU) {
            snprintf(note, sizeof note,
                     "The game ended: the graphics device is %s (exit code %d).",
                     code == BW_EXIT_NO_GPU ? "not supported" : "lost", code);
            result = code;
        } else if (r == GAME_STOPPED) {
            snprintf(note, sizeof note,
                     "The game stopped unexpectedly (code %d). Its log: %s", code, logfull);
            result = code;
        } else if (r == GAME_NOSTART) {
            snprintf(note, sizeof note, "The game could not be started: see %s.", details());
            result = 1;
        } else
            result = 0;
        if (!launcher)
            break;
    }
    if (nul >= 0)
        close(nul);
    /* Without the launcher screen a failed game keeps its window, titled so,
     * as before (BW_HOST_LINGER=0: exit at once, for scripts). */
    if (!launcher && (result != 0 || start_none) && linger && !s_quit) {
        char title[128];
        snprintf(title, sizeof title, "Blood Wake - %s (see %s)",
                 start_none ? "not started" : "stopped", start_none ? details() : "play.log");
        SDL_SetWindowTitle(s_win, title);
        while (!s_quit)
            pump(250);
    }
    if (s_audio)
        SDL_CloseAudioDevice(s_audio);
    bw_hdmabuf_quit();
    if (s_tex)
        SDL_DestroyTexture(s_tex);
    SDL_DestroyRenderer(s_ren);
    SDL_DestroyWindow(s_win);
    SDL_Quit();
    return tty_end(result);
}
