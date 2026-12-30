/* bw_warmup.h - the graphics warm-up's pieces (linux-port branch).
 *
 * tools/bw_warmup.py in the play host: a few short scenes, played hidden,
 * so the game's pixel shaders are compiled and cached before the first real
 * play (each new combiner state costs 15-60 ms to compile the first time a
 * frame needs it, and a new scene needs a dozen at once). The host runs the
 * scenes as boots (bw_host_linux.c), the launcher screen shows the progress;
 * this file has the scene list, their launch data, the shader cache's count
 * and the record of what a warm-up prepared (warmup.ini in the cache folder,
 * the same file as the Python tool's). */
#ifndef BW_WARMUP_H
#define BW_WARMUP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name, *edition;  /* "mission23", "original" */
    int pads;                    /* the USB pads the scene's game sees */
    const char *script;          /* RECOMP_PAD_SCRIPT, or NULL */
    int seconds;                 /* its limit from its first boot's start */
    int follow;                  /* the game's own reboots to follow */
} bw_warm_scene;

int bw_warm_scenes(void);
const bw_warm_scene *bw_warm_scene_at(int i);
int bw_warm_total_seconds(void);

/* The scene's launch record (main.c's "BWRL" file: version 1, the image
 * path, the 3072-byte page) into rec; its length, or 0 if it doesn't fit. */
uint32_t bw_warm_record(int i, uint8_t *rec, uint32_t cap);

/* The shader cache folder (BW_GPU_PSCACHE, else $XDG_CACHE_HOME/bloodwake/
 * shaders), or NULL when the cache is off or there is no such folder. */
const char *bw_warm_cache_dir(void);

/* The pixel shaders in the folder (ps_<hex>.bin); -1 if it can't be read. */
int bw_warm_cache_count(const char *dir);

/* The record: does "warmed" or "declined" hold this signature; add it
 * (newest last, 16 kept; "warmed" drops it from "declined"). */
int bw_warm_stamp_has(const char *dir, const char *section, const char *sig);
int bw_warm_stamp_add(const char *dir, const char *section, const char *sig);
int bw_warm_stamp_any(const char *dir);      /* 1 if the record holds anything */

/* Deletes a folder and everything in it (a scene's saves). */
void bw_warm_remove_tree(const char *path);

#ifdef __cplusplus
}
#endif
#endif
