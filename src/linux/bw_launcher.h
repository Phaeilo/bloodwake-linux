/* bw_launcher.h - the launcher screen in the play host (linux-port branch).
 *
 * Drawn with Dear ImGui into the host's own window and renderer, before the
 * game and again after it: Play, Settings, Quit; the settings list built from
 * bw_settings.c's table; the countdown that starts the game by itself. It
 * reads and writes settings.ini (bw_settings_file.h) and nothing else; the
 * host starts the game. Controller first (D-pad, A, B, START), keyboard and
 * mouse too. */
#ifndef BW_LAUNCHER_H
#define BW_LAUNCHER_H

#include <SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BW_LAUNCH_NONE = 0,         /* keep showing the screen */
    BW_LAUNCH_PLAY,             /* settings saved: start the game */
    BW_LAUNCH_QUIT,             /* close everything */
    BW_LAUNCH_SKIP,             /* the warm-up screen: skip it */
    BW_LAUNCH_PLAY_SAFE,        /* settings saved: start the game in safe mode */
};

/* What [launcher] at_launch asks for when the host starts. */
enum {
    BW_AT_LAUNCH_MENU = 0,      /* show the screen and wait */
    BW_AT_LAUNCH_COUNTDOWN,     /* show it and start after 5 seconds */
    BW_AT_LAUNCH_START,         /* skip it */
};

/* The settings file's choice; MENU when there is no file (the first run). */
int bw_launcher_at_launch(void);

/* 1 when the last two starts didn't reach the title (start_state.ini beside
 * the settings file): Play then asks whether to start in safe mode. */
int bw_launcher_safe_offer(void);

/* Opens the screen on the host's window. countdown: start the countdown.
 * 0 on failure (the host then plays without it). */
int bw_launcher_open(SDL_Window *win, SDL_Renderer *ren, int countdown);

/* A line shown under the title until the next Play (NULL clears it): why the
 * last game ended, for one. */
void bw_launcher_note(const char *text);

/* Each SDL event while the screen is up. */
void bw_launcher_event(const SDL_Event *ev);

/* Draws and presents one frame; BW_LAUNCH_*. */
int bw_launcher_frame(void);

/* The graphics warm-up: the settings its shaders depend on, as one line
 * ("graphics.antialiasing=msaa ..."), from the settings file (the open
 * screen's choices while it is up). 0 if the game names none. */
int bw_launcher_signature(char *out, int n);

/* Shows (and updates) the warm-up's screen instead of the menus: how far
 * (0..1, the bar) and which scene of how many (the line). B or Esc on it:
 * BW_LAUNCH_SKIP. */
void bw_launcher_warmup(float frac, int scene, int scenes);

/* Gives the window back to the host. */
void bw_launcher_close(void);

#ifdef __cplusplus
}
#endif
#endif
