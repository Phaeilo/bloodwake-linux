/* d3d11_4.h - DXVK-native's, with Windows' fence events (linux-port branch).
 *
 * DXVK-native's ID3D11Fence::SetEventOnCompletion sets its event through a
 * stub that does nothing (with no event, it blocks until the value is
 * reached). As on Windows, the event is set here when the fence reaches the
 * value: src/linux/bw_dxvk_fence.c waits for it on a thread of its own. So
 * upstream's GPU back end (bw_d3d11.c) uses fences as it does on Windows. */
#ifndef BW_LINUX_D3D11_4_H
#define BW_LINUX_D3D11_4_H

#include_next <d3d11_4.h>

HRESULT bw_dxvk_fence_set_event(ID3D11Fence *fence, UINT64 value, HANDLE event);

#ifdef ID3D11Fence_SetEventOnCompletion
#undef ID3D11Fence_SetEventOnCompletion
#define ID3D11Fence_SetEventOnCompletion(This, Value, hEvent) \
    bw_dxvk_fence_set_event((This), (Value), (hEvent))
#endif

#endif
