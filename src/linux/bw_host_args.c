/* bw_host_args.c - how `bloodwake` starts on Linux (linux-port branch).
 *
 * The exe needs nothing from the environment: started plainly it is the play
 * host (bw_host_linux.c), with what tools/play.py used to set. A boot is the
 * host's child (BW_REMOTE_FDS); BW_HOST=0 runs one boot directly, with no
 * host (diagnostics, play.py --windows).
 *
 * The command line becomes environment variables, before the settings file
 * is read (bw_settings_apply), so a flag wins over the file just as an
 * environment variable does. The defaults below never override a variable
 * that is already set: the environment still wins for anyone who sets one.
 *
 * The exe's own queries (--settings-schema, --keys-schema, --screen-info)
 * still run directly, as the launcher and the build expect. */
#define _GNU_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../bw_host.h"
#include "bw_host_args.h"
#include "bw_build_info.h"

/* play.py's BASE_ENV and GPU_ENV: the switches every boot of a play session
 * needs (the window, sound, the USB pads, the GPU path). */
static const char *const k_base[][2] = {
    { "RECOMP_PB_EXEC", "1" },          /* the pushbuffer executor */
    { "RECOMP_FB_WINDOW", "1" },        /* the game window */
    { "RECOMP_VBLANK", "paced" },       /* 60 Hz vertical blank */
    { "RECOMP_USB", "1" },              /* the USB host controller */
    { "RECOMP_TITLE_KEVENTS", "1" },    /* the game's own kernel events */
    { "RECOMP_AC97_READY", "1" },       /* sound */
    { "RECOMP_TRACE_BUDGET", "0" },     /* no trace lines */
    { "BW_STDERR_BUFFER", "1048576" },  /* buffered log */
    /* every boot counts the controllers again; one switched on later joins */
    { "RECOMP_USB_PADS", "auto" },
};
static const char *const k_gpu[][2] = {
    { "BW_GPU", "d3d11" },
    { "RECOMP_DISPATCH_GATE", "1" },
    { "RECOMP_FLIP_PACING", "1" },
};

static const char *const k_queries[] = { "--settings-schema", "--keys-schema", "--screen-info" };

static void usage(FILE *f)
{
    fputs("Usage: bloodwake [options]\n"
          "\n"
          "Plays Blood Wake: the launcher screen, then the game, in one window;\n"
          "controllers detected.\n"
          "Your settings ($XDG_CONFIG_HOME/bloodwake/settings.ini) apply; options win over them.\n"
          "\n"
          "  --edition original|remastered  the edition (default: the settings file's, else original)\n"
          "  --settings FILE     read this settings file instead\n"
          "  --no-settings       ignore the settings file (the game's defaults)\n"
          "  --fix LIST          Remastered's changes on or off, e.g. +BOAT_SPLASH_RANGE,-WIDESCREEN\n"
          "  --disc DIR          the game's disc folder (else BW_GAME_DIR, [game] disc, game/disc)\n"
          "  --pads N            controllers the game sees, 1-4 (default: as many as are plugged in)\n"
          "  --keyboard          the keyboard also acts as controller 1\n"
          "  --no-sandbox        no sandbox for the game (BW_SANDBOX=0)\n"
          "  --allow-multiple    start even if the game already runs (saves are shared)\n"
          "  --safe              safe mode for the first game: Original, in a window, nothing extra\n"
          "  --menu              show the launcher screen, whatever At launch says\n"
          "  --no-launcher       no launcher screen: play at once, end with the game\n"
          "  --start FILE        the first boot starts with this launch data\n"
          "  --boots N           stop after N boots (tests; no launcher screen)\n"
          "  --warm-up           compile the shaders now (a few minutes, once), then exit\n"
          "  --cpu               the CPU renderer (slow; diagnostics)\n"
          "  --verbose           the host's log on the terminal (else in host.log)\n"
          "  --version           what this build is (version, build time, libraries)\n"
          "  -h, --help          this text\n"
          "\n"
          "In the game, hold Back+Start (or Esc) for 1.5 s to end it.\n"
          "Before the first game (and after a change to a setting the shaders depend on)\n"
          "the shaders are compiled once, shown on the launcher screen; B or Esc skips it,\n"
          "BW_WARMUP=0 never starts it by itself.\n"
          "The logs: $XDG_STATE_HOME/bloodwake/play.log (the game) and host.log (the\n"
          "launcher and the window); send both with a bug report. BW_VERBOSE=1 is --verbose.\n"
          "BW_HOST=0 runs a single boot with no play host (diagnostics).\n", f);
}

static int bad(const char *fmt, const char *arg)
{
    fprintf(stderr, "bloodwake: ");
    fprintf(stderr, fmt, arg);
    fprintf(stderr, "\nTry bloodwake --help.\n");
    return 2;
}

/* An option's value: --name VALUE or --name=VALUE. */
static const char *value_of(int argc, char **argv, int *i, const char *name)
{
    size_t n = strlen(name);
    if (!strncmp(argv[*i], name, n) && argv[*i][n] == '=')
        return argv[*i] + n + 1;
    if (!strcmp(argv[*i], name))
        return *i + 1 < argc ? argv[++*i] : NULL;
    return NULL;
}

static int is_opt(const char *arg, const char *name)
{
    size_t n = strlen(name);
    return !strncmp(arg, name, n) && (arg[n] == 0 || arg[n] == '=');
}

/* FILE or DIR as an absolute path: the host moves to the state folder. */
static int set_path(const char *var, const char *path)
{
    char full[PATH_MAX];
    if (!realpath(path, full))
        return bad("%s: not found", path);
    setenv(var, full, 1);
    return 0;
}

static void defaults(const char *const (*kv)[2], size_t n)
{
    size_t i;
    for (i = 0; i < n; i++)
        setenv(kv[i][0], kv[i][1], 0);
}

/* -1: no host here (a boot, BW_HOST=0, a query); -2: this process is the
 * host, the environment is set; 0 or more: exit with that code (--help, a
 * wrong option). */
int bw_host_args(int argc, char **argv)
{
    int i, cpu = 0;
    const char *e = getenv("BW_HOST"), *v;

    /* A boot of a host, or BW_HOST=0: no host here. */
    if (getenv("BW_REMOTE_FDS") || (e && e[0] == '0'))
        return -1;
    for (i = 1; i < argc; i++) {
        size_t q;
        for (q = 0; q < sizeof k_queries / sizeof k_queries[0]; q++)
            if (!strncmp(argv[i], k_queries[q], strlen(k_queries[q]))) {
                setenv("BW_HOST", "0", 1);    /* the query runs in WinMain, not a host */
                return -1;
            }
    }

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage(stdout);
            return 0;
        } else if (!strcmp(a, "--version")) {
            printf("%s\n", bw_build_line());
            return 0;
        } else if (is_opt(a, "--edition")) {
            if (!(v = value_of(argc, argv, &i, "--edition")))
                return bad("%s needs original or remastered", a);
            if (strcmp(v, "original") && strcmp(v, "remastered"))
                return bad("unknown edition '%s' (original or remastered)", v);
            setenv("BW_EDITION", v, 1);       /* set even for original: it wins over the file */
        } else if (is_opt(a, "--settings")) {
            if (!(v = value_of(argc, argv, &i, "--settings")))
                return bad("%s needs a file", a);
            if (set_path("BW_SETTINGS", v))
                return 2;
        } else if (!strcmp(a, "--no-settings")) {
            setenv("BW_SETTINGS", "none", 1);
        } else if (is_opt(a, "--fix")) {
            if (!(v = value_of(argc, argv, &i, "--fix")))
                return bad("%s needs a list, e.g. -WIDESCREEN", a);
            setenv("BW_FIX", v, 1);
        } else if (is_opt(a, "--disc")) {
            if (!(v = value_of(argc, argv, &i, "--disc")))
                return bad("%s needs a folder", a);
            if (set_path("BW_GAME_DIR", v))
                return 2;
        } else if (is_opt(a, "--pads")) {
            int n;
            char s[4];
            if (!(v = value_of(argc, argv, &i, "--pads")))
                return bad("%s needs a number, 1-4", a);
            n = atoi(v);
            if (n < 1 || n > 4)
                return bad("--pads %s: 1 to 4", v);
            snprintf(s, sizeof s, "%d", n);
            setenv("RECOMP_USB_PADS", s, 1);
        } else if (!strcmp(a, "--keyboard")) {
            setenv("RECOMP_KEYBOARD", "1", 1);
        } else if (!strcmp(a, "--menu")) {
            setenv("BW_LAUNCHER_MENU", "1", 1);
        } else if (!strcmp(a, "--no-launcher")) {
            setenv("BW_LAUNCHER", "0", 1);
        } else if (!strcmp(a, "--safe")) {
            setenv("BW_SAFE", "1", 1);
        } else if (!strcmp(a, "--no-sandbox")) {
            setenv("BW_SANDBOX", "0", 1);
        } else if (!strcmp(a, "--allow-multiple")) {
            setenv("BW_ALLOW_MULTIPLE", "1", 1);
        } else if (is_opt(a, "--start")) {
            if (!(v = value_of(argc, argv, &i, "--start")))
                return bad("%s needs a launch data file", a);
            if (set_path("BW_LAUNCH_DATA_FILE", v))
                return 2;
        } else if (is_opt(a, "--boots")) {
            if (!(v = value_of(argc, argv, &i, "--boots")) || atoi(v) < 1)
                return bad("%s needs a number of boots", a);
            setenv("BW_HOST_BOOTS", v, 1);
            setenv("BW_LAUNCHER", "0", 0);      /* a test: nothing waits for input */
        } else if (!strcmp(a, "--warm-up")) {
            setenv("BW_WARMUP", "only", 1);
        } else if (!strcmp(a, "--verbose")) {
            setenv("BW_VERBOSE", "1", 1);
        } else if (!strcmp(a, "--cpu")) {
            cpu = 1;
        } else {
            return bad("unknown option '%s'", a);
        }
    }

    defaults(k_base, sizeof k_base / sizeof k_base[0]);
    if (!cpu)
        defaults(k_gpu, sizeof k_gpu / sizeof k_gpu[0]);
    setenv("BW_HOST", "1", 1);
    return -2;
}
