/* linux-port: included by src/main.c (upstream's) on Linux, in place of the Windows vectored exception handler; it uses
 * main.c's own statics. */

/* linux-port: the same handler as a SIGSEGV/SIGBUS handler.
 *
 * Trapped hardware registers go to the toolkit first (xbox_PosixMmioFault,
 * the POSIX counterpart of xbox_VehMmioFault: the APU, AC'97 and OHCI
 * register traps, decoded by MMIO_DECODE_POSIX_X64). Anything else is
 * reported as the Windows handler does, and the signal is then delivered
 * again with the default action, so the process ends as a crash (a core
 * dump where they are on) with the same status a shell reports for one.
 * An unattended run (BW_UNATTENDED) dumps its evidence first, as the
 * Windows build's unhandled-exception filter does.
 *
 * The native frames: Windows looks for addresses inside its image's fixed
 * range; here the executable is position-independent, so a word on the
 * stack is shown when dladdr places it in the executable. */
#include <signal.h>
#include <ucontext.h>
#include <dlfcn.h>

static struct sigaction s_prev_segv, s_prev_bus;
static uintptr_t s_exe_base;

static void bw_fault_handler(int sig, siginfo_t *si, void *ucv)
{
    ucontext_t *uc = (ucontext_t *)ucv;
    uintptr_t fault_addr = (uintptr_t)si->si_addr;
    uintptr_t rip = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
    int write = (uc->uc_mcontext.gregs[REG_ERR] & 2) != 0;     /* the page fault's W bit */

    if (xbox_PosixMmioFault(ucv, fault_addr))
        return;                          /* decoded, serviced, stepped over */

    fprintf(stderr, "[CRASH] %s at RIP=0x%llX, fault addr=0x%llX (%s)\n",
        sig == SIGBUS ? "Bus error" : "Access violation",
        (unsigned long long)rip, (unsigned long long)fault_addr, write ? "write" : "read");
    fprintf(stderr, "  Xbox regs: eax=0x%08X ecx=0x%08X edx=0x%08X esp=0x%08X\n",
        g_eax, g_ecx, g_edx, g_esp);
    fprintf(stderr, "  Xbox regs: ebx=0x%08X esi=0x%08X edi=0x%08X\n",
        g_ebx, g_esi, g_edi);
    fprintf(stderr, "  Xbox VA of fault: 0x%08X\n",
        (uint32_t)(fault_addr - (uintptr_t)g_xbox_mem_offset));
    print_guest_context((void *)rip);
    {
        uintptr_t *sp = (uintptr_t *)(uintptr_t)uc->uc_mcontext.gregs[REG_RSP];
        int i;
        fprintf(stderr, "  Native stack (return addresses in the executable):\n");
        for (i = 0; i < 64 && sp[i]; i++) {
            Dl_info di;
            if (dladdr((void *)sp[i], &di) && (uintptr_t)di.dli_fbase == s_exe_base)
                fprintf(stderr, "    [%d] 0x%llX %s\n", i, (unsigned long long)sp[i],
                        di.dli_sname ? di.dli_sname : "");
        }
    }
    fflush(stderr);
    RECOMP_ICALL_FEEDBACK_DUMP();
    if (s_unattended)
        bw_dump_evidence("crash");
    bw_log_drain(300);

    /* the previous handler, if there was one; else the default action, by
     * returning into the same fault */
    {
        struct sigaction *prev = sig == SIGBUS ? &s_prev_bus : &s_prev_segv;
        if ((prev->sa_flags & SA_SIGINFO) && prev->sa_sigaction) {
            prev->sa_sigaction(sig, si, ucv);
            return;
        }
        if (prev->sa_handler != SIG_DFL && prev->sa_handler != SIG_IGN && prev->sa_handler) {
            prev->sa_handler(sig);
            return;
        }
        signal(sig, SIG_DFL);
    }
}

static void bw_fault_handler_install(void)
{
    struct sigaction sa;
    Dl_info di;
    if (dladdr((void *)&bw_fault_handler_install, &di))
        s_exe_base = (uintptr_t)di.dli_fbase;
    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = bw_fault_handler;
    sigaction(SIGSEGV, &sa, &s_prev_segv);
    sigaction(SIGBUS, &sa, &s_prev_bus);
}
