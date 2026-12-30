/* linux-port: where the game keeps its files on Linux (XDG base directories).
 *
 *   BW_DIR_CONFIG   $XDG_CONFIG_HOME/bloodwake   settings.ini (the launcher writes, the game reads)
 *   BW_DIR_DATA     $XDG_DATA_HOME/bloodwake     saves/<edition>: only what can't be rebuilt
 *   BW_DIR_CACHE    $XDG_CACHE_HOME/bloodwake    disc/<edition>, shaders, dxvk, icall: safe to delete
 *   BW_DIR_STATE    $XDG_STATE_HOME/bloodwake    logs (the boots' working folder)
 *   BW_DIR_RUNTIME  $XDG_RUNTIME_DIR/bloodwake   session.lock (tmpfs, while a session runs)
 *
 * Each XDG variable falls back as the spec says (~/.config, ~/.local/share,
 * ~/.cache, ~/.local/state); a relative one is ignored, as the spec asks.
 * With no XDG_RUNTIME_DIR the runtime folder is the cache's run/ (it only
 * holds the lock). The folders are made on first use (mode 0700).
 *
 * Linux only: Windows keeps upstream's layout. Upstream's code asks here
 * through a one-line hook at each place that picks a folder (the settings
 * file, the saves, the shader cache, the disc cache), so the layout is
 * known in this one file. The folders and their files: LINUX.md, "Files". */
#ifndef BW_PATHS_LINUX_H
#define BW_PATHS_LINUX_H

#include <wchar.h>

#if !defined(_WIN32)

enum bw_dir {
    BW_DIR_CONFIG,
    BW_DIR_DATA,
    BW_DIR_CACHE,
    BW_DIR_STATE,
    BW_DIR_RUNTIME,
};

/* The folder, absolute and UTF-8, made if missing; NULL when no home is
 * known (no HOME and no XDG variable) or it cannot be made. */
const char *bw_dir(enum bw_dir which);

/* <folder>/<sub> into out (made if missing, with its parents); NULL as
 * above or when it does not fit. */
const char *bw_dir_sub(enum bw_dir which, const char *sub, char *out, unsigned long n);

/* Make a folder and its parents (0700 for the new ones); 0 on success. */
int bw_mkdirs(const char *path);

#endif /* !_WIN32 */
/* bw_settings.c's Linux hooks. The settings file, $XDG_CONFIG_HOME/bloodwake/
 * settings.ini, into path (n wide characters); 0 without a config folder. */
int bw_linux_settings_path_w(wchar_t *path, int n);
/* [game] disc = <folder> (the launcher's folder picker writes it) becomes
 * BW_GAME_DIR, unless that is set already. "~/" is the home folder; another
 * relative folder is taken from the config folder. NULL: nothing. */
void bw_linux_settings_disc(const char *disc);
/* That folder from [game] disc's value, into out; 0 for none or too long. */
int bw_linux_disc_path(const char *disc, char *out, size_t n);
/* The disc a package carries (build.sh: <exe>/../share/bloodwake/disc, the
 * AppImage's and the .tgz's layout), into out; 0 if there is none. */
int bw_linux_embedded_disc(char *out, size_t n);

#endif /* BW_PATHS_LINUX_H */
