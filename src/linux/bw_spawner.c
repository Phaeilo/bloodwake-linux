/* linux-port: the boots' spawner, outside the play host's sandbox
 * (bw_spawner.h).
 *
 * The host and the helper talk over a SOCK_SEQPACKET pair. The host sends
 * SPAWN (the environment, NUL-separated, after the header; the boot's
 * descriptors with it) and KILL; the helper answers SPAWNED (with the
 * request's number), and EXITED when a boot ends (it reaps them, so their
 * status comes this way).
 *
 * The helper is outside the host's sandbox, so it takes little from the
 * host: a boot's environment is the helper's own (as the host started), with
 * only the game's variables (BW_*, RECOMP_*) from the host, and not those
 * that decide or widen a boot's sandbox (k_own), which stay the helper's.
 * "Without its sandbox" is a flag (SP_UNBOXED), which the helper alone turns
 * into BW_SANDBOX=0. A host taken over can then start only this executable,
 * with its own sandbox as the player set it. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include "bw_spawner.h"
#include "bw_remote.h"

enum { SP_SPAWN = 1, SP_KILL, SP_SPAWNED, SP_EXITED };
enum { SP_LFD = 1, SP_NUL = 2, SP_LOG = 4, SP_UNBOXED = 8 };

struct sp_msg {
    uint32_t type;
    int32_t pid;
    int32_t arg;                         /* SPAWN: SP_* flags; KILL: the signal; EXITED: status */
    uint32_t envlen;                     /* SPAWN: the environment's bytes after this */
    uint32_t seq;                        /* SPAWN and its SPAWNED: the request's number */
};

/* The game's variables a boot never takes from the host: its sandbox, and
 * the folders its sandbox allows (bw_sandbox.c). Prefixes. */
static const char *const k_own[] = {
    "BW_SANDBOX", "BW_EDITION_SAVE_ROOT", "BW_GPU_PSCACHE", "BW_GPU_AUDIT_FILE", "BW_PROFILE",
    "RECOMP_SAVE_DIR",
};

static int is_game_var(const char *e)
{
    return !strncmp(e, "BW_", 3) || !strncmp(e, "RECOMP_", 7);
}

/* Never in a boot's environment from either side: it would make the boot a
 * host (the helper was forked before the host dropped it). */
static int is_never(const char *e)
{
    return !strncmp(e, "BW_HOST=", 8);
}

static int is_own(const char *e)
{
    size_t i;
    for (i = 0; i < sizeof k_own / sizeof k_own[0]; i++)
        if (!strncmp(e, k_own[i], strlen(k_own[i])))
            return 1;
    return 0;
}

#define SP_ENV_MAX  (96u * 1024u)
#define SP_ENV_N    2048
#define SP_KIDS     16
#define SP_FDS      5

static int s_sock = -1;                  /* the host's end */
static pid_t s_helper;

/* ---- the helper ---------------------------------------------------------- */

static char s_exe[4096];
static pid_t s_kids[SP_KIDS];

static void kid_add(pid_t p)
{
    int i;
    for (i = 0; i < SP_KIDS; i++)
        if (!s_kids[i]) {
            s_kids[i] = p;
            return;
        }
}

static int kid_is(pid_t p)
{
    int i;
    for (i = 0; p > 0 && i < SP_KIDS; i++)
        if (s_kids[i] == p)
            return 1;
    return 0;
}

static void kid_drop(pid_t p)
{
    int i;
    for (i = 0; i < SP_KIDS; i++)
        if (s_kids[i] == p)
            s_kids[i] = 0;
}

static void reply(int sock, uint32_t type, pid_t pid, int arg, uint32_t seq)
{
    struct sp_msg m = { type, (int32_t)pid, arg, 0, seq };
    (void)!send(sock, &m, sizeof m, MSG_NOSIGNAL);
}

static pid_t start_boot(char *env, size_t len, int flags, const int *fd, int nfd)
{
    static char *envp[2 * SP_ENV_N + 2];
    static char unboxed[] = "BW_SANDBOX=0";
    extern char **environ;
    char *argv[] = { s_exe, NULL };
    int n = 0, k = 2, i;
    size_t at = 0;
    pid_t me = getpid(), pid;
    int need = 2 + !!(flags & SP_LFD) + !!(flags & SP_NUL) + !!(flags & SP_LOG);
    if (nfd != need || !len || env[len - 1] != 0)
        return -1;
    /* The helper's own, as the host started: all but the game's variables
     * the host sets for each boot, and no display (a boot has none). */
    for (i = 0; environ[i] && n < SP_ENV_N; i++) {
        const char *e = environ[i];
        if ((is_game_var(e) && !is_own(e)) || is_never(e) || !strncmp(e, "DISPLAY=", 8)
                || !strncmp(e, "WAYLAND_DISPLAY=", 16) || !strncmp(e, "XAUTHORITY=", 11)
                || ((flags & SP_UNBOXED) && !strncmp(e, "BW_SANDBOX=", 11)))
            continue;
        envp[n++] = environ[i];
    }
    /* The host's game variables, but none of k_own. */
    while (at < len && n < 2 * SP_ENV_N) {
        char *e = env + at;
        at += strlen(e) + 1;
        if (is_game_var(e) && !is_own(e) && !is_never(e) && strchr(e, '='))
            envp[n++] = e;
    }
    if (flags & SP_UNBOXED)
        envp[n++] = unboxed;
    envp[n] = NULL;
    pid = fork();
    if (pid != 0)
        return pid;
    /* The boot: it ends with the helper, which ends with the host. */
    prctl(PR_SET_PDEATHSIG, SIGTERM);
    if (getppid() != me)
        _exit(1);
    signal(SIGPIPE, SIG_DFL);            /* as a boot the host forks starts */
    {
        /* By way of high numbers (closed on exec), so none overwrites
         * another; dup2's copies stay open across exec. */
        int hs = fcntl(fd[0], F_DUPFD_CLOEXEC, 100), hm = fcntl(fd[1], F_DUPFD_CLOEXEC, 100);
        int hl = flags & SP_LFD ? fcntl(fd[k++], F_DUPFD_CLOEXEC, 100) : -1;
        if (hs < 0 || hm < 0 || dup2(hs, 3) != 3 || dup2(hm, 4) != 4)
            _exit(126);
        if ((flags & SP_LFD) && (hl < 0 || dup2(hl, BW_RM_LAUNCH_FD) != BW_RM_LAUNCH_FD))
            _exit(126);
    }
    if (flags & SP_NUL)
        dup2(fd[k++], 0);
    if (flags & SP_LOG) {
        dup2(fd[k], 1);
        dup2(fd[k], 2);
    }
    execve(s_exe, argv, envp);
    _exit(127);
}

static void helper(int sock, pid_t host)
{
    static char buf[sizeof(struct sp_msg) + SP_ENV_MAX];
    int i;
    ssize_t len;

    prctl(PR_SET_PDEATHSIG, SIGKILL);
    if (getppid() != host)
        _exit(0);
    prctl(PR_SET_NAME, "bw-spawner");
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    len = readlink("/proc/self/exe", s_exe, sizeof s_exe - 1);
    if (len <= 0)
        _exit(1);
    s_exe[len] = 0;

    for (;;) {
        struct pollfd p = { sock, POLLIN, 0 };
        int st;
        pid_t done;
        int r = poll(&p, 1, 100);
        while ((done = waitpid(-1, &st, WNOHANG)) > 0) {
            kid_drop(done);
            reply(sock, SP_EXITED, done, st, 0);
        }
        if (r < 0 && errno != EINTR)
            _exit(1);
        if (r <= 0)
            continue;
        {
            union {
                char c[CMSG_SPACE(sizeof(int) * SP_FDS)];
                struct cmsghdr align;
            } u;
            struct iovec iov = { buf, sizeof buf };
            struct msghdr mh;
            struct cmsghdr *c;
            struct sp_msg m;
            int fd[SP_FDS], nfd = 0;
            memset(&mh, 0, sizeof mh);
            mh.msg_iov = &iov;
            mh.msg_iovlen = 1;
            mh.msg_control = u.c;
            mh.msg_controllen = sizeof u.c;
            len = recvmsg(sock, &mh, MSG_CMSG_CLOEXEC);
            if (len == 0 || (len < 0 && errno != EINTR && errno != EAGAIN))
                _exit(0);                /* the host is gone */
            for (c = CMSG_FIRSTHDR(&mh); c; c = CMSG_NXTHDR(&mh, c))
                if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
                    int k = (int)((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                    int *q = (int *)(void *)CMSG_DATA(c);
                    for (i = 0; i < k; i++) {
                        if (nfd < SP_FDS)
                            fd[nfd++] = q[i];
                        else
                            close(q[i]);
                    }
                }
            if (len < (ssize_t)sizeof m) {
                for (i = 0; i < nfd; i++)
                    close(fd[i]);
                continue;
            }
            memcpy(&m, buf, sizeof m);
            if (m.type == SP_SPAWN && !(mh.msg_flags & (MSG_CTRUNC | MSG_TRUNC))
                    && m.envlen == (size_t)len - sizeof m) {
                pid_t pid = start_boot(buf + sizeof m, m.envlen, m.arg, fd, nfd);
                if (pid > 0)
                    kid_add(pid);
                reply(sock, SP_SPAWNED, pid, 0, m.seq);
            } else if (m.type == SP_SPAWN) {
                reply(sock, SP_SPAWNED, -1, 0, m.seq);
            } else if (m.type == SP_KILL && kid_is(m.pid)) {
                kill(m.pid, m.arg);
            }
            for (i = 0; i < nfd; i++)
                close(fd[i]);
        }
    }
}

/* ---- the host's side ----------------------------------------------------- */

static struct { pid_t pid; int status; } s_ended[SP_KIDS];

static void ended(pid_t pid, int status)
{
    int i;
    for (i = 0; i < SP_KIDS; i++)
        if (!s_ended[i].pid) {
            s_ended[i].pid = pid;
            s_ended[i].status = status;
            return;
        }
}

static uint32_t s_seq;                   /* the last SPAWN's number */

static void gone(void)
{
    close(s_sock);
    s_sock = -1;
    fprintf(stderr, "[SPAWN] the helper is gone: boots start from the host now\n");
}

/* The helper's messages: EXITED ones noted; 1 for the SPAWNED answer to
 * request `seq` (its pid in *spawned), 0 for none waiting (wait: none came
 * in ms), -1 if the helper is gone. A SPAWNED for an earlier request (one
 * given up on) is a boot no one waits for: ended at once. */
static int take(int ms, uint32_t seq, pid_t *spawned)
{
    for (;;) {
        struct sp_msg m;
        struct pollfd p = { s_sock, POLLIN, 0 };
        ssize_t n;
        int r = poll(&p, 1, ms);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return 0;
        n = recv(s_sock, &m, sizeof m, MSG_DONTWAIT);
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
            gone();
            return -1;
        }
        if (n != (ssize_t)sizeof m)
            continue;
        if (m.type == SP_EXITED)
            ended(m.pid, m.arg);
        else if (m.type == SP_SPAWNED && seq && m.seq == seq) {
            *spawned = m.pid;
            return 1;
        } else if (m.type == SP_SPAWNED && m.pid > 0) {
            bw_spawner_kill(m.pid, SIGKILL);
            continue;                    /* (its EXITED comes, and is never asked for) */
        }
        ms = 0;
    }
}

int bw_spawner_start(void)
{
    int sv[2];
    pid_t host = getpid(), pid;
    const char *e = getenv("BW_SPAWNER");
    if (s_sock >= 0 || (e && *e == '0'))
        return s_sock >= 0;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0)
        return 0;
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        return 0;
    }
    if (pid == 0) {
        close(sv[0]);
        helper(sv[1], host);
        _exit(0);
    }
    close(sv[1]);
    s_sock = sv[0];
    s_helper = pid;
    return 1;
}

int bw_spawner_up(void)
{
    return s_sock >= 0;
}

pid_t bw_spawner_spawn(char *const envp[], int csock, int cmem, int lfd, int nul, int log,
                       int unboxed)
{
    static char buf[sizeof(struct sp_msg) + SP_ENV_MAX];
    struct sp_msg m = { SP_SPAWN, 0, unboxed ? SP_UNBOXED : 0, 0, ++s_seq };
    union {
        char c[CMSG_SPACE(sizeof(int) * SP_FDS)];
        struct cmsghdr align;
    } u;
    struct iovec iov;
    struct msghdr mh;
    struct cmsghdr *c;
    int fd[SP_FDS], nfd = 0, i;
    size_t at = sizeof m;
    pid_t pid = -1;

    if (s_sock < 0)
        return -1;
    for (i = 0; envp[i]; i++) {
        size_t l = strlen(envp[i]) + 1;
        if (at + l > sizeof buf)
            return -1;
        memcpy(buf + at, envp[i], l);
        at += l;
    }
    fd[nfd++] = csock;
    fd[nfd++] = cmem;
    if (lfd >= 0) {
        fd[nfd++] = lfd;
        m.arg |= SP_LFD;
    }
    if (nul >= 0) {
        fd[nfd++] = nul;
        m.arg |= SP_NUL;
    }
    if (log >= 0) {
        fd[nfd++] = log;
        m.arg |= SP_LOG;
    }
    m.envlen = (uint32_t)(at - sizeof m);
    memcpy(buf, &m, sizeof m);
    iov.iov_base = buf;
    iov.iov_len = at;
    memset(&mh, 0, sizeof mh);
    memset(&u, 0, sizeof u);
    mh.msg_iov = &iov;
    mh.msg_iovlen = 1;
    mh.msg_control = u.c;
    mh.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)nfd);
    c = CMSG_FIRSTHDR(&mh);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)nfd);
    memcpy(CMSG_DATA(c), fd, sizeof(int) * (size_t)nfd);
    if (sendmsg(s_sock, &mh, MSG_NOSIGNAL) != (ssize_t)at) {
        if (errno != EINTR && errno != EMSGSIZE && errno != ENOBUFS)
            gone();                      /* then the host forks its boots itself */
        return -1;
    }
    if (take(5000, m.seq, &pid) != 1)
        return -1;
    return pid;
}

pid_t bw_spawner_poll(pid_t pid, int *status)
{
    pid_t dummy;
    int i, r;
    do
        r = take(0, 0, &dummy);
    while (r == 1);
    for (i = 0; i < SP_KIDS; i++)
        if (s_ended[i].pid == pid) {
            if (status)
                *status = s_ended[i].status;
            s_ended[i].pid = 0;
            return pid;
        }
    if (s_sock < 0) {                    /* the helper ended, and its boots with it */
        if (status)
            *status = SIGTERM;           /* as waitpid reports a kill by SIGTERM */
        return pid;
    }
    return 0;
}

void bw_spawner_kill(pid_t pid, int sig)
{
    struct sp_msg m = { SP_KILL, (int32_t)pid, sig, 0, 0 };
    if (s_sock >= 0)
        (void)!send(s_sock, &m, sizeof m, MSG_NOSIGNAL);
}
