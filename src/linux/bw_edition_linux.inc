/* linux-port: included by src/bw_edition.c (upstream's) on Linux, before
 * bw_edition_prepare_saves; it uses that file's statics.
 *
 * Each edition's disk in $XDG_DATA_HOME/bloodwake/saves/<edition> (Original's
 * too), and its Z: unpack cache and partition images in
 * $XDG_CACHE_HOME/bloodwake/disc/<edition> (the carried kernel_path.c reads
 * RECOMP_CACHE_DIR): the saves alone are what can't be rebuilt. A new edition
 * starts with a copy of Original's saves, as on Windows. The test overrides
 * (BW_EDITION_SAVE_ROOT, RECOMP_SAVE_DIR) keep upstream's way: the caller
 * comes here only without them. 0: no XDG data folder (the toolkit's default). */
#include "bw_paths_linux.h"

static int bw_linux_saves(char *root8, size_t n)
{
    static char c8[3 * MAX_PATH];
    char sub[64], o8[3 * MAX_PATH];
    wchar_t orig_user[MAX_PATH], user[MAX_PATH];
    snprintf(sub, sizeof sub, "saves/%s", s_names[s_edition]);
    if (!bw_dir_sub(BW_DIR_DATA, sub, root8, n)) {
        fprintf(stderr, "[ED] saves: no XDG data folder; the toolkit's default\n");
        return 0;
    }
    snprintf(sub, sizeof sub, "disc/%s", s_names[s_edition]);
    if (bw_dir_sub(BW_DIR_CACHE, sub, c8, sizeof c8))
        setenv("RECOMP_CACHE_DIR", c8, 1);
    else
        c8[0] = 0;
    if (s_edition != BW_ED_ORIGINAL
            && bw_dir_sub(BW_DIR_DATA, "saves/original", o8, sizeof o8)
            && MultiByteToWideChar(CP_UTF8, 0, o8, -1, orig_user, MAX_PATH)
            && MultiByteToWideChar(CP_UTF8, 0, root8, -1, user, MAX_PATH))
        import_original(orig_user, user);
    fprintf(stderr, "[ED] saves: %s in %s; its disc cache in %s\n", s_titles[s_edition],
            root8, c8[0] ? c8 : "the saves' folder (no cache folder)");
    fflush(stderr);
    return 1;
}
