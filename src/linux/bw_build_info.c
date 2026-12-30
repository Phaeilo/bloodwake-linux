/* bw_build_info.c - what this build is (linux-port branch). See
 * bw_build_info.h. */
#include "bw_build_info.h"
#include "bw_build_info_gen.h"     /* written in the build folder by build_info.cmake */

#include <stdio.h>

#ifndef BW_DXVK_VERSION
#define BW_DXVK_VERSION "?"
#endif
#ifndef BW_VKD3D_VERSION
#define BW_VKD3D_VERSION "?"
#endif

const char *bw_build_version(void)
{
    return BW_BUILD_VERSION;
}

const char *bw_build_line(void)
{
    static char line[512];
    if (!line[0])
        snprintf(line, sizeof line,
                 "Blood Wake (Linux port) %s, built %s (%s, %s, %s; DXVK %s, vkd3d %s)",
                 BW_BUILD_VERSION, BW_BUILD_TIME, BW_BUILD_COMMIT, BW_BUILD_COMPILER,
                 BW_BUILD_TYPE, BW_DXVK_VERSION, BW_VKD3D_VERSION);
    return line;
}
