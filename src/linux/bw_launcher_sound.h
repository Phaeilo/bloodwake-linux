/* bw_launcher_sound.h - the launcher screen's music and UI sounds
 * (the Launcher tab's Menu music and Menu sounds).
 *
 * The game's own front-end sounds from the disc: music/Screens.wav loops
 * while the screen is up, and the navigation sounds come from
 * audio/screensounds_english.pak (WAVs in a "spak": Up, Down, Select, Back,
 * GoToGame, SliderBead, ...). Mixed into the host's sound output (on a
 * game's while it fades out; bw_host_linux.c). The launcher's settings
 * [launcher] music and sounds turn each off (bw_lsound_set);
 * BW_LAUNCHER_SOUND=0 turns both off whatever they say. */
#ifndef BW_LAUNCHER_SOUND_H
#define BW_LAUNCHER_SOUND_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BW_LSND_UP = 0,
    BW_LSND_DOWN,
    BW_LSND_SELECT,
    BW_LSND_BACK,
    BW_LSND_INVALID,
    BW_LSND_STEP,               /* a value changed (SliderBead) */
    BW_LSND_GO,                 /* Play (GoToGame) */
    BW_LSND_COUNT
};

/* Loads the sounds (once, in the background) from the disc folder
 * (BW_GAME_DIR) and fades the music in. Output rate: the host's. */
void bw_lsound_start(int rate);

/* Fades the music out (the screen closes); sounds still playing finish. */
void bw_lsound_stop(void);

/* The settings: the music, the UI sounds (1 on, 0 off). Any time, from the
 * screen's thread; the music fades as on stop. */
void bw_lsound_set(int music, int sounds);

/* Plays one of BW_LSND_* (again from its start if it is playing). */
void bw_lsound_play(int id);

/* The sound thread: adds the launcher's sound to n stereo frames. */
void bw_lsound_mix(int16_t *out, int n);

#ifdef __cplusplus
}
#endif
#endif
