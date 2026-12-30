/* linux-port: Linux's entry point, in place of main.c's console main()
 * (Windows only there). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include "../bw_host.h"
#include "bw_host_args.h"
#include "bw_paths_linux.h"
#include "bw_sandbox.h"
#include "bw_build_info.h"
#include "bw_remote.h"

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow);

/* The process main thread keeps SDL (events, pads, the game
 * window; carried fb_present_sdl.c) and the whole boot runs on a second
 * thread. All of WinMain goes there, not only the entry point: the guest
 * registers are thread-local and xbox_MemoryLayoutInit sets the first
 * thread's stack pointer, and the settings file (applied in WinMain) can set
 * the switches the window is opened with. With RECOMP_HEADLESS=1, or no
 * display, the boot runs on this thread as on Windows. */
extern int xbox_HostWindowMain(int (*guest_main)(void));   /* video_player.h */

static int bw_linux_boot(void)
{
    return WinMain(GetModuleHandle(NULL), NULL, GetCommandLineA(), SW_SHOW);
}

int main(int argc, char **argv)
{
    /* linux-port: a plain start is the play host, with play.py's defaults
     * and the command line as environment variables (bw_host_args.c), set
     * before the settings file is read below. */
    int host = bw_host_args(argc, argv);
    if (host >= 0)
        return host;
    /* DXVK-native has no frame-latency waitable (its semaphore and handle
     * calls are stubs: the object comes back NULL) and Present ignores
     * DO_NOT_WAIT, so its present always blocks: upstream's blocking-present
     * mode, for every boot (bw_d3d11.c: two buffers, no waitable). */
    setenv("BW_GPU_PRESENT_WAIT", "1", 1);
    /* DXVK's log and cache in the game's XDG folders (bw_paths_linux.h), for
     * every way this exe starts (a boot, the host, the launcher's
     * --screen-info): unset, DXVK writes its log to the working folder,
     * which is the repo when the launcher asks. */
    {
        char dxvk[4096];
        if (!getenv("DXVK_LOG_PATH") && bw_dir(BW_DIR_STATE))
            setenv("DXVK_LOG_PATH", bw_dir(BW_DIR_STATE), 1);
        if (!getenv("DXVK_SHADER_CACHE_PATH")
                && bw_dir_sub(BW_DIR_CACHE, "dxvk", dxvk, sizeof dxvk))
            setenv("DXVK_SHADER_CACHE_PATH", dxvk, 1);
        /* Mesa's shader cache with the game's: inside its cache folder, which
         * the sandbox lets it write (Mesa's own default is ~/.cache). */
        if (!getenv("MESA_SHADER_CACHE_DIR")
                && bw_dir_sub(BW_DIR_CACHE, "mesa", dxvk, sizeof dxvk))
            setenv("MESA_SHADER_CACHE_DIR", dxvk, 1);
    }
    /* BW_HOST=1: the play host (src/linux/bw_host_linux.c) opens its own
     * window and runs each boot as a child, so it must start here, before
     * this process takes SDL for a game window. It applies the settings
     * file itself, afresh for each game (the launcher screen changes it). */
    /* The sandbox (bw_sandbox.h), before any game code: a boot of the play
     * host gets the narrow one; the host, or one boot without a host
     * (BW_HOST=0), the one with the desktop. */
    if (host == -2 && bw_host_wanted())
        return bw_host_main();          /* its sandbox once its window is open */
    /* A boot of the play host: the host's log names the build already. */
    if (!bw_remote_child())
        fprintf(stderr, "[BUILD] %s\n", bw_build_line());
    bw_sandbox_apply(bw_remote_child() ? BW_SANDBOX_BOOT : BW_SANDBOX_HOST);
    return xbox_HostWindowMain(bw_linux_boot);
}
