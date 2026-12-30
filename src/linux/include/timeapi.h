/* timeapi.h - the Linux build's stand-in (linux-port branch).
 *
 * Windows' timer resolution: Linux's sleeps and timers are already precise
 * (high-resolution timers), so there is nothing to raise. */
#ifndef BW_LINUX_TIMEAPI_H
#define BW_LINUX_TIMEAPI_H
#define TIMERR_NOERROR 0u
#define timeBeginPeriod(ms) ((void)(ms), TIMERR_NOERROR)
#define timeEndPeriod(ms)   ((void)(ms), TIMERR_NOERROR)
#endif
