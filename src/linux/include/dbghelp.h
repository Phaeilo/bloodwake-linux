/* dbghelp.h - the Linux build's stand-in (linux-port branch).
 *
 * Address to symbol, for the fault report (main.c), the frame log and the
 * profiler: dladdr, which names what the executable exports (it is linked
 * with -rdynamic, so its own functions are among them; static ones are not)
 * and the shared libraries' symbols. No line numbers. */
#ifndef BW_LINUX_DBGHELP_H
#define BW_LINUX_DBGHELP_H

#include <windows.h>

#define SYMOPT_UNDNAME        0x00000002u
#define SYMOPT_DEFERRED_LOADS 0x00000004u
#define SYMOPT_LOAD_LINES     0x00000010u
#define MAX_SYM_NAME          2000

typedef struct _SYMBOL_INFO {
    ULONG   SizeOfStruct;
    ULONG   TypeIndex;
    ULONG64 Reserved[2];
    ULONG   Index;
    ULONG   Size;
    ULONG64 ModBase;
    ULONG   Flags;
    ULONG64 Value;
    ULONG64 Address;
    ULONG   Register;
    ULONG   Scope;
    ULONG   Tag;
    ULONG   NameLen;
    ULONG   MaxNameLen;
    CHAR    Name[1];        /* MaxNameLen more past the struct, as on Windows */
} SYMBOL_INFO, *PSYMBOL_INFO;

typedef struct _IMAGEHLP_MODULE64 {
    DWORD   SizeOfStruct;
    DWORD64 BaseOfImage;
    DWORD   ImageSize;
    DWORD   TimeDateStamp;
    DWORD   CheckSum;
    DWORD   NumSyms;
    DWORD   SymType;
    CHAR    ModuleName[32];
    CHAR    ImageName[256];
    CHAR    LoadedImageName[256];
} IMAGEHLP_MODULE64, *PIMAGEHLP_MODULE64;

typedef struct _IMAGEHLP_LINE64 {
    DWORD   SizeOfStruct;
    PVOID   Key;
    DWORD   LineNumber;
    PCHAR   FileName;
    DWORD64 Address;
} IMAGEHLP_LINE64, *PIMAGEHLP_LINE64;

#define SymSetOptions(o)                ((DWORD)(o))
#define SymInitialize(p, path, invade)  ((void)(p), (void)(path), (void)(invade), TRUE)
#define SymCleanup(p)                   ((void)(p), TRUE)
#define SymRefreshModuleList(p)         ((void)(p), TRUE)
BOOL SymFromAddr(HANDLE proc, DWORD64 addr, DWORD64 *disp, SYMBOL_INFO *si);
BOOL SymGetModuleInfo64(HANDLE proc, DWORD64 addr, IMAGEHLP_MODULE64 *mi);
/* no line numbers: FALSE */
#define SymGetLineFromAddr64(p, a, d, l) ((void)(p), (void)(a), (void)(d), (void)(l), FALSE)

#endif
