/* shlobj.h - the Linux build's stand-in (linux-port branch).
 *
 * The one known folder this project asks for, CSIDL_LOCAL_APPDATA (settings,
 * saves, the shader cache), is $XDG_DATA_HOME, or ~/.local/share: one tree,
 * as on Windows. Wide paths (wchar_t) as the callers build them. */
#ifndef BW_LINUX_SHLOBJ_H
#define BW_LINUX_SHLOBJ_H

#include <windows.h>

#define CSIDL_LOCAL_APPDATA 0x001c
#define CSIDL_APPDATA       0x001a

/* path: MAX_PATH wide characters. S_OK, or E_FAIL with no home to name. */
HRESULT SHGetFolderPathW(HWND owner, int csidl, HANDLE token, DWORD flags, wchar_t *path);
/* Every missing folder of the path: ERROR_SUCCESS, ERROR_ALREADY_EXISTS if
 * the whole path was there, or the error. */
int SHCreateDirectoryExW(HWND owner, const wchar_t *path, const void *sa);

#endif
