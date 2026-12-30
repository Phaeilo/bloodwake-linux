/* bw_linux_predef.h - MSVC keywords for GCC and Clang (linux-port branch).
 *
 * Force-included into every C file of the Linux build (CMakeLists.txt,
 * -include), because some sources use these keywords without including
 * windows.h: recomp_manual.c declares its few Win32 functions itself, as the
 * generated code's names clash with the SDK's. Then bw_linux_compat.h, which
 * needs no Win32 types.
 */
#ifndef BW_LINUX_PREDEF_H
#define BW_LINUX_PREDEF_H

#ifndef _WIN32

/* __declspec(x): each attribute this project uses, as GCC spells it */
#define __declspec(x) BW_DECLSPEC_##x
#define BW_DECLSPEC_thread __thread
#define BW_DECLSPEC_noinline __attribute__((noinline))
#define BW_DECLSPEC_dllexport __attribute__((visibility("default")))
#define BW_DECLSPEC_dllimport
#define BW_DECLSPEC_align(n) __attribute__((aligned(n)))

/* x86-32 calling conventions: no meaning on x86-64 Linux (the toolkit's
 * platform/xbox_winnt.h defines them the same way) */
#define __stdcall
#define __cdecl
#define __fastcall

#endif

/* The Win32 names beyond the toolkit's platform layer (plain C types only). */
/* MSVC's sized integer keyword */
#define __int64 long long
#define __int32 int
#define __int16 short
#define __int8  char

#include "bw_linux_compat.h"

#endif
