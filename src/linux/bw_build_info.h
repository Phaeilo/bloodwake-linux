/* bw_build_info.h - what this build is (linux-port branch): its version (git
 * describe), commit, build time, compiler and the libraries it was built
 * with, for --version, the logs and the launcher screen. The facts come from
 * src/linux/build_info.cmake, run on every build. */
#ifndef BW_BUILD_INFO_H
#define BW_BUILD_INFO_H

#ifdef __cplusplus
extern "C" {
#endif

/* The version alone ("v0.3.3-7-g1234abc", "unknown" without git). */
const char *bw_build_version(void);

/* One line: "Blood Wake (Linux port) <version>, built <time> (<commit>,
 * <compiler>, <type>; DXVK <v>, vkd3d <v>)". */
const char *bw_build_line(void);

#ifdef __cplusplus
}
#endif

#endif
