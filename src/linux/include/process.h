/* process.h - the Linux build's stand-in (linux-port branch): the one name
 * this project uses from the MSVC CRT's process.h. */
#ifndef BW_LINUX_PROCESS_H
#define BW_LINUX_PROCESS_H

#include <unistd.h>
#define _getpid getpid

#endif
