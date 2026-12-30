/* bw_profile_linux.c - the Linux build's bw_profile.c (linux-port branch).
 *
 * BW_PROFILE, the sampling profiler (src/bw_profile.c), suspends the game's
 * threads and walks their stacks through Windows' unwind tables. Not ported:
 * setting it says so. Same interface: bw_profile.h. */
#include <stdio.h>
#include <stdlib.h>
#include "../bw_profile.h"

void bw_profile_init(void)
{
    const char *e = getenv("BW_PROFILE");
    if (e && *e && *e != '0')
        fprintf(stderr, "[PROFILE] BW_PROFILE: the sampling profiler is Windows only (ignored)\n");
}

void bw_profile_dump(const char *why)
{
    (void)why;
}

void bw_profile_atexit(void)
{
}
