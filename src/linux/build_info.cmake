# build_info.cmake - the build's own facts for bw_build_info.c (linux-port
# branch), run as a script (cmake -P) on every build. Writes OUT only when
# its contents change, so an unchanged build recompiles nothing.
#
#   -DSRC=<repo> -DOUT=<header> -DCOMPILER=<id version> -DBUILD_TYPE=<type>
# BW_BUILD_VERSION (the environment, or -D) wins over git describe; build.sh
# passes it when the build container has no git. SOURCE_DATE_EPOCH, when
# set, is the build time (a reproducible build), else now.
set(version "$ENV{BW_BUILD_VERSION}")
if(NOT version AND DEFINED BW_BUILD_VERSION)
    set(version "${BW_BUILD_VERSION}")
endif()
set(commit "$ENV{BW_BUILD_COMMIT}")
find_program(GIT git)
if(GIT AND EXISTS "${SRC}/.git")
    if(NOT version)
        # The port's own tags first (linux-<upstream tag>), else upstream's.
        execute_process(COMMAND ${GIT} -C "${SRC}" describe --tags --match "linux-*" --dirty
                        OUTPUT_VARIABLE version OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET RESULT_VARIABLE r)
        if(r)
            execute_process(COMMAND ${GIT} -C "${SRC}" describe --tags --always --dirty
                            OUTPUT_VARIABLE version OUTPUT_STRIP_TRAILING_WHITESPACE
                            ERROR_QUIET RESULT_VARIABLE r)
        endif()
        if(r)
            set(version "")
        endif()
    endif()
    if(NOT commit)
        execute_process(COMMAND ${GIT} -C "${SRC}" rev-parse --short=12 HEAD
                        OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET RESULT_VARIABLE r)
        if(r)
            set(commit "")
        endif()
    endif()
endif()
if(NOT version)
    set(version "unknown")
endif()
if(NOT commit)
    set(commit "unknown")
endif()
string(TIMESTAMP when "%Y-%m-%d %H:%M UTC" UTC)   # honours SOURCE_DATE_EPOCH

set(text "/* Written by src/linux/build_info.cmake on each build: do not edit. */
#define BW_BUILD_VERSION \"${version}\"
#define BW_BUILD_COMMIT \"${commit}\"
#define BW_BUILD_TIME \"${when}\"
#define BW_BUILD_COMPILER \"${COMPILER}\"
#define BW_BUILD_TYPE \"${BUILD_TYPE}\"
")
set(old "")
if(EXISTS "${OUT}")
    file(READ "${OUT}" old)
endif()
if(NOT old STREQUAL text)
    file(WRITE "${OUT}" "${text}")
endif()
