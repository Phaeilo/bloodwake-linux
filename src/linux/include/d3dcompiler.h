/* d3dcompiler.h stand-in (linux-port branch): DXVK-native's own header, with
 * D3DCompile routed through bw_vkd3d_bridge.c.
 *
 * The compiler is vkd3d-utils', which is built with the Windows x64 calling
 * convention (its vkd3d_windows.h: WINAPI and STDMETHODCALLTYPE are
 * __attribute__((ms_abi)) on x86-64), for D3DCompile and for the methods of
 * the blobs it returns. DXVK-native's headers, which this project compiles
 * against, declare the same names with the System V convention, so a direct
 * call scrambled every argument (the first boot stopped inside vkd3d's
 * preprocessor). bw_D3DCompile calls it the right way and hands back blobs of
 * its own, whose methods use the System V convention the ID3D10Blob_* macros
 * expect. */
#ifndef BW_LINUX_D3DCOMPILER_H
#define BW_LINUX_D3DCOMPILER_H

#include_next <d3dcompiler.h>

#ifndef _WIN32
HRESULT bw_D3DCompile(const void *data, SIZE_T data_size, const char *filename,
                      const D3D_SHADER_MACRO *defines, ID3DInclude *include,
                      const char *entrypoint, const char *target, UINT sflags,
                      UINT eflags, ID3DBlob **shader, ID3DBlob **error_messages);
#define D3DCompile bw_D3DCompile
#endif

#endif
