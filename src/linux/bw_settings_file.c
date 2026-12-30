/* bw_settings_file.c - reading and writing settings.ini (bw_settings_file.h). */
#define _GNU_SOURCE
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include "bw_settings_file.h"

/* One line of the file. A key line keeps its key and value apart (and its
 * section); every other line (a comment, a header, a blank, anything) is
 * kept as text. */
typedef struct {
    char *text;                 /* not a key line: the line as it was */
    char *sec, *key, *val;      /* a key line */
} bw_line;

struct bw_ini {
    bw_line *l;
    int n, cap, existed, unreadable;
};

static char *dup_range(const char *a, const char *b)
{
    char *s;
    while (a < b && isspace((unsigned char)*a))
        a++;
    while (b > a && isspace((unsigned char)b[-1]))
        b--;
    s = malloc((size_t)(b - a) + 1);
    if (s) {
        memcpy(s, a, (size_t)(b - a));
        s[b - a] = 0;
    }
    return s;
}

static int grow(bw_ini *d)
{
    bw_line *nl;
    int cap;
    if (d->n < d->cap)
        return 0;
    cap = d->cap ? d->cap * 2 : 64;
    nl = realloc(d->l, (size_t)cap * sizeof *nl);
    if (!nl)
        return -1;
    d->l = nl;
    d->cap = cap;
    return 0;
}

static int insert(bw_ini *d, int at, bw_line ln)
{
    if (grow(d))
        return -1;
    memmove(&d->l[at + 1], &d->l[at], (size_t)(d->n - at) * sizeof *d->l);
    d->l[at] = ln;
    d->n++;
    return 0;
}

static int add_text(bw_ini *d, int at, const char *text)
{
    bw_line ln = { strdup(text), NULL, NULL, NULL };
    if (!ln.text)
        return -1;
    if (insert(d, at, ln)) {
        free(ln.text);
        return -1;
    }
    return 0;
}

bw_ini *bw_ini_load(const char *path)
{
    bw_ini *d = calloc(1, sizeof *d);
    FILE *f;
    char line[1024], *sec;
    if (!d)
        return NULL;
    sec = strdup("");
    if (!sec) {
        free(d);
        return NULL;
    }
    f = path ? fopen(path, "r") : NULL;
    if (!f && path && errno != ENOENT)
        d->unreadable = 1;               /* there, but not readable: never saved over */
    if (f) {
        d->existed = 1;
        while (fgets(line, sizeof line, f)) {
            char *p = line, *e = line + strlen(line), *eq;
            bw_line ln = { NULL, NULL, NULL, NULL };
            while (e > line && (e[-1] == '\n' || e[-1] == '\r'))
                *--e = 0;
            while (isspace((unsigned char)*p))
                p++;
            if (*p == '[' && strchr(p, ']')) {
                char *ns = dup_range(p + 1, strchr(p, ']'));
                if (ns) {
                    free(sec);
                    sec = ns;
                }
                ln.text = strdup(line);
            } else if (*p && *p != ';' && *p != '#' && (eq = strchr(p, '='))) {
                ln.sec = strdup(sec);
                ln.key = dup_range(p, eq);
                ln.val = dup_range(eq + 1, e);
                if (!ln.sec || !ln.key || !ln.val || !ln.key[0]) {
                    free(ln.sec);
                    free(ln.key);
                    free(ln.val);
                    ln.sec = ln.key = ln.val = NULL;
                    ln.text = strdup(line);
                }
            } else
                ln.text = strdup(line);
            if ((!ln.text && !ln.key) || insert(d, d->n, ln)) {
                free(ln.text);
                fclose(f);
                free(sec);
                bw_ini_free(d);
                return NULL;
            }
        }
        fclose(f);
    }
    free(sec);
    return d;
}

int bw_ini_existed(const bw_ini *d)
{
    return d && d->existed;
}

void bw_ini_free(bw_ini *d)
{
    int i;
    if (!d)
        return;
    for (i = 0; i < d->n; i++) {
        free(d->l[i].text);
        free(d->l[i].sec);
        free(d->l[i].key);
        free(d->l[i].val);
    }
    free(d->l);
    free(d);
}

static int find(const bw_ini *d, const char *section, const char *key)
{
    int i;
    for (i = d->n - 1; i >= 0; i--)
        if (d->l[i].key && !strcasecmp(d->l[i].sec, section) && !strcasecmp(d->l[i].key, key))
            return i;
    return -1;
}

const char *bw_ini_get(const bw_ini *d, const char *section, const char *key)
{
    int i = d ? find(d, section, key) : -1;
    return i >= 0 ? d->l[i].val : NULL;
}

/* 1 if the line is the header of section. */
static int header_is(const bw_line *ln, const char *section)
{
    const char *p, *c;
    size_t n;
    if (!ln->text)
        return 0;
    for (p = ln->text; isspace((unsigned char)*p); p++)
        ;
    if (*p != '[' || !(c = strchr(p, ']')))
        return 0;
    for (p++; p < c && isspace((unsigned char)*p); p++)
        ;
    while (c > p && isspace((unsigned char)c[-1]))
        c--;
    n = strlen(section);
    return (size_t)(c - p) == n && !strncasecmp(p, section, n);
}

static int name_ok(const char *s)
{
    if (!s || !*s)
        return 0;
    for (; *s; s++)
        if (*s == '\n' || *s == '\r' || *s == '[' || *s == ']' || *s == '=')
            return 0;
    return 1;
}

int bw_ini_set(bw_ini *d, const char *section, const char *key, const char *value)
{
    int i, at = -1;
    char *v;
    bw_line ln;
    if (!d || !name_ok(section) || !name_ok(key) || !value || strpbrk(value, "\r\n"))
        return -1;
    v = strdup(value);
    if (!v)
        return -1;
    i = find(d, section, key);
    if (i >= 0) {
        free(d->l[i].val);
        d->l[i].val = v;
        return 0;
    }
    /* After the section's last key line, else right after its header. */
    for (i = 0; i < d->n; i++) {
        if (d->l[i].key && !strcasecmp(d->l[i].sec, section))
            at = i + 1;
        else if (at < 0 && header_is(&d->l[i], section))
            at = i + 1;
    }
    if (at < 0) {
        char hdr[128];
        if (d->n > 0 && !(d->l[d->n - 1].text && !d->l[d->n - 1].text[0])
                && add_text(d, d->n, ""))
            goto fail;
        snprintf(hdr, sizeof hdr, "[%s]", section);
        if (add_text(d, d->n, hdr))
            goto fail;
        at = d->n;
    }
    ln.text = NULL;
    ln.sec = strdup(section);
    ln.key = strdup(key);
    ln.val = v;
    if (!ln.sec || !ln.key || insert(d, at, ln)) {
        free(ln.sec);
        free(ln.key);
        goto fail;
    }
    return 0;
fail:
    free(v);
    return -1;
}

static int make_dirs(const char *path)
{
    char buf[4096], *p;
    if (snprintf(buf, sizeof buf, "%s", path) >= (int)sizeof buf)
        return -1;
    for (p = buf + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            if (mkdir(buf, 0700) != 0 && errno != EEXIST)
                return -1;
            *p = '/';
        }
    return 0;
}

int bw_ini_save(const bw_ini *d, const char *path)
{
    char tmp[4096];
    FILE *f;
    int i, fd, err;
    if (!d || !path || snprintf(tmp, sizeof tmp, "%s.XXXXXX", path) >= (int)sizeof tmp) {
        errno = EINVAL;
        return -1;
    }
    if (d->unreadable) {                 /* a file we couldn't read: replacing it would lose it */
        errno = EACCES;
        return -1;
    }
    if (make_dirs(path))
        return -1;
    fd = mkstemp(tmp);
    if (fd < 0)
        return -1;
    f = fdopen(fd, "w");
    if (!f) {
        err = errno;
        close(fd);
        unlink(tmp);
        errno = err;
        return -1;
    }
    if (!d->existed)
        fputs("; Blood Wake settings, written by the launcher.\n"
              "; Every boot of the game reads this file; environment variables win.\n\n", f);
    for (i = 0; i < d->n; i++) {
        if (d->l[i].key)
            fprintf(f, "%s = %s\n", d->l[i].key, d->l[i].val);
        else
            fprintf(f, "%s\n", d->l[i].text);
    }
    if (fflush(f) != 0 || fsync(fileno(f)) != 0) {
        err = errno;
        fclose(f);
        unlink(tmp);
        errno = err;
        return -1;
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        err = errno;
        unlink(tmp);
        errno = err;
        return -1;
    }
    return 0;
}
