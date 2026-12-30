/* bw_alt_names.c - MSVC's /alternatename fallbacks, for GCC (linux-port).
 *
 * Upstream's hooks call a few generated functions by their names
 * (recomp_manual.c, bw_remaster_hooks.c) and tell MSVC's linker to use the
 * address name when there is no names file, as in the public build:
 * #pragma comment(linker, "/alternatename:<named>=sub_<addr>"), which GCC
 * ignores. Here each named function has a weak definition that calls the
 * address name (a weak reference): with the names file the generated named
 * function wins and the address name doesn't exist; without it, this calls
 * the generated sub_<addr>. This file must stay out of the recompiler's hook
 * scan (tools/run_pipeline.py: src/recomp_manual.c and src/bw_*_hooks.c only),
 * which would read these names as hooks. */

extern void sub_000FD27A(void) __attribute__((weak));
__attribute__((weak)) void DSound_ApuOnVoiceIdle_000FD27A(void)
{
    sub_000FD27A();
}

extern void sub_00126300(void) __attribute__((weak));
__attribute__((weak)) void D3DDevice_SetRenderState_Simple_00126300(void)
{
    sub_00126300();
}
