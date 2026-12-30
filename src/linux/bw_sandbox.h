/* bw_sandbox.h - the game's sandbox on Linux (linux-port branch).
 *
 * Each process restricts itself as it starts (bw_main_linux.c), before any
 * game code runs: Landlock (the files and devices it may use, no network, no
 * UNIX sockets but those it needs, no signals out of its own sandbox) and a
 * seccomp filter (no network sockets, no ptrace or reading other processes'
 * memory, no new namespaces, no mounts, no kernel keyrings, no io_uring).
 * Best effort: what the kernel lacks is left out and said once in the log.
 *
 * Two kinds. The play host (or a single boot with BW_HOST=0) needs the
 * display, sound, controllers and to start its boots. A boot runs the
 * translated game: the GPU, the disc and the game's own folders only; its
 * window, sound and input are the host's, over the socket pair it inherits.
 * A boot's sandbox nests inside the host's.
 *
 *   BW_SANDBOX=0 (or --no-sandbox): none. Settings > Launcher > Sandbox: off
 *   too; the play host turns it off by itself when a game starts only
 *   without it (bw_host_linux.c: one more try without, after a boot that
 *   didn't reach the title).
 *   BW_SANDBOX_RO=<dir>:<dir>, BW_SANDBOX_RW=<dir>:<dir>: more folders, read
 *   only or read-write (a test aid writing elsewhere, libraries elsewhere).
 *   BW_TEST_SANDBOX=1: after the sandbox, try what it forbids and log each
 *   (a test aid); =fail: a sandboxed boot stops at once (the fallback's test). */
#ifndef BW_SANDBOX_H
#define BW_SANDBOX_H

enum bw_sandbox_kind {
    BW_SANDBOX_HOST,
    BW_SANDBOX_BOOT,
};

/* Restricts this process (and what it starts). Best with one thread; with
 * more (the host, once its window is open) Landlock needs a kernel that
 * restricts every thread at once, else only the seccomp filter applies. */
void bw_sandbox_apply(enum bw_sandbox_kind kind);

/* 1 unless BW_SANDBOX=0 or the settings file's [linux] sandbox = off (the
 * launcher's Settings > Launcher > Sandbox). BW_SANDBOX=1: on, whatever the file. */
int bw_sandbox_wanted(void);

/* The automatic fallback: [linux] sandbox = off into the settings file (a
 * game that started only without its sandbox). 1 when written. */
int bw_sandbox_turn_off(void);

#endif
