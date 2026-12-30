/* linux-port: the boots' spawner, outside the play host's sandbox.
 *
 * The host sandboxes itself (bw_sandbox.h), and a process it forked would
 * stay in that sandbox whatever it does: a boot "without its sandbox" (the
 * fallback, or Sandbox off) would still be in the host's, and a boot's own
 * /proc/self would be out of reach. So before its sandbox the host forks
 * this small helper, which starts each boot for it: a boot then has its own
 * sandbox or none, as asked. It runs only the host's own executable, with
 * its own environment but for the game's variables (and never those of the
 * sandbox), and signals only the boots it started; it ends with the host.
 *
 * If it can't start, the host forks its boots itself, as before. */
#ifndef BW_SPAWNER_H
#define BW_SPAWNER_H

#include <sys/types.h>

/* Starts the helper (once, before the host's sandbox). 1 if it runs. */
int bw_spawner_start(void);
/* 1 while the helper runs. */
int bw_spawner_up(void);
/* Starts the host's executable with the game's variables of envp
 * (NULL-terminated "NAME=value"; the rest is the helper's own), fd 3 and 4
 * from csock and cmem, BW_RM_LAUNCH_FD from lfd (-1: none), stdin from nul
 * and stdout and stderr from log (-1: inherited); unboxed: without its
 * sandbox. Its process id, or -1 (and bw_spawner_up() then says whether the
 * helper is still there). */
pid_t bw_spawner_spawn(char *const envp[], int csock, int cmem, int lfd, int nul, int log,
                       int unboxed);
/* As waitpid(pid, status, WNOHANG): pid once it has ended (its status, as
 * waitpid gives it), 0 while it runs, -1 if it isn't one of ours. */
pid_t bw_spawner_poll(pid_t pid, int *status);
/* Sends sig to a boot the helper started. */
void bw_spawner_kill(pid_t pid, int sig);

#endif
