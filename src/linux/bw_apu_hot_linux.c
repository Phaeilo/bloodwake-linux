/* bw_apu_hot_linux.c - the Linux build's bw_apu_hot.c (linux-port branch).
 *
 * BW_APU_HOTSTAT, the sound path's profiler (src/toolkit_patches/apu/
 * bw_apu_hot.c), reads Windows' own accounts: NT's thread states, CPU sets
 * and their efficiency classes, QueryThreadCycleTime. Not ported: here its
 * hooks do nothing, and setting it says so. What the sound path relies on
 * whether or not the profiler runs keeps its behaviour: the clock
 * (bw_hot_t, QPC ticks), a thread's cycle count, and the flush-to-zero
 * helpers (whose experiment, BW_APU_VP_FTZ, is switched on with the profiler,
 * so stays off). Same interface: bw_apu_hot.h.
 */
#define _GNU_SOURCE
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <xmmintrin.h>

#include "../toolkit_patches/apu/bw_apu_hot.h"

int g_bw_hot;
int g_bw_vp_ftz;

void bw_hot_init(void)
{
    static int said;
    const char *e = getenv("BW_APU_HOTSTAT");
    if (e && *e && *e != '0' && !said++)
        fprintf(stderr, "[APU-HOT] BW_APU_HOTSTAT: the sound profiler reads Windows' own accounts;"
                        " not available on Linux (ignored)\n");
}

int64_t bw_hot_t(void)
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart;
}

/* The calling thread's CPU time in nanoseconds, standing in for Windows'
 * cycle count: both only ever count up, and are only compared with
 * themselves. */
int64_t bw_hot_cycles(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0)
        return 0;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

unsigned bw_hot_ftz_enter(void)
{
    unsigned m = _mm_getcsr();
    _mm_setcsr(m | 0x8040);             /* FTZ (bit 15) and DAZ (bit 6) */
    return m;
}

void bw_hot_ftz_leave(unsigned saved)
{
    _mm_setcsr(saved);
}

/* ---- the profiler's hooks: nothing to record ----------------------------- */
void bw_hot_seg(int seg, int64_t ticks) { (void)seg; (void)ticks; }
void bw_hot_begin(int seg, int64_t t) { (void)seg; (void)t; }
void bw_hot_end(int seg, int64_t t) { (void)seg; (void)t; }
void bw_hot_frame_begin(int64_t t0) { (void)t0; }
void bw_hot_frame(int64_t t0, int64_t t1) { (void)t0; (void)t1; }
void bw_hot_wake(int64_t t_ret, int64_t t_lock, int64_t waited, int got)
{
    (void)t_ret; (void)t_lock; (void)waited; (void)got;
}
void bw_hot_cw(int pad, int n, int64_t slack_us) { (void)pad; (void)n; (void)slack_us; }
void bw_hot_submit(void) {}
void bw_hot_voice(int flags, int64_t t_all, int64_t t_res, int taps)
{
    (void)flags; (void)t_all; (void)t_res; (void)taps;
}
void bw_hot_voice_parts(const int64_t part[BW_HOT_NPART], const int den[BW_HOT_NDEN])
{
    (void)part; (void)den;
}
void bw_hot_bins_den(int n) { (void)n; }
void bw_hot_dsp_frame(int64_t wall, int64_t ran_cyc) { (void)wall; (void)ran_cyc; }
void bw_hot_dsp_lag(int lag) { (void)lag; }
void bw_hot_stage(int st, int64_t expect_us) { (void)st; (void)expect_us; }
void bw_hot_set_lock(void *cs) { (void)cs; }
