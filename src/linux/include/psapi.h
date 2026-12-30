/* psapi.h - the Linux build's stand-in (linux-port branch).
 *
 * The process memory counters' type, for bw_apu_hot.c (BW_APU_HOTSTAT, a test
 * aid), which looks the function up at run time and goes without it when the
 * lookup fails, as it does here (GetProcAddress, bw_linux_compat.h).
 */
#ifndef BW_LINUX_PSAPI_H
#define BW_LINUX_PSAPI_H

#include <windows.h>

typedef struct {
    DWORD cb, PageFaultCount;
    SIZE_T PeakWorkingSetSize, WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage, QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage, QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage, PeakPagefileUsage;
} PROCESS_MEMORY_COUNTERS, *PPROCESS_MEMORY_COUNTERS;

#endif
