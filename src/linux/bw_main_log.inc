/* linux-port: included by src/main.c (upstream's) on Linux, in place of the Windows log pipe; it uses
 * main.c's own statics. */

/* linux-port: no log pipe yet. The log is written by the printing thread, as
 * on Windows with BW_LOG_ASYNC=0; a drain is the C library's flush. (The same
 * pipe on Linux would be pipe(2), dup2 and the same two threads.) */
void bw_log_drain(int wait_ms)
{
    (void)wait_ms;
    fflush(stdout);
    fflush(stderr);
}

static void bw_log_pipe_init(void)
{
    const char *e = getenv("BW_LOG_ASYNC");
    if (e && e[0] && e[0] != '0')
        fprintf(stderr, "[LOG] BW_LOG_ASYNC: the log's writer thread is Windows only for now;"
                        " written by the printing thread\n");
}
