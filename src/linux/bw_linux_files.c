/* bw_linux_files.c - the wide file calls this project makes (linux-port
 * branch). Declared in src/linux/include/bw_linux_win32.h.
 *
 * The paths are the game's own wide ones (settings, saves, the shader cache),
 * converted at the boundary to UTF-8 with '/' (bw_linux_wpath). */
#define _GNU_SOURCE
#include <windows.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BW_FT_EPOCH 116444736000000000ull     /* 1601 to 1970, in 100 ns */

static DWORD err_of(int e)
{
    switch (e) {
    case ENOENT:    return 2;       /* ERROR_FILE_NOT_FOUND */
    case ENOTDIR:   return 3;       /* ERROR_PATH_NOT_FOUND */
    case EACCES:
    case EPERM:     return 5;       /* ERROR_ACCESS_DENIED */
    case EEXIST:    return 80;      /* ERROR_FILE_EXISTS */
    case ENOTEMPTY: return 145;     /* ERROR_DIR_NOT_EMPTY */
    case ENOSPC:    return 112;     /* ERROR_DISK_FULL */
    default:        return 31;      /* ERROR_GEN_FAILURE */
    }
}

static BOOL fail(void)
{
    SetLastError(err_of(errno));
    return FALSE;
}

static void ft_of(const struct timespec *t, FILETIME *ft)
{
    unsigned long long v = BW_FT_EPOCH + (unsigned long long)t->tv_sec * 10000000ull
                           + (unsigned long long)t->tv_nsec / 100;
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)(v >> 32);
}

/* ---- finding files ---------------------------------------------------------- */

typedef struct {
    DIR  *d;
    char  dir[4096];
    char  pat[256];
} bw_find;

/* The next entry matching the pattern, into fd. */
static BOOL find_next(bw_find *f, WIN32_FIND_DATAW *fd)
{
    struct dirent *e;
    while ((e = readdir(f->d)) != NULL) {
        char full[4096 + 256];
        struct stat st;
        if (fnmatch(f->pat, e->d_name, 0) != 0)
            continue;
        memset(fd, 0, sizeof *fd);
        snprintf(full, sizeof full, "%s/%s", f->dir, e->d_name);
        if (stat(full, &st) == 0) {
            fd->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
            fd->nFileSizeHigh = (DWORD)((unsigned long long)st.st_size >> 32);
            fd->nFileSizeLow = (DWORD)st.st_size;
            ft_of(&st.st_mtim, &fd->ftLastWriteTime);
            ft_of(&st.st_atim, &fd->ftLastAccessTime);
            fd->ftCreationTime = fd->ftLastWriteTime;
        }
        if (bw_linux_utf8_to_wide(e->d_name, -1, fd->cFileName, MAX_PATH) <= 0)
            continue;
        return TRUE;
    }
    SetLastError(18);                           /* ERROR_NO_MORE_FILES */
    return FALSE;
}

HANDLE FindFirstFileW(const wchar_t *pattern, WIN32_FIND_DATAW *fd)
{
    char p[4096], *slash;
    bw_find *f;
    bw_linux_wpath(pattern, p, sizeof p);
    f = calloc(1, sizeof *f);
    if (!f) {
        SetLastError(8);                        /* ERROR_NOT_ENOUGH_MEMORY */
        return INVALID_HANDLE_VALUE;
    }
    slash = strrchr(p, '/');
    if (slash) {
        *slash = 0;
        snprintf(f->dir, sizeof f->dir, "%s", p[0] ? p : "/");
        snprintf(f->pat, sizeof f->pat, "%s", slash + 1);
    } else {
        snprintf(f->dir, sizeof f->dir, ".");
        snprintf(f->pat, sizeof f->pat, "%s", p);
    }
    f->d = opendir(f->dir);
    if (!f->d) {
        fail();
        free(f);
        return INVALID_HANDLE_VALUE;
    }
    if (!find_next(f, fd)) {
        closedir(f->d);
        free(f);
        SetLastError(2);                        /* ERROR_FILE_NOT_FOUND, as Windows */
        return INVALID_HANDLE_VALUE;
    }
    return (HANDLE)f;
}

BOOL FindNextFileW(HANDLE h, WIN32_FIND_DATAW *fd)
{
    if (!h || h == INVALID_HANDLE_VALUE)
        return FALSE;
    return find_next((bw_find *)h, fd);
}

BOOL FindClose(HANDLE h)
{
    bw_find *f = (bw_find *)h;
    if (!f || h == INVALID_HANDLE_VALUE)
        return FALSE;
    closedir(f->d);
    free(f);
    return TRUE;
}

/* ---- single files and folders ------------------------------------------------ */

DWORD GetFileAttributesW(const wchar_t *path)
{
    char p[4096];
    struct stat st;
    if (stat(bw_linux_wpath(path, p, sizeof p), &st) != 0) {
        fail();
        return INVALID_FILE_ATTRIBUTES;
    }
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}

BOOL SetFileAttributesW(const wchar_t *path, DWORD attrs)
{
    (void)attrs;
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

BOOL DeleteFileW(const wchar_t *path)
{
    char p[4096];
    return unlink(bw_linux_wpath(path, p, sizeof p)) == 0 ? TRUE : fail();
}

BOOL CreateDirectoryW(const wchar_t *path, void *sa)
{
    char p[4096];
    (void)sa;
    if (mkdir(bw_linux_wpath(path, p, sizeof p), 0755) == 0)
        return TRUE;
    SetLastError(errno == EEXIST ? 183 /* ERROR_ALREADY_EXISTS */ : err_of(errno));
    return FALSE;
}

BOOL RemoveDirectoryW(const wchar_t *path)
{
    char p[4096];
    return rmdir(bw_linux_wpath(path, p, sizeof p)) == 0 ? TRUE : fail();
}

/* Through a temporary beside the target, renamed into place, so a reader
 * never sees half a file. */
BOOL CopyFileW(const wchar_t *from, const wchar_t *to, BOOL fail_if_exists)
{
    char f[4096], t[4096], tmp[4096 + 32];
    char buf[65536];
    int in, out;
    ssize_t n;
    struct stat st;
    bw_linux_wpath(from, f, sizeof f);
    bw_linux_wpath(to, t, sizeof t);
    if (fail_if_exists && stat(t, &st) == 0) {
        SetLastError(80);                       /* ERROR_FILE_EXISTS */
        return FALSE;
    }
    in = open(f, O_RDONLY | O_CLOEXEC);
    if (in < 0)
        return fail();
    snprintf(tmp, sizeof tmp, "%s.copy-%ld", t, (long)getpid());
    out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out < 0) {
        close(in);
        return fail();
    }
    while ((n = read(in, buf, sizeof buf)) > 0) {
        ssize_t o = 0;
        while (o < n) {
            ssize_t w = write(out, buf + o, (size_t)(n - o));
            if (w <= 0) {
                int e = errno;
                close(in);
                close(out);
                unlink(tmp);
                errno = e;
                return fail();
            }
            o += w;
        }
    }
    close(in);
    if (n < 0 || close(out) != 0 || rename(tmp, t) != 0) {
        int e = errno;
        unlink(tmp);
        errno = e;
        return fail();
    }
    return TRUE;
}

BOOL MoveFileExW(const wchar_t *from, const wchar_t *to, DWORD flags)
{
    char f[4096], t[4096];
    struct stat st;
    bw_linux_wpath(from, f, sizeof f);
    bw_linux_wpath(to, t, sizeof t);
    if (!(flags & MOVEFILE_REPLACE_EXISTING) && stat(t, &st) == 0) {
        SetLastError(183);                      /* ERROR_ALREADY_EXISTS */
        return FALSE;
    }
    return rename(f, t) == 0 ? TRUE : fail();
}

/* ---- the environment ------------------------------------------------------- */

DWORD GetEnvironmentVariableW(const wchar_t *name, wchar_t *buf, DWORD n)
{
    char nm[256];
    const char *v;
    int need;
    if (bw_linux_wide_to_utf8(name, -1, nm, sizeof nm) <= 0 || !(v = getenv(nm))) {
        SetLastError(203);                      /* ERROR_ENVVAR_NOT_FOUND */
        return 0;
    }
    need = bw_linux_utf8_to_wide(v, -1, NULL, 0);           /* the ending included */
    if (need <= 0)
        return 0;
    if (!buf || (DWORD)need > n)
        return (DWORD)need;
    bw_linux_utf8_to_wide(v, -1, buf, (int)n);
    return (DWORD)need - 1;
}

int _wputenv_s(const wchar_t *name, const wchar_t *value)
{
    char nm[256], v[4096];
    if (bw_linux_wide_to_utf8(name, -1, nm, sizeof nm) <= 0)
        return EINVAL;
    bw_linux_wpath(value, v, sizeof v);
    return setenv(nm, v, 1) == 0 ? 0 : errno;
}

char *_strlwr(char *s)
{
    char *p;
    for (p = s; p && *p; p++)
        *p = (char)tolower((unsigned char)*p);
    return s;
}

DWORD GetEnvironmentVariableA(const char *name, char *buf, DWORD n)
{
    const char *v = name ? getenv(name) : NULL;
    size_t len;
    if (!v) {
        SetLastError(203);                      /* ERROR_ENVVAR_NOT_FOUND */
        return 0;
    }
    len = strlen(v);
    if (!buf || len + 1 > n)
        return (DWORD)(len + 1);
    memcpy(buf, v, len + 1);
    return (DWORD)len;
}
