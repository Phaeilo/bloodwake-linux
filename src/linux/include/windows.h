/* windows.h - the Linux build's stand-in (linux-port branch).
 *
 * Only on the include path of the Linux build (CMakeLists.txt). The toolkit's
 * platform layer supplies the Win32 types and the generic host primitives
 * (threads, events, locks, interlocked operations, timers) on POSIX;
 * bw_linux_compat.h (force-included everywhere, bw_linux_predef.h) adds what
 * this project uses beyond that subset.
 *
 * Where DXVK-native's headers are on the include path too (the game itself,
 * not the toolkit's libraries), both define the basic Windows types, and a
 * few differently: their own struct of the same name (RECT, POINT, SIZE,
 * GUID, LARGE_INTEGER, the same layout), and WCHAR, which is the toolkit's
 * 16-bit Xbox character but DXVK's wchar_t (what DXVK was built with, so what
 * its structures hold). One file can hold only one of each, so there:
 *  - DXVK's windows_base.h comes first and owns the names;
 *  - the toolkit's own definitions of those names are renamed away
 *    (bw_tk_*), and its functions are declared with DXVK's types, which have
 *    the toolkit's layout;
 *  - except the WCHAR family, whose width differs: the toolkit's functions
 *    keep their 16-bit strings (bw_tk_WCHAR, bw_tk_LPCWSTR), so handing one
 *    a wchar_t string is a compile error, never a silent misread.
 * DXVK's own windows.h (windows_base.h + unknwn.h), which this file hides
 * from DXVK's headers, is then included as well.
 */
#ifndef BW_LINUX_WINDOWS_H
#define BW_LINUX_WINDOWS_H

#if __has_include(<windows_base.h>) && __has_include(<unknwn.h>)
#define BW_LINUX_DXVK_TYPES 1
#ifdef XBOX_WINNT_H
#error "linux-port: include <windows.h> before the toolkit's platform headers in a file that sees DXVK"
#endif

#include <windows_base.h>

/* names DXVK and the toolkit both define: the toolkit's go to bw_tk_* */
#define GUID           bw_tk_GUID
#define LPGUID         bw_tk_LPGUID
#define PGUID          bw_tk_PGUID
#define IID            bw_tk_IID
#define CLSID          bw_tk_CLSID
#undef  REFGUID
#undef  REFIID
#undef  REFCLSID
#define REFGUID        bw_tk_REFGUID
#define REFIID         bw_tk_REFIID
#define REFCLSID       bw_tk_REFCLSID
#define LARGE_INTEGER  bw_tk_LARGE_INTEGER
#define PLARGE_INTEGER bw_tk_PLARGE_INTEGER
#define RECT           bw_tk_RECT
#define PRECT          bw_tk_PRECT
#define LPRECT         bw_tk_LPRECT
#define POINT          bw_tk_POINT
#define PPOINT         bw_tk_PPOINT
#define LPPOINT        bw_tk_LPPOINT
#define SIZE           bw_tk_SIZE
#define PSIZE          bw_tk_PSIZE
#define LPSIZE         bw_tk_LPSIZE
#define WCHAR          bw_tk_WCHAR
#define PWCHAR         bw_tk_PWCHAR
#define LPWSTR         bw_tk_LPWSTR
#define PWSTR          bw_tk_PWSTR
#define LPCWSTR        bw_tk_LPCWSTR
#define PCWSTR         bw_tk_PCWSTR

/* the toolkit's types, without its functions (the guard keeps them out) */
#define WIN32_COMPAT_H
#include "platform/xbox_winnt.h"
#undef  WIN32_COMPAT_H

/* its functions, with DXVK's types (the WCHAR family stays the toolkit's) */
#undef GUID
#undef LPGUID
#undef PGUID
#undef IID
#undef CLSID
#undef REFGUID
#undef REFIID
#undef REFCLSID
#undef LARGE_INTEGER
#undef PLARGE_INTEGER
#undef RECT
#undef PRECT
#undef LPRECT
#undef POINT
#undef PPOINT
#undef LPPOINT
#undef SIZE
#undef PSIZE
#undef LPSIZE
typedef GUID          *LPGUID, *PGUID;
typedef GUID           CLSID;
typedef LARGE_INTEGER *PLARGE_INTEGER;
typedef POINT         *PPOINT;
#define REFGUID        const GUID *
#define REFIID         const IID *
#define REFCLSID       const GUID * const
/* constants both spell, with the same values: the toolkit's spelling */
#undef WAIT_OBJECT_0
#undef WAIT_ABANDONED
#undef WAIT_TIMEOUT
#undef WAIT_FAILED
#undef DUPLICATE_CLOSE_SOURCE
#undef DUPLICATE_SAME_ACCESS
#include "platform/win32_compat.h"

/* WCHAR is DXVK's from here on */
#undef WCHAR
#undef PWCHAR
#undef LPWSTR
#undef PWSTR
#undef LPCWSTR
#undef PCWSTR
typedef WCHAR         *PWCHAR;
typedef const WCHAR   *PCWSTR;

#include <unknwn.h>

/* HRESULTs the toolkit spells only when nothing else has (its S_OK block,
 * which DXVK's came first to) */
#ifndef E_ABORT
#define E_ABORT         ((HRESULT)0x80004004L)
#endif
#ifndef E_ACCESSDENIED
#define E_ACCESSDENIED  ((HRESULT)0x80070005L)
#endif
#ifndef E_HANDLE
#define E_HANDLE        ((HRESULT)0x80070006L)
#endif

#else  /* no DXVK: the toolkit's types alone */
#include "platform/xbox_winnt.h"
#endif

#include "bw_linux_win32.h"     /* this project's Win32 names that need the types */

/* The interlocked operations, for whatever width the operand has.
 *
 * Windows' long is 32 bits, so this project's own sources count in
 * "volatile long" where the toolkit's functions take a LONG (int32_t). On
 * Linux long is 64 bits: the toolkit's functions would take the wrong width.
 * These macros follow the operand instead, with Windows' results (Increment,
 * Decrement: the new value; Exchange, ExchangeAdd, And, Or, CompareExchange:
 * the old one) and a full barrier, as Windows'. Defined after the toolkit's
 * declarations, which they would otherwise rewrite; the toolkit's own files,
 * which use LONG, keep its functions. */
#undef InterlockedIncrement
#undef InterlockedDecrement
#undef InterlockedExchange
#undef InterlockedExchangeAdd
#undef InterlockedAnd
#undef InterlockedOr
#undef InterlockedCompareExchange
#define InterlockedIncrement(p)       __atomic_add_fetch((p), 1, __ATOMIC_SEQ_CST)
#define InterlockedDecrement(p)       __atomic_sub_fetch((p), 1, __ATOMIC_SEQ_CST)
#define InterlockedExchange(p, v)     __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedExchangeAdd(p, v)  __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedAnd(p, v)          __atomic_fetch_and((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedOr(p, v)           __atomic_fetch_or((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedCompareExchange(p, x, c) __extension__ ({                    \
        __typeof__(+*(p)) bw_ice_c = (c);   /* + drops the volatile */      \
        __atomic_compare_exchange_n((p), &bw_ice_c, (x), 0,                 \
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);    \
        bw_ice_c; })

#endif
