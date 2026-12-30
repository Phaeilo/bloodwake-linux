/* bw_warmup.c - the graphics warm-up's pieces (linux-port branch); see
 * bw_warmup.h. The scenes and their launch pages are tools/bw_warmup.py's,
 * field for field. */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bw_warmup.h"
#include "bw_paths_linux.h"

/* ---- the launch page (tools/bw_warmup.py, "The launch page") -------------- */

#define PAGE_SIZE 3072
#define MODE 8
#define LEVEL 600
#define HUMANS 640
#define BATTLE_RULES 592
#define BATTLE_ARENA2 558
#define BOATS 644
#define BOAT_STRIDE 132
#define BOAT_TEAM 128
#define PADS 1975

enum { P_STORY, P_TITLE, P_MENUS, P_BATTLE };

static void put(uint8_t *p, int off, const char *s)
{
    memcpy(p + off, s, strlen(s));
}

static void put_u32(uint8_t *p, int off, uint32_t v)
{
    memcpy(p + off, &v, 4);         /* little-endian, as the page is */
}

static void page_head(uint8_t *p, uint32_t mode)
{
    memset(p, 0, PAGE_SIZE);
    put(p, 0, "SPLASH");
    put_u32(p, MODE, mode);
    if (mode)
        put(p, 24, "U:\\");         /* the save device */
}

static void story_page(uint8_t *p, const char *level)
{
    page_head(p, 1);
    put(p, LEVEL, level);
    p[HUMANS] = 1;
    p[2556] = 1, p[2560] = 1, p[2680] = 1, p[2992] = 5;
}

static void menus_page(uint8_t *p)
{
    page_head(p, 0);
    p[544] = 1, p[625] = 1, p[628] = 3, p[632] = 1, p[676] = 1;
    put(p, 636, "attract_01");     /* the level it returns from */
}

static void battle_page(uint8_t *p, const char *arena, int humans, int rules)
{
    static const char cls[] = "Catamaran", model[] = "Hellcat";
    int i, k;
    page_head(p, 1);
    put(p, LEVEL, arena);
    put(p, BATTLE_ARENA2, arena);
    p[HUMANS] = (uint8_t)humans;
    p[BATTLE_RULES] = (uint8_t)rules;
    p[544] = 1, p[2560] = 1, p[2680] = 1, p[2992] = 5;
    for (i = 0; i < humans; i++) {
        int o = BOATS + BOAT_STRIDE * i;
        put(p, o, cls);
        put(p, o + 32, model);
        for (k = 0; model[k]; k++)  /* the shown name, UTF-16 */
            p[o + 64 + 2 * k] = (uint8_t)model[k];
        p[o + BOAT_TEAM] = (uint8_t)(i % 2);
    }
    for (i = 0; i < 4; i++)
        p[PADS + i] = i < humans ? (uint8_t)i : 0xFF;
}

/* ---- the scenes (tools/bw_warmup.py, "The scenes": seven that compile 44
 * of the 45 shaders ever seen, in the least play time) ----------------------- */

static const struct {
    bw_warm_scene s;
    int page;
    const char *arg;
} k_scenes[] = {
    { { "mission23", "original", 1, NULL, 65, 1 }, P_STORY, "23" },
    { { "mission23", "remastered", 1, NULL, 50, 0 }, P_STORY, "23" },
    { { "mission27", "original", 1, NULL, 45, 0 }, P_STORY, "27" },
    { { "title", "remastered", 1, NULL, 25, 0 }, P_TITLE, NULL },
    { { "split4", "remastered", 4, "9000:start", 20, 0 }, P_BATTLE, "sm_octopusbay" },
    { { "menus", "remastered", 1, NULL, 15, 0 }, P_MENUS, NULL },
    { { "title", "original", 1, NULL, 15, 0 }, P_TITLE, NULL },
};
#define NSCENES ((int)(sizeof k_scenes / sizeof k_scenes[0]))

int bw_warm_scenes(void)
{
    return NSCENES;
}

const bw_warm_scene *bw_warm_scene_at(int i)
{
    return i >= 0 && i < NSCENES ? &k_scenes[i].s : NULL;
}

int bw_warm_total_seconds(void)
{
    int i, t = 0;
    for (i = 0; i < NSCENES; i++)
        t += k_scenes[i].s.seconds;
    return t;
}

uint32_t bw_warm_record(int i, uint8_t *rec, uint32_t cap)
{
    static const char img[] = "D:\\default.xbe";
    uint32_t plen = (uint32_t)strlen(img), n = 16 + plen + PAGE_SIZE;
    uint8_t *page;
    if (i < 0 || i >= NSCENES || cap < n)
        return 0;
    memcpy(rec, "BWRL", 4);
    put_u32(rec, 4, 1);
    put_u32(rec, 8, plen);
    memcpy(rec + 12, img, plen);
    put_u32(rec, 12 + plen, PAGE_SIZE);
    page = rec + 16 + plen;
    switch (k_scenes[i].page) {
    case P_STORY:
        story_page(page, k_scenes[i].arg);
        break;
    case P_MENUS:
        menus_page(page);
        break;
    case P_BATTLE:
        battle_page(page, k_scenes[i].arg, k_scenes[i].s.pads, 2);
        break;
    default:
        page_head(page, 0);         /* the title screen */
        break;
    }
    return n;
}

/* ---- the shader cache --------------------------------------------------- */

const char *bw_warm_cache_dir(void)
{
    static char dir[4096];
    const char *e = getenv("BW_GPU_PSCACHE");
    if (e && *e) {
        if (!strcmp(e, "0"))
            return NULL;            /* off: every shader compiles in game */
        snprintf(dir, sizeof dir, "%s", e);
        return dir;
    }
    return bw_dir_sub(BW_DIR_CACHE, "shaders", dir, sizeof dir);
}

static int is_ps(const char *n)
{
    size_t len = strlen(n), i;
    if (len < 8 || strncasecmp(n, "ps_", 3) || strcasecmp(n + len - 4, ".bin"))
        return 0;
    for (i = 3; i < len - 4; i++)
        if (!isxdigit((unsigned char)n[i]))
            return 0;
    return 1;
}

int bw_warm_cache_count(const char *dir)
{
    DIR *d;
    struct dirent *e;
    int n = 0;
    if (!dir)
        return -1;
    d = opendir(dir);
    if (!d) {
        struct stat st;
        return stat(dir, &st) != 0 ? 0 : -1;    /* not made yet: none */
    }
    while ((e = readdir(d)))
        n += is_ps(e->d_name);
    closedir(d);
    return n;
}

/* ---- the record (warmup.ini) -------------------------------------------- */

#define STAMP_KEEP 16

typedef struct {
    char v[2][STAMP_KEEP][512];
    int n[2];
} stamp;

static const char *const k_sec[2] = { "warmed", "declined" };

static void trim(char *s)
{
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = 0;
    while (isspace((unsigned char)*s))
        memmove(s, s + 1, strlen(s));
}

static void stamp_read(const char *dir, stamp *st)
{
    char path[4096], line[1024];
    struct stat sb;
    FILE *f;
    int sec = -1, fd, lines = 0;
    memset(st, 0, sizeof *st);
    snprintf(path, sizeof path, "%s/warmup.ini", dir);
    /* A plain file of a sane size, never through a link: the boots may
     * write this folder (one could point it at /dev/zero or a tty). */
    fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return;
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size > 65536
            || !(f = fdopen(fd, "r"))) {
        close(fd);
        return;
    }
    while (lines++ < 2000 && fgets(line, sizeof line, f)) {
        char *eq;
        trim(line);
        if (line[0] == '[') {
            char *end = strchr(line, ']');
            sec = -1;
            if (end) {
                *end = 0;
                sec = !strcasecmp(line + 1, k_sec[0]) ? 0 : !strcasecmp(line + 1, k_sec[1]) ? 1 : -1;
            }
            continue;
        }
        if (sec < 0 || line[0] == ';' || line[0] == '#' || !(eq = strchr(line, '=')))
            continue;
        eq++;
        trim(eq);
        if (!*eq)
            continue;
        if (st->n[sec] == STAMP_KEEP) {     /* the oldest goes */
            memmove(st->v[sec][0], st->v[sec][1], sizeof st->v[sec][0] * (STAMP_KEEP - 1));
            st->n[sec]--;
        }
        snprintf(st->v[sec][st->n[sec]++], sizeof st->v[sec][0], "%s", eq);
    }
    fclose(f);
}

static int sec_index(const char *section)
{
    return !strcmp(section, k_sec[0]) ? 0 : !strcmp(section, k_sec[1]) ? 1 : -1;
}

int bw_warm_stamp_has(const char *dir, const char *section, const char *sig)
{
    stamp *st;
    int s = sec_index(section), i, found = 0;
    if (!dir || !sig || !*sig || s < 0 || !(st = malloc(sizeof *st)))
        return 0;
    stamp_read(dir, st);
    for (i = 0; i < st->n[s]; i++)
        found |= !strcmp(st->v[s][i], sig);
    free(st);
    return found;
}

int bw_warm_stamp_any(const char *dir)
{
    stamp *st;
    int any;
    if (!dir || !(st = malloc(sizeof *st)))
        return 0;
    stamp_read(dir, st);
    any = st->n[0] + st->n[1] > 0;
    free(st);
    return any;
}

static void drop(stamp *st, int s, const char *sig)
{
    int i, k = 0;
    for (i = 0; i < st->n[s]; i++)
        if (strcmp(st->v[s][i], sig))
            memmove(st->v[s][k++], st->v[s][i], sizeof st->v[s][0]);
    st->n[s] = k;
}

int bw_warm_stamp_add(const char *dir, const char *section, const char *sig)
{
    char path[4096], tmp[4200];
    int fd;
    stamp *st;
    FILE *f;
    int s = sec_index(section), i, k, ok;
    if (!dir || !sig || !*sig || s < 0 || strlen(sig) >= sizeof st->v[0][0]
            || !(st = malloc(sizeof *st)))
        return 0;
    stamp_read(dir, st);
    drop(st, s, sig);
    if (s == 0)
        drop(st, 1, sig);           /* prepared now: no longer a declined offer */
    if (st->n[s] == STAMP_KEEP) {
        memmove(st->v[s][0], st->v[s][1], sizeof st->v[s][0] * (STAMP_KEEP - 1));
        st->n[s]--;
    }
    snprintf(st->v[s][st->n[s]++], sizeof st->v[s][0], "%s", sig);
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/warmup.ini", dir);
    /* A new file of our own (mkstemp), never one already there: the cache
     * folder is the boots' to write too, and a link planted there must not
     * lead this write elsewhere. rename() replaces a link, not its target. */
    snprintf(tmp, sizeof tmp, "%s.XXXXXX", path);
    fd = mkstemp(tmp);
    f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) {
        if (fd >= 0) {
            close(fd);
            unlink(tmp);
        }
        free(st);
        return 0;
    }
    fputs("; Blood Wake: the settings the graphics warm-up prepared shaders for in this\n"
          "; folder, and the changes it was skipped for (not offered again). Newest last.\n"
          "; Deleting this file only resets that.\n\n", f);
    for (k = 0; k < 2; k++) {
        fprintf(f, "[%s]\n", k_sec[k]);
        for (i = 0; i < st->n[k]; i++)
            fprintf(f, "%d = %s\n", i + 1, st->v[k][i]);
        fputs("\n", f);
    }
    ok = fclose(f) == 0 && rename(tmp, path) == 0;
    if (!ok)
        remove(tmp);
    free(st);
    return ok;
}

/* ---- a scene's folder --------------------------------------------------- */

static int rm_one(const char *path, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb, (void)flag, (void)ftw;
    remove(path);
    return 0;
}

void bw_warm_remove_tree(const char *path)
{
    nftw(path, rm_one, 16, FTW_DEPTH | FTW_PHYS);
}
