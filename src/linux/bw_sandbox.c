/* bw_sandbox.c - the game's sandbox on Linux (linux-port branch). See
 * bw_sandbox.h.
 *
 * Landlock's constants and structures are this file's own (the build's kernel
 * headers may be older than the kernel it runs on); which of them apply is
 * asked of the running kernel (its ABI version). The seccomp filter is
 * x86-64's. */
#define _GNU_SOURCE
#include "bw_sandbox.h"
#include "bw_paths_linux.h"
#include "bw_settings_file.h"

#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <limits.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <netinet/in.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>

/* ---- Landlock ------------------------------------------------------------- */

#define LL_SYS_CREATE   444
#define LL_SYS_ADD      445
#define LL_SYS_RESTRICT 446
#define LL_VERSION      (1U << 0)
#define LL_RULE_PATH    1
#define LL_TSYNC        (1U << 3)       /* restrict_self: every thread at once */

#define FS_EXECUTE      (1ULL << 0)
#define FS_WRITE_FILE   (1ULL << 1)
#define FS_READ_FILE    (1ULL << 2)
#define FS_READ_DIR     (1ULL << 3)
#define FS_REMOVE_DIR   (1ULL << 4)
#define FS_REMOVE_FILE  (1ULL << 5)
#define FS_MAKE_CHAR    (1ULL << 6)
#define FS_MAKE_DIR     (1ULL << 7)
#define FS_MAKE_REG     (1ULL << 8)
#define FS_MAKE_SOCK    (1ULL << 9)
#define FS_MAKE_FIFO    (1ULL << 10)
#define FS_MAKE_BLOCK   (1ULL << 11)
#define FS_MAKE_SYM     (1ULL << 12)
#define FS_REFER        (1ULL << 13)    /* ABI 2 */
#define FS_TRUNCATE     (1ULL << 14)    /* ABI 3 */
#define FS_IOCTL_DEV    (1ULL << 15)    /* ABI 5 */
#define FS_RESOLVE_UNIX (1ULL << 16)    /* ABI 9 */
#define NET_BIND_TCP    (1ULL << 0)     /* ABI 4 */
#define NET_CONNECT_TCP (1ULL << 1)
#define NET_BIND_UDP    (1ULL << 2)     /* ABI 10 */
#define NET_SEND_UDP    (1ULL << 3)
#define SCOPE_ABSTRACT  (1ULL << 0)     /* ABI 6 */
#define SCOPE_SIGNAL    (1ULL << 1)

/* What a folder or file may be used for (masked by what the kernel handles). */
#define R_RO   (FS_READ_FILE | FS_READ_DIR)
#define R_RW   (R_RO | FS_WRITE_FILE | FS_TRUNCATE | FS_REMOVE_DIR | FS_REMOVE_FILE \
                | FS_MAKE_DIR | FS_MAKE_REG | FS_MAKE_SYM | FS_REFER)
#define R_DEV  (FS_READ_FILE | FS_READ_DIR | FS_WRITE_FILE | FS_IOCTL_DEV)
#define R_FILE (FS_EXECUTE | FS_WRITE_FILE | FS_READ_FILE | FS_TRUNCATE | FS_IOCTL_DEV \
                | FS_RESOLVE_UNIX)      /* the rights a rule on a file may hold */

struct ll_ruleset_attr {
    uint64_t handled_access_fs;
    uint64_t handled_access_net;
    uint64_t scoped;
};

struct ll_path_beneath_attr {
    uint64_t allowed_access;
    int32_t parent_fd;
} __attribute__((packed));

typedef struct {
    int fd;
    int abi;
    uint64_t fs;            /* handled */
    int rules, missing;
} ruleset;

/* One rule: path and beneath it (a folder) or the file itself. A path that
 * isn't there is no error (a folder this PC hasn't got). */
static void allow(ruleset *rs, const char *path, uint64_t rights)
{
    struct ll_path_beneath_attr pb;
    struct stat st;
    int fd;
    if (!path || !*path || rs->fd < 0)
        return;
    fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) {
        rs->missing++;
        return;
    }
    if (fstat(fd, &st) == 0 && !S_ISDIR(st.st_mode))
        rights &= R_FILE;
    pb.allowed_access = rights & rs->fs;
    pb.parent_fd = fd;
    if (pb.allowed_access && syscall(LL_SYS_ADD, rs->fd, LL_RULE_PATH, &pb, 0) == 0)
        rs->rules++;
    else if (pb.allowed_access)
        fprintf(stderr, "[SANDBOX] a rule for %s was refused (%s)\n", path, strerror(errno));
    close(fd);
}

/* <base>/<sub> (base NULL: nothing). */
static void allow_sub(ruleset *rs, const char *base, const char *sub, uint64_t rights)
{
    char p[PATH_MAX];
    if (base && *base && (size_t)snprintf(p, sizeof p, "%s/%s", base, sub) < sizeof p)
        allow(rs, p, rights);
}

/* Each folder of a ':'-separated list. */
static void allow_list(ruleset *rs, const char *list, uint64_t rights)
{
    char buf[8192], *save = NULL, *p;
    if (!list || !*list || strlen(list) >= sizeof buf)
        return;
    strcpy(buf, list);
    for (p = strtok_r(buf, ":", &save); p; p = strtok_r(NULL, ":", &save))
        allow(rs, p, rights);
}

/* Every /dev/<prefix>N there is now (hidraw: controllers through hidapi). */
static void allow_dev_nodes(ruleset *rs, const char *prefix, uint64_t rights)
{
    DIR *d = opendir("/dev");
    struct dirent *e;
    size_t n = strlen(prefix);
    char p[300];
    if (!d)
        return;
    while ((e = readdir(d)) != NULL)
        if (!strncmp(e->d_name, prefix, n) && e->d_name[n] >= '0' && e->d_name[n] <= '9') {
            snprintf(p, sizeof p, "/dev/%s", e->d_name);
            allow(rs, p, rights);
        }
    closedir(d);
}

/* The program interpreter (ld-linux), which the kernel opens for execution
 * when the host starts a boot. */
static int interp_cb(struct dl_phdr_info *info, size_t size, void *out)
{
    int i;
    (void)size;
    if (info->dlpi_name && info->dlpi_name[0])       /* the executable comes first, nameless */
        return 0;
    for (i = 0; i < info->dlpi_phnum; i++)
        if (info->dlpi_phdr[i].p_type == PT_INTERP) {
            snprintf(out, PATH_MAX, "%s",
                     (const char *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr));
            return 1;
        }
    return 1;
}

/* The disc folder the boots will read: BW_GAME_DIR, else settings.ini's
 * [game] disc, else game/disc where this process starts (as the host
 * resolves it). */
static int settings_file(char *out, size_t n);

static void allow_disc(ruleset *rs)
{
    char p[PATH_MAX], cfg[PATH_MAX];
    const char *e = getenv("BW_GAME_DIR");
    bw_ini *ini;
    if (e && *e)
        allow(rs, e, R_RO);
    if (settings_file(cfg, sizeof cfg) && (ini = bw_ini_load(cfg)) != NULL) {
        const char *d = bw_ini_get(ini, "game", "disc");
        if (d && *d && bw_linux_disc_path(d, p, sizeof p))
            allow(rs, p, R_RO);
        bw_ini_free(ini);
    }
    if (realpath("game/disc", p))
        allow(rs, p, R_RO);
}

/* The test aids' and test runs' own folders, when set. */
static void allow_test_dirs(ruleset *rs)
{
    static const char *const rw[] = { "RECOMP_SAVE_DIR", "BW_EDITION_SAVE_ROOT", "BW_GPU_PSCACHE",
                                      "MESA_SHADER_CACHE_DIR", "DXVK_SHADER_CACHE_PATH",
                                      "DXVK_LOG_PATH" };
    size_t i;
    for (i = 0; i < sizeof rw / sizeof rw[0]; i++)
        allow(rs, getenv(rw[i]), R_RW);
    allow_list(rs, getenv("BW_SANDBOX_RO"), R_RO);
    allow_list(rs, getenv("BW_SANDBOX_RW"), R_RW);
}

/* The host's display and sound: the X server's socket folder and its
 * cookie, the Wayland socket, PulseAudio's and PipeWire's sockets and the
 * Pulse cookie. Not the session bus (it can start programs), not the rest of
 * the runtime folder (agents' sockets). */
static void allow_desktop(ruleset *rs)
{
    const char *rt = getenv("XDG_RUNTIME_DIR"), *wl = getenv("WAYLAND_DISPLAY");
    const char *xa = getenv("XAUTHORITY"), *home = getenv("HOME");
    const char *ps = getenv("PULSE_SERVER"), *cfg = getenv("XDG_CONFIG_HOME");
    allow(rs, "/tmp/.X11-unix", FS_RESOLVE_UNIX);
    if (xa && *xa)
        allow(rs, xa, FS_READ_FILE);
    else
        allow_sub(rs, home, ".Xauthority", FS_READ_FILE);
    if (wl && *wl) {
        if (wl[0] == '/')
            allow(rs, wl, FS_RESOLVE_UNIX);
        else
            allow_sub(rs, rt, wl, FS_RESOLVE_UNIX);
    } else
        allow_sub(rs, rt, "wayland-0", FS_RESOLVE_UNIX);
    allow_sub(rs, rt, "pulse", FS_RESOLVE_UNIX | R_RO);
    allow_sub(rs, rt, "pipewire-0", FS_RESOLVE_UNIX);
    if (ps && !strncmp(ps, "unix:", 5))
        allow(rs, ps + 5, FS_RESOLVE_UNIX);
    if (cfg && *cfg)
        allow_sub(rs, cfg, "pulse/cookie", FS_READ_FILE);
    else
        allow_sub(rs, home, ".config/pulse/cookie", FS_READ_FILE);
    allow_sub(rs, home, ".pulse-cookie", FS_READ_FILE);
    allow_sub(rs, home, ".asoundrc", FS_READ_FILE);
}

/* This process's threads (the host is restricted once it has its window and
 * sound, by which time SDL runs threads of its own). */
static int threads(void)
{
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    int n = 0;
    if (!d)
        return 1;
    while ((e = readdir(d)) != NULL)
        n += e->d_name[0] != '.';
    closedir(d);
    return n > 0 ? n : 1;
}

static int landlock(enum bw_sandbox_kind kind, char *what, size_t wn)
{
    struct ll_ruleset_attr attr;
    ruleset rs = { -1, 0, 0, 0, 0 };
    char exe[PATH_MAX], dir[PATH_MAX], interp[PATH_MAX] = "";
    const char *data = bw_dir(BW_DIR_DATA), *cache = bw_dir(BW_DIR_CACHE);
    const char *state = bw_dir(BW_DIR_STATE), *config = bw_dir(BW_DIR_CONFIG);
    const char *home = getenv("HOME");
    ssize_t n;

    rs.abi = (int)syscall(LL_SYS_CREATE, NULL, 0, LL_VERSION);
    if (rs.abi < 1) {
        snprintf(what, wn, "no Landlock (%s)", strerror(errno));
        return 0;
    }
    rs.fs = (1ULL << 13) - 1;                      /* ABI 1: execute .. make_sym */
    if (rs.abi >= 2)
        rs.fs |= FS_REFER;
    if (rs.abi >= 3)
        rs.fs |= FS_TRUNCATE;
    if (rs.abi >= 5)
        rs.fs |= FS_IOCTL_DEV;
    if (rs.abi >= 9)
        rs.fs |= FS_RESOLVE_UNIX;
    memset(&attr, 0, sizeof attr);
    attr.handled_access_fs = rs.fs;
    if (rs.abi >= 4)
        attr.handled_access_net = NET_BIND_TCP | NET_CONNECT_TCP;
    if (rs.abi >= 10)
        attr.handled_access_net |= NET_BIND_UDP | NET_SEND_UDP;
    if (rs.abi >= 6)
        attr.scoped = SCOPE_ABSTRACT | SCOPE_SIGNAL;
    rs.fd = (int)syscall(LL_SYS_CREATE, &attr, rs.abi >= 6 ? sizeof attr
                                              : offsetof(struct ll_ruleset_attr, scoped), 0);
    if (rs.fd < 0) {
        snprintf(what, wn, "Landlock ABI %d, but no ruleset (%s)", rs.abi, strerror(errno));
        return 0;
    }

    /* Both: the system's libraries, settings and device information, this
     * process's own /proc entries and the kernel's, the executable's
     * folder and the library path, the GPU, the disc, the game's folders. */
    allow(&rs, "/usr", R_RO);
    allow(&rs, "/etc", R_RO);
    allow(&rs, "/sys", R_RO);
    allow(&rs, "/proc/self", R_RO);
    allow(&rs, "/proc/meminfo", FS_READ_FILE);
    allow(&rs, "/proc/cpuinfo", FS_READ_FILE);
    allow(&rs, "/proc/stat", FS_READ_FILE);
    allow(&rs, "/proc/sys", R_RO);
    n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    exe[n > 0 ? n : 0] = 0;
    if (n > 0) {
        char *slash;
        snprintf(dir, sizeof dir, "%s", exe);
        if ((slash = strrchr(dir, '/')) != NULL && slash != dir) {
            *slash = 0;
            allow(&rs, dir, R_RO);
            allow_sub(&rs, dir, "../lib", R_RO);
            allow_sub(&rs, dir, "../share/bloodwake", R_RO);  /* a package's disc (build.sh) */
            allow_sub(&rs, dir, "../lib64", R_RO);
        }
    }
    allow_list(&rs, getenv("LD_LIBRARY_PATH"), R_RO);
    allow_sub(&rs, getenv("XDG_DATA_HOME"), "vulkan", R_RO);
    allow_sub(&rs, home, ".local/share/vulkan", R_RO);
    allow_sub(&rs, getenv("XDG_CONFIG_HOME"), "vulkan", R_RO);
    allow_sub(&rs, home, ".config/vulkan", R_RO);
    allow(&rs, "/dev/null", FS_READ_FILE | FS_WRITE_FILE);
    allow(&rs, "/dev/zero", FS_READ_FILE | FS_WRITE_FILE);
    allow(&rs, "/dev/full", FS_READ_FILE | FS_WRITE_FILE);
    allow(&rs, "/dev/random", FS_READ_FILE);
    allow(&rs, "/dev/urandom", FS_READ_FILE);
    allow(&rs, "/dev/dri", R_DEV);
    allow(&rs, "/dev/udmabuf", R_DEV);
    allow_disc(&rs);
    allow(&rs, data, R_RW);
    allow(&rs, cache, R_RW);
    allow(&rs, state, R_RW);
    allow_test_dirs(&rs);

    if (kind == BW_SANDBOX_HOST) {
        /* The host: settings it writes, its lock, the boots it starts, the
         * controllers, sound devices and udev, the desktop's sockets. */
        allow(&rs, config, R_RW);
        allow(&rs, bw_dir(BW_DIR_RUNTIME), R_RW);
        if (exe[0])
            allow(&rs, exe, FS_EXECUTE | FS_READ_FILE);
        dl_iterate_phdr(interp_cb, interp);
        if (interp[0] && realpath(interp, dir))
            allow(&rs, dir, FS_EXECUTE | FS_READ_FILE);
        allow(&rs, "/run/udev", R_RO);
        allow(&rs, "/dev/input", R_DEV);
        allow_dev_nodes(&rs, "hidraw", R_DEV);
        allow(&rs, "/dev/snd", R_DEV);
        allow(&rs, "/dev/shm", R_RW);
        allow_desktop(&rs);
    } else {
        allow(&rs, config, R_RO);       /* a boot reads settings.ini, never writes it */
    }

    if (syscall(LL_SYS_RESTRICT, rs.fd, threads() > 1 ? LL_TSYNC : 0) != 0) {
        snprintf(what, wn, threads() > 1 && errno == EINVAL
                 ? "Landlock ABI %d, too old to restrict a running host (%s)"
                 : "Landlock ABI %d, but not applied (%s)", rs.abi, strerror(errno));
        close(rs.fd);
        return 0;
    }
    close(rs.fd);
    snprintf(what, wn, "Landlock ABI %d (files%s%s%s%s, %d rules)", rs.abi,
             rs.abi >= 5 ? ", device ioctls" : "",
             rs.abi >= 10 ? ", network" : rs.abi >= 4 ? ", TCP" : "",
             rs.abi >= 9 ? ", UNIX sockets" : "",
             rs.abi >= 6 ? ", abstract sockets and signals" : "", rs.rules);
    return 1;
}

/* ---- seccomp -------------------------------------------------------------- */

#if defined(__x86_64__)
#define SC_ERR(e)   (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((e) & SECCOMP_RET_DATA))
#define SC_ALLOW    (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW)
#define SC_LD(f)    (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, f))
#define SC_LD_ARG0  (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]))

/* System calls the game never needs: other processes' memory, kernel
 * modules and keyrings, mounts and namespaces, io_uring (it would bypass
 * this filter), BPF, perf, userfaultfd, file handles (they bypass paths). */
static const int k_denied[] = {
    101 /* ptrace */, 310 /* process_vm_readv */, 311 /* process_vm_writev */,
    165 /* mount */, 166 /* umount2 */, 155 /* pivot_root */, 161 /* chroot */,
    428 /* open_tree */, 429 /* move_mount */, 430 /* fsopen */, 431 /* fsconfig */,
    432 /* fsmount */, 433 /* fspick */, 442 /* mount_setattr */,
    272 /* unshare */, 308 /* setns */,
    175 /* init_module */, 313 /* finit_module */, 176 /* delete_module */,
    246 /* kexec_load */, 320 /* kexec_file_load */,
    248 /* add_key */, 249 /* request_key */, 250 /* keyctl */,
    321 /* bpf */, 298 /* perf_event_open */, 323 /* userfaultfd */,
    425 /* io_uring_setup */, 426 /* io_uring_enter */, 427 /* io_uring_register */,
    303 /* name_to_handle_at */, 304 /* open_by_handle_at */,
    167 /* swapon */, 168 /* swapoff */, 169 /* reboot */, 163 /* acct */,
    172 /* iopl */, 173 /* ioperm */, 103 /* syslog */, 179 /* quotactl */,
    135 /* personality */, 153 /* vhangup */,
};

#define CLONE_NS_FLAGS 0x7E020000u   /* NEWNS, NEWCGROUP, NEWUTS, NEWIPC, NEWUSER, NEWPID, NEWNET */

static int seccomp_filter(enum bw_sandbox_kind kind, char *what, size_t wn)
{
    struct sock_filter f[160];
    struct sock_fprog prog;
    size_t i, n = 0;

    f[n++] = SC_LD(arch);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);
    f[n++] = SC_LD(nr);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JGE | BPF_K, 0x40000000u, 0, 1);   /* x32 */
    f[n++] = SC_ERR(EPERM);
    for (i = 0; i < sizeof k_denied / sizeof k_denied[0]; i++) {
        f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)k_denied[i], 0, 1);
        f[n++] = SC_ERR(EPERM);
    }
    /* clone3's flags are in memory, out of a filter's reach: glibc goes back
     * to clone on ENOSYS, whose flags are checked. */
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 435 /* clone3 */, 0, 1);
    f[n++] = SC_ERR(ENOSYS);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 56 /* clone */, 0, 4);
    f[n++] = SC_LD_ARG0;
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, CLONE_NS_FLAGS, 0, 1);
    f[n++] = SC_ERR(EPERM);
    f[n++] = SC_ALLOW;
    /* Sockets: UNIX only (the host: netlink too, for udev's hotplug). */
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 41 /* socket */, 1, 0);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 53 /* socketpair */, 0, 5);
    f[n++] = SC_LD_ARG0;
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AF_UNIX, 2, 0);
    f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, kind == BW_SANDBOX_HOST ? AF_NETLINK : AF_UNIX,
                      1, 0);
    f[n++] = SC_ERR(EPERM);
    f[n++] = SC_ALLOW;
    f[n++] = SC_ALLOW;

    prog.len = (unsigned short)n;
    prog.filter = f;
    if (syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &prog) != 0) {
        snprintf(what, wn, "no seccomp filter (%s)", strerror(errno));
        return 0;
    }
    snprintf(what, wn, "seccomp (%zu instructions)", n);
    return 1;
}
#else
static int seccomp_filter(enum bw_sandbox_kind kind, char *what, size_t wn)
{
    (void)kind;
    snprintf(what, wn, "no seccomp filter (x86-64 only)");
    return 0;
}
#endif

/* ---- the probe (BW_TEST_SANDBOX=1) ---------------------------------------- */

static void probe_line(const char *who, const char *what, int ok, int err)
{
    fprintf(stderr, "[SANDBOX] probe (%s): %s: %s\n", who, what,
            ok ? "ALLOWED" : strerror(err));
}

static void probe(enum bw_sandbox_kind kind)
{
    const char *who = kind == BW_SANDBOX_HOST ? "host" : "boot";
    const char *home = getenv("HOME");
    char p[PATH_MAX];
    struct sockaddr_un un;
    struct sockaddr_in in;
    DIR *d;
    int fd, r;

    d = home ? opendir(home) : NULL;
    probe_line(who, "list the home folder", d != NULL, errno);
    if (d)
        closedir(d);
    snprintf(p, sizeof p, "%s/bw-sandbox-probe", home ? home : "/tmp");
    fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    probe_line(who, "make a file in the home folder", fd >= 0, errno);
    if (fd >= 0) {
        close(fd);
        unlink(p);
    }
    fd = open("/tmp/bw-sandbox-probe", O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    probe_line(who, "make a file in /tmp", fd >= 0, errno);
    if (fd >= 0) {
        close(fd);
        unlink("/tmp/bw-sandbox-probe");
    }
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        memset(&in, 0, sizeof in);
        in.sin_family = AF_INET;
        in.sin_port = htons(9);
        in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        r = connect(fd, (struct sockaddr *)&in, sizeof in);
        probe_line(who, "connect to TCP 127.0.0.1:9", r == 0 || errno == ECONNREFUSED, errno);
        close(fd);
    } else
        probe_line(who, "open a network socket", 0, errno);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        memset(&un, 0, sizeof un);
        un.sun_family = AF_UNIX;
        snprintf(un.sun_path, sizeof un.sun_path, "%s/bus",
                 getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/run");
        r = connect(fd, (struct sockaddr *)&un, sizeof un);
        probe_line(who, "connect to the session bus", r == 0, errno);
        close(fd);
    }
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        const char *disp = getenv("DISPLAY");
        socklen_t len;
        memset(&un, 0, sizeof un);
        un.sun_family = AF_UNIX;
        snprintf(un.sun_path + 1, sizeof un.sun_path - 1, "/tmp/.X11-unix/X%s",
                 disp && disp[0] == ':' ? disp + 1 : "0");
        len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + strlen(un.sun_path + 1));
        r = connect(fd, (struct sockaddr *)&un, len);
        probe_line(who, "connect to the X server's abstract socket", r == 0, errno);
        close(fd);
    }
    r = kill(1, 0);
    probe_line(who, "signal process 1", r == 0, errno);
    r = (int)syscall(SYS_ptrace, 16 /* PTRACE_ATTACH */, getppid(), 0, 0);
    probe_line(who, "ptrace the parent", r == 0, errno);
    r = unshare(0x10000000 /* CLONE_NEWUSER */);
    probe_line(who, "make a user namespace", r == 0, errno);
    {
        pid_t pid = fork();
        if (pid == 0) {
            execl("/bin/true", "true", (char *)NULL);
            _exit(errno == EACCES ? 77 : 78);
        }
        if (pid > 0) {
            int st = 0;
            waitpid(pid, &st, 0);
            probe_line(who, "run /bin/true", WIFEXITED(st) && WEXITSTATUS(st) == 0,
                       WIFEXITED(st) && WEXITSTATUS(st) == 77 ? EACCES : EPERM);
        }
    }
}

/* ---- the setting ([linux] sandbox) ------------------------------------------ */

/* The player's settings file: BW_SETTINGS_PLAYER in safe mode (whose games
 * read a file of their own, bw_host_linux.c), else BW_SETTINGS, else
 * settings.ini in the config folder. 0 for none. */
static int settings_file(char *out, size_t n)
{
    const char *s = getenv("BW_SETTINGS_PLAYER");
    if (s && *s)
        return (size_t)snprintf(out, n, "%s", s) < n;
    s = getenv("BW_SETTINGS");
    if (s && *s && strcmp(s, "0") && strcasecmp(s, "none") && strcasecmp(s, "off"))
        return (size_t)snprintf(out, n, "%s", s) < n;
    return bw_dir(BW_DIR_CONFIG)
        && (size_t)snprintf(out, n, "%s/settings.ini", bw_dir(BW_DIR_CONFIG)) < n;
}

int bw_sandbox_wanted(void)
{
    const char *e = getenv("BW_SANDBOX"), *v;
    char p[PATH_MAX];
    bw_ini *ini;
    int on = 1;
    if (e && *e)
        return e[0] != '0';
    if (settings_file(p, sizeof p) && (ini = bw_ini_load(p)) != NULL) {
        v = bw_ini_get(ini, "linux", "sandbox");
        on = !(v && !strcasecmp(v, "off"));
        bw_ini_free(ini);
    }
    return on;
}

int bw_sandbox_turn_off(void)
{
    char p[PATH_MAX];
    bw_ini *ini;
    int ok;
    if (!settings_file(p, sizeof p) || (ini = bw_ini_load(p)) == NULL)
        return 0;
    ok = bw_ini_set(ini, "linux", "sandbox", "off") == 0 && bw_ini_save(ini, p) == 0;
    bw_ini_free(ini);
    return ok;
}

/* ---- the sandbox ------------------------------------------------------------ */

void bw_sandbox_apply(enum bw_sandbox_kind kind)
{
    const char *who = kind == BW_SANDBOX_HOST ? "host" : "boot";
    const char *e = getenv("BW_SANDBOX");
    char ll[160], sc[96];
    int a, b;
    if (!bw_sandbox_wanted()) {
        fprintf(stderr, "[SANDBOX] %s: off (%s)\n", who,
                e && *e ? "BW_SANDBOX=0" : "settings: Sandbox off");
        return;
    }
    /* The folders it may use exist before their rules are made. */
    (void)bw_dir(BW_DIR_DATA);
    (void)bw_dir(BW_DIR_CACHE);
    (void)bw_dir(BW_DIR_STATE);
    (void)bw_dir(BW_DIR_CONFIG);
    if (kind == BW_SANDBOX_HOST)
        (void)bw_dir(BW_DIR_RUNTIME);
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        fprintf(stderr, "[SANDBOX] %s: none (no_new_privs refused: %s)\n", who, strerror(errno));
        return;
    }
    a = landlock(kind, ll, sizeof ll);
    b = seccomp_filter(kind, sc, sizeof sc);
    fprintf(stderr, "[SANDBOX] %s: %s; %s, %s%s\n", who, a && b ? "on" : a || b ? "partly on" : "off",
            ll, sc, a && b ? "" : " (best effort: what this kernel offers)");
    e = getenv("BW_TEST_SANDBOX");
    if (e && e[0] == '1')
        probe(kind);
    /* BW_TEST_SANDBOX=fail: a boot that fails as a sandbox would make it
     * (the host's fallback test). */
    if (e && !strcmp(e, "fail") && kind == BW_SANDBOX_BOOT) {
        fprintf(stderr, "[SANDBOX] boot: BW_TEST_SANDBOX=fail: stops here (a test)\n");
        _exit(1);
    }
}
