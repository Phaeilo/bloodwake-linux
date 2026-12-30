/* tlhelp32.h - the Linux build's stand-in (linux-port branch).
 *
 * Thread snapshots serve test aids that stop the other threads (Windows'
 * SuspendThread by thread id), which Linux does not offer a process: the
 * snapshot is refused, and those aids stop at once. */
#ifndef BW_LINUX_TLHELP32_H
#define BW_LINUX_TLHELP32_H

#include <windows.h>

#define TH32CS_SNAPTHREAD 0x00000004u

typedef struct tagTHREADENTRY32 {
    DWORD dwSize;
    DWORD cntUsage;
    DWORD th32ThreadID;
    DWORD th32OwnerProcessID;
    LONG  tpBasePri;
    LONG  tpDeltaPri;
    DWORD dwFlags;
} THREADENTRY32, *LPTHREADENTRY32;

#define CreateToolhelp32Snapshot(flags, pid) ((void)(flags), (void)(pid), INVALID_HANDLE_VALUE)
#define Thread32First(snap, te)              ((void)(snap), (void)(te), FALSE)
#define Thread32Next(snap, te)               ((void)(snap), (void)(te), FALSE)

#endif
