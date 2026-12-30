/* linux-port: the XDG folders the game keeps its files in (bw_paths_linux.h). */
#include <windows.h>                 /* MultiByteToWideChar */
#include "bw_paths_linux.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define BW_PATHS_MAX 4096

static const struct {
    const char *xdg;            /* the variable */
    const char *fallback;       /* under $HOME when it is unset or relative */
} s_base[] = {
    [BW_DIR_CONFIG]  = { "XDG_CONFIG_HOME", ".config" },
    [BW_DIR_DATA]    = { "XDG_DATA_HOME",   ".local/share" },
    [BW_DIR_CACHE]   = { "XDG_CACHE_HOME",  ".cache" },
    [BW_DIR_STATE]   = { "XDG_STATE_HOME",  ".local/state" },
    [BW_DIR_RUNTIME] = { "XDG_RUNTIME_DIR", NULL },
};
#define BW_NDIRS ((int)(sizeof s_base / sizeof s_base[0]))

static char s_dir[BW_NDIRS][BW_PATHS_MAX];
static int s_state[BW_NDIRS];               /* 0 not yet, 1 made, -1 none */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;

int bw_mkdirs(const char *path)
{
    char tmp[BW_PATHS_MAX];
    size_t len = strlen(path);
    struct stat st;
    if (!len || len >= sizeof tmp)
        return -1;
    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
            return -1;
        *p = '/';
    }
    if (mkdir(tmp, 0700) != 0 && errno != EEXIST)
        return -1;
    return stat(tmp, &st) == 0 && S_ISDIR(st.st_mode) ? 0 : -1;
}

/* An XDG variable, if set and absolute (the spec: a relative one is invalid
 * and ignored). */
static const char *xdg_var(const char *name)
{
    const char *v = getenv(name);
    return v && v[0] == '/' ? v : NULL;
}

static int base_of(enum bw_dir which, char *out, size_t n)
{
    const char *v = xdg_var(s_base[which].xdg), *home = getenv("HOME");
    int r;
    if (v)
        r = snprintf(out, n, "%s/bloodwake", v);
    else if (which == BW_DIR_RUNTIME) {
        /* No session runtime folder (a bare system, a container): the lock
         * goes in the config folder's run/, which the games may only read
         * (the sandbox, bw_sandbox.c); the cache is theirs to write. */
        char config[BW_PATHS_MAX];
        if (base_of(BW_DIR_CONFIG, config, sizeof config) != 0)
            return -1;
        r = snprintf(out, n, "%s/run", config);
    } else if (home && home[0] == '/')
        r = snprintf(out, n, "%s/%s/bloodwake", home, s_base[which].fallback);
    else
        return -1;
    return r > 0 && (size_t)r < n ? 0 : -1;
}

const char *bw_dir(enum bw_dir which)
{
    const char *r = NULL;
    if ((int)which < 0 || (int)which >= BW_NDIRS)
        return NULL;
    pthread_mutex_lock(&s_lock);
    if (!s_state[which]) {
        s_state[which] = -1;
        if (base_of(which, s_dir[which], sizeof s_dir[which]) == 0) {
            if (bw_mkdirs(s_dir[which]) == 0)
                s_state[which] = 1;
            else
                fprintf(stderr, "[PATHS] cannot make %s (errno %d)\n", s_dir[which], errno);
        } else
            fprintf(stderr, "[PATHS] no home folder (HOME and %s unset): no %s folder\n",
                    s_base[which].xdg, s_base[which].xdg);
    }
    if (s_state[which] > 0)
        r = s_dir[which];
    pthread_mutex_unlock(&s_lock);
    return r;
}

const char *bw_dir_sub(enum bw_dir which, const char *sub, char *out, unsigned long n)
{
    const char *d = bw_dir(which);
    int r;
    if (!d || !out || !n)
        return NULL;
    r = snprintf(out, n, "%s/%s", d, sub);
    if (r <= 0 || (unsigned long)r >= n || bw_mkdirs(out) != 0)
        return NULL;
    return out;
}

/* ---- bw_settings.c's Linux hooks ----------------------------------------- */

int bw_linux_settings_path_w(wchar_t *path, int n)
{
    char p8[4096];
    if (!path || n <= 0 || !bw_dir(BW_DIR_CONFIG))
        return 0;
    snprintf(p8, sizeof p8, "%s/settings.ini", bw_dir(BW_DIR_CONFIG));
    return MultiByteToWideChar(CP_UTF8, 0, p8, -1, path, n) != 0;   /* any user name */
}

int bw_linux_disc_path(const char *d, char *out, size_t n)
{
    const char *home = getenv("HOME"), *cfg = bw_dir(BW_DIR_CONFIG);
    int w;
    if (!d || !*d || !out || !n)
        return 0;
    if (d[0] == '~' && d[1] == '/' && home && *home)
        w = snprintf(out, n, "%s%s", home, d + 1);
    else if (d[0] != '/' && cfg)
        w = snprintf(out, n, "%s/%s", cfg, d);
    else
        w = snprintf(out, n, "%s", d);
    return w > 0 && (size_t)w < n;
}

int bw_linux_embedded_disc(char *out, size_t n)
{
    char exe[4096], want[4200], *slash;
    struct stat st;
    ssize_t k = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (k <= 0 || !out || !n)
        return 0;
    exe[k] = 0;
    if ((slash = strrchr(exe, '/')) == NULL)
        return 0;
    *slash = 0;
    snprintf(want, sizeof want, "%s/../share/bloodwake/disc", exe);
    if (stat(want, &st) != 0 || !S_ISDIR(st.st_mode) || !realpath(want, exe) || strlen(exe) >= n)
        return 0;
    strcpy(out, exe);
    return 1;
}

void bw_linux_settings_disc(const char *d)
{
    const char *have = getenv("BW_GAME_DIR");
    char full[1024];
    if (have && *have)
        return;
    if (!bw_linux_disc_path(d, full, sizeof full))
        return;
    setenv("BW_GAME_DIR", full, 1);
    fprintf(stderr, "[SET] the disc: %s ([game] disc)\n", full);
}
