/* dxgi1_6.h - DXVK-native's, with the play host's swap chain (linux-port).
 *
 * In a boot of the play host (src/linux/bw_host_linux.c) the game has no
 * window of its own: its frames go to the host's (src/linux/bw_remote_swap.c).
 * There CreateSwapChainForHwnd makes that swap chain, and
 * MakeWindowAssociation has no window to watch. Elsewhere both are DXVK's. */
#ifndef BW_LINUX_DXGI1_6_H
#define BW_LINUX_DXGI1_6_H

#include_next <dxgi1_6.h>

HRESULT bw_remote_swap_for_hwnd(IDXGIFactory2 *factory, IUnknown *device, HWND hwnd,
                                const DXGI_SWAP_CHAIN_DESC1 *desc,
                                const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *fullscreen,
                                IDXGIOutput *output, IDXGISwapChain1 **out);
HRESULT bw_remote_window_association(IDXGIFactory2 *factory, HWND hwnd, UINT flags);

#ifdef IDXGIFactory2_CreateSwapChainForHwnd
#undef IDXGIFactory2_CreateSwapChainForHwnd
#define IDXGIFactory2_CreateSwapChainForHwnd(This, pDevice, hWnd, pDesc, pFullscreenDesc, \
                                             pRestrictToOutput, ppSwapChain) \
    bw_remote_swap_for_hwnd((This), (pDevice), (hWnd), (pDesc), (pFullscreenDesc), \
                            (pRestrictToOutput), (ppSwapChain))
#undef IDXGIFactory2_MakeWindowAssociation
#define IDXGIFactory2_MakeWindowAssociation(This, WindowHandle, Flags) \
    bw_remote_window_association((This), (WindowHandle), (Flags))
#endif

#endif
