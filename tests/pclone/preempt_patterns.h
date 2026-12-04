/* Each assembly window checks the restored registers before returning.
 * Query only between windows so the timer must capture the live patterns.
 * Keep both peers runnable until both delayed returns have been observed. */
static long run_preempt_patterns(unsigned role, long fpu)
{
    unsigned cycle;
    long error;
#if defined(__mc68000__)
    extern long clone_preempt_registers(long), clone_preempt_registers_alt(long);
#else
    extern long clone_preempt_registers(void), clone_preempt_registers_alt(void);
    (void)fpu;
#endif
    for (cycle = 1; cycle <= 64; cycle++) {
#if defined(__mc68000__)
        error = role ? clone_preempt_registers_alt(fpu) : clone_preempt_registers(fpu);
#else
        error = role ? clone_preempt_registers_alt() : clone_preempt_registers();
#endif
        if (error) return error;
        if (cycle >= 4 && pclone_trap(0, 0xc713c102UL) == 3) return 0;
    }
    return 6; /* At least one timer pattern was never restored. */
}
