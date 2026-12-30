/* bw_host_args.h - how `bloodwake` starts on Linux (linux-port branch). */
#ifndef BW_HOST_ARGS_H
#define BW_HOST_ARGS_H

/* The command line and play defaults (bw_host_args.c): -1 no host, -2 be the
 * host, else exit with that code. */
int bw_host_args(int argc, char **argv);

#endif
