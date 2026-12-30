/* avrt.h - the Linux build's stand-in (linux-port branch).
 *
 * MMCSS, Windows' scheduling class for audio threads (bw_apu_out.c). Not
 * available: the calls report failure, which the sound output already
 * handles (it runs at normal priority). TODO(linux): a realtime priority via
 * rtkit or SCHED_FIFO where allowed.
 */
#ifndef BW_LINUX_AVRT_H
#define BW_LINUX_AVRT_H

#include <windows.h>

static inline HANDLE AvSetMmThreadCharacteristicsW(const wchar_t *task, DWORD *index)
{
    (void)task; (void)index;
    return NULL;
}
static inline HANDLE AvSetMmThreadCharacteristicsA(const char *task, DWORD *index)
{
    (void)task; (void)index;
    return NULL;
}
static inline BOOL AvRevertMmThreadCharacteristics(HANDLE h)
{
    (void)h;
    return TRUE;
}

#endif
