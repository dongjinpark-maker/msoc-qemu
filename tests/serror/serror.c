/*
 * Bare-metal test of the physical SError that the msoc machine raises for a bus error
 * (patches/qemu/0020, machine option async-abort). Runs as the boot ROM, from EL3.
 * scripts/serror_test.sh builds and runs it. Built with -DSYNC it checks the machine with
 * async-abort=off instead: every bus error is a synchronous External abort. Built with -DZERO
 * it checks empty-sfr=zero: the SFR ranges read as zero where no block is.
 *
 * What a bus error is expected to do, as the cores of the SoC report it:
 *   a store, a load from Device or Non-cacheable memory: the instruction completes and an
 *     SError is pending. It is taken at the Exception level that SCR_EL3.EA and
 *     HCR_EL2.AMO give, when PSTATE.A does not mask it there;
 *   a load from Write-Back Normal memory: a synchronous Data Abort.
 */
typedef unsigned long u64;
typedef unsigned int u32;

#define UART            0x10840000UL
#define NOTHING         0x43000000UL    /* nothing is mapped there: a decode error */
#define CHIPID          0x10000000UL    /* a block of the SFR range, one page */
#define CHIPID_VALUE    0xe9965000UL
#define VA_WB           0x43000000UL    /* with the MMU on: the same address through ... */
#define VA_DEVICE       0x83000000UL
#define VA_NC           0xc3000000UL

#define ESR_SERROR      0xbe000011UL    /* EC SError, IL, AET uncontainable, DFSC 0x11 */
#define DISR_SERROR     0x80000011UL    /* DISR_EL1.A and the same syndrome */
#define ISR_A           (1UL << 8)
#define SCR_EA          (1UL << 3)
#define SCR_RW          (1UL << 10)
#define SCR_EEL2        (1UL << 18)
#define HCR_AMO         (1UL << 5)
#define HCR_RW          (1UL << 31)
#define PSR_A           (1UL << 8)
#define SPSR_EL1H       0x3c5UL         /* EL1h, D A I F masked */

extern void do_store(u64 addr, u32 value);
extern u32 do_load(u64 addr);
extern void do_esb(void);
extern void run_at(u64 spsr, void (*fn)(void));
extern char store_insn[], load_insn[];

struct rec { u32 n, slot, el; u64 esr, elr, far; };
static volatile struct rec serr, sync;
static int failed;
static u64 pgd[512] __attribute__((aligned(4096), unused));

#define rd(reg)         ({ u64 v_; __asm__ volatile("mrs %0, " #reg : "=r"(v_)); v_; })
#define wr(reg, v)      do { u64 v_ = (v); __asm__ volatile("msr " #reg ", %0" : : "r"(v_)); } while (0)
#define isb()           __asm__ volatile("isb")
#define DISR_EL1        s3_0_c12_c1_1

static void putc(char c) { *(volatile u32 *)UART = c; }
static void puts(const char *s) { while (*s) putc(*s++); }
static void hex(u64 v)
{
    puts("0x");
    for (int i = 60; i >= 0; i -= 4) {
        if (i && !(v >> i)) continue;
        putc("0123456789abcdef"[(v >> i) & 15]);
    }
}

static void done(void)
{
    static u64 blk[2];

    puts(failed ? "RESULT FAIL\n" : "RESULT PASS\n");
    blk[0] = 0x20026;           /* ADP_Stopped_ApplicationExit */
    blk[1] = failed;
    __asm__ volatile("mov w0, #0x20\n mov x1, %0\n hlt #0xf000" : : "r"(blk) : "x0", "x1");
    for (;;) { }
}

static void check(const char *what, u64 got, u64 want)
{
    if (got == want) return;
    failed = 1;
    puts("  FAIL "); puts(what); puts(": "); hex(got); puts(", expected "); hex(want); putc('\n');
}

static u32 cur_el(void) { return (rd(CurrentEL) >> 2) & 3; }

/* Called by the vector code. Nonzero: an SMC came in, go back to the caller of run_at(). */
long c_exc(u32 slot)
{
    u32 el = cur_el();
    u64 esr = el == 3 ? rd(esr_el3) : el == 2 ? rd(esr_el2) : rd(esr_el1);
    u64 elr = el == 3 ? rd(elr_el3) : el == 2 ? rd(elr_el2) : rd(elr_el1);
    u32 ec = esr >> 26;

    if ((slot & 3) == 3) {
        serr.n++; serr.slot = slot; serr.el = el; serr.esr = esr; serr.elr = elr;
        return 0;
    }
    if ((slot & 3) == 0 && el == 3 && ec == 0x17) {
        return 1;
    }
    if ((slot & 3) == 0 && (ec == 0x24 || ec == 0x25)) {
        sync.n++; sync.slot = slot; sync.el = el; sync.esr = esr; sync.elr = elr;
        sync.far = el == 3 ? rd(far_el3) : el == 2 ? rd(far_el2) : rd(far_el1);
        /* step over the instruction */
        if (el == 3) wr(elr_el3, elr + 4); else if (el == 2) wr(elr_el2, elr + 4);
        else wr(elr_el1, elr + 4);
        return 0;
    }
    puts("unexpected exception, slot "); hex(slot); puts(" EL"); hex(el);
    puts(" ESR "); hex(esr); puts(" ELR "); hex(elr); putc('\n');
    failed = 1;
    done();
    return 0;
}

static void clear(void)
{
    serr.n = sync.n = 0;
    wr(DISR_EL1, 0);
}

static void __attribute__((unused)) mask(void) { __asm__ volatile("msr daifset, #4"); }
static void unmask(void) { __asm__ volatile("msr daifclr, #4"); isb(); }
static void title(const char *s) { puts(s); putc('\n'); }

/* An SError was taken: once, through this vector slot, at this level, after the instruction. */
static void __attribute__((unused)) taken(u32 slot, u32 el, char *insn)
{
    check("SError count", serr.n, 1);
    check("sync abort count", sync.n, 0);
    if (serr.n) {
        check("vector slot", serr.slot, slot);
        check("taken at EL", serr.el, el);
        check("ESR", serr.esr, ESR_SERROR);
        if (serr.elr == (u64)insn) check("ELR is past the instruction", 0, 1);
    }
    check("ISR_EL1.A afterwards", rd(isr_el1) & ISR_A, 0);
}

/* ---- the SFR ranges: 0x1000_0000..0x3fff_ffff and 0x6000_0000..0x6fff_ffff ---- */
static const u64 __attribute__((unused)) empty_sfr[] = {
    0x10001000UL,       /* the page after the chip ID */
    0x15000000UL, 0x3ffffffcUL, 0x60000000UL, 0x6ffffffcUL,
};
#define NUM_EMPTY_SFR   (sizeof(empty_sfr) / sizeof(empty_sfr[0]))

static void __attribute__((unused)) sfr_block(void)
{
    title("SFR range: a register of a block answers as before");
    clear(); wr(scr_el3, SCR_RW | SCR_EA); isb(); unmask();
    check("chip ID", do_load(CHIPID), CHIPID_VALUE);
    check("SError count", serr.n, 0);
    check("sync abort count", sync.n, 0);
}

#if !defined(SYNC) && !defined(ZERO)
static void sfr_tests(void)
{
    sfr_block();
    for (u32 i = 0; i < NUM_EMPTY_SFR; i++) {
        puts("SFR range, no block at "); hex(empty_sfr[i]); puts(": store, load\n");
        clear();
        do_store(empty_sfr[i], 0x1234);
        taken(7, 3, store_insn);
        clear();
        check("value read", do_load(empty_sfr[i]), 0);
        taken(7, 3, load_insn);
    }
    mask();
}

/* ---- at EL3, MMU off: every data access is to Device memory ---- */
static void el3_tests(void)
{
    title("EL3, SCR_EL3.EA=1, unmasked: store");
    clear(); wr(scr_el3, SCR_RW | SCR_EA); isb(); unmask();
    do_store(NOTHING, 0x1234);
    taken(7, 3, store_insn);

    title("EL3, SCR_EL3.EA=1, unmasked: load from Device memory");
    clear();
    check("value read", do_load(NOTHING), 0);
    taken(7, 3, load_insn);

    title("EL3, masked: stays pending, taken when unmasked");
    clear(); mask();
    do_store(NOTHING, 0);
    check("SError count while masked", serr.n, 0);
    check("ISR_EL1.A while masked", rd(isr_el1) & ISR_A, ISR_A);
    unmask();
    taken(7, 3, store_insn);

    title("EL3, masked: ESB defers it to DISR_EL1");
    clear(); mask();
    do_store(NOTHING, 0);
    do_esb();
    check("DISR_EL1", rd(DISR_EL1), DISR_SERROR);
    check("ISR_EL1.A after ESB", rd(isr_el1) & ISR_A, 0);
    unmask();
    check("SError count", serr.n, 0);

    title("EL3, SCR_EL3.EA=0, unmasked: not taken at EL3");
    clear(); wr(scr_el3, SCR_RW); isb();
    do_store(NOTHING, 0);
    check("SError count", serr.n, 0);
    check("ISR_EL1.A", rd(isr_el1) & ISR_A, ISR_A);
    do_esb();
    check("DISR_EL1 after ESB", rd(DISR_EL1), DISR_SERROR);
    check("ISR_EL1.A after ESB", rd(isr_el1) & ISR_A, 0);
    mask();
}

/* ---- at EL3 with the MMU on: the memory type decides ---- */
static void mmu_tests(void)
{
    /* 1 GiB blocks, AF, inner shareable; index 0 Write-Back, 1 Device, 2 Non-cacheable */
    pgd[0] = 0x00000000UL | 0x701;
    pgd[1] = 0x40000000UL | 0x701;
    pgd[2] = 0x40000000UL | 0x705 | (1UL << 54);
    pgd[3] = 0x40000000UL | 0x709 | (1UL << 54);
    wr(mair_el3, 0x4404ff);
    wr(tcr_el3, 0x80823519UL);          /* 39 bit, 4K, Write-Back walks, 40 bit output */
    wr(ttbr0_el3, (u64)pgd);
    isb();
    wr(sctlr_el3, rd(sctlr_el3) | 1);
    isb();

    title("MMU on: load from Write-Back Normal memory is a synchronous abort");
    clear(); wr(scr_el3, SCR_RW | SCR_EA); isb(); unmask();
    do_load(VA_WB);
    check("sync abort count", sync.n, 1);
    check("SError count", serr.n, 0);
    check("vector slot", sync.slot, 4);
    check("ESR", sync.esr, 0x96000010);
    check("ELR", sync.elr, (u64)load_insn);
    check("FAR", sync.far, VA_WB);

    title("MMU on: store to Write-Back Normal memory");
    clear();
    do_store(VA_WB, 0);
    taken(7, 3, store_insn);

    title("MMU on: load from Device memory");
    clear();
    do_load(VA_DEVICE);
    taken(7, 3, load_insn);

    title("MMU on: load from Non-cacheable Normal memory");
    clear();
    do_load(VA_NC);
    taken(7, 3, load_insn);

    mask();
    wr(sctlr_el3, rd(sctlr_el3) & ~1UL);
    isb();
}

/* ---- from Secure EL1 ---- */
static u64 seen_isr, seen_disr;
static void el1_store(void) { do_store(NOTHING, 0); }
static void el1_store_esb(void)
{
    do_store(NOTHING, 0);
    seen_isr = rd(isr_el1);
    do_esb();
    seen_disr = rd(DISR_EL1);
}

static void el1_tests(void)
{
    title("EL1 unmasked, no routing: taken at EL1");
    clear(); wr(scr_el3, SCR_RW); isb();
    run_at(SPSR_EL1H & ~PSR_A, el1_store);
    taken(7, 1, store_insn);

    title("EL1 masked, no routing: pending, ESB defers it");
    clear(); seen_isr = seen_disr = 0;
    run_at(SPSR_EL1H, el1_store_esb);
    check("SError count", serr.n, 0);
    check("ISR_EL1.A at EL1", seen_isr & ISR_A, ISR_A);
    check("DISR_EL1 at EL1", seen_disr, DISR_SERROR);
    check("ISR_EL1.A afterwards", rd(isr_el1) & ISR_A, 0);

    title("EL1 masked, SCR_EL3.EA=1: taken at EL3 all the same");
    clear(); wr(scr_el3, SCR_RW | SCR_EA); isb();
    run_at(SPSR_EL1H, el1_store);
    taken(11, 3, store_insn);

    title("EL1 masked, HCR_EL2.AMO=1 (Secure EL2 on): taken at EL2");
    clear(); wr(scr_el3, SCR_RW | SCR_EEL2); wr(hcr_el2, HCR_RW | HCR_AMO); isb();
    run_at(SPSR_EL1H, el1_store);
    taken(11, 2, store_insn);
    wr(hcr_el2, HCR_RW); wr(scr_el3, SCR_RW); isb();
}
#elif defined(ZERO)
/* ---- empty-sfr=zero: no error in the SFR ranges, as before elsewhere ---- */
static void zero_tests(void)
{
    sfr_block();
    for (u32 i = 0; i < NUM_EMPTY_SFR; i++) {
        puts("empty-sfr=zero, no block at "); hex(empty_sfr[i]); puts(": store, load\n");
        clear();
        do_store(empty_sfr[i], 0x1234);
        check("value read", do_load(empty_sfr[i]), 0);
        check("SError count", serr.n, 0);
        check("sync abort count", sync.n, 0);
    }
    title("empty-sfr=zero: outside the SFR ranges still a bus error");
    clear();
    do_store(NOTHING, 0);
    taken(7, 3, store_insn);
    mask();
}
#else
/* ---- async-abort=off: every bus error is synchronous ---- */
static void sync_tests(void)
{
    title("async-abort=off: store");
    clear(); wr(scr_el3, SCR_RW | SCR_EA); isb(); unmask();
    do_store(NOTHING, 0);
    check("sync abort count", sync.n, 1);
    check("SError count", serr.n, 0);
    check("ESR", sync.esr, 0x96000050);
    check("ELR", sync.elr, (u64)store_insn);
    check("FAR", sync.far, NOTHING);
    check("ISR_EL1.A", rd(isr_el1) & ISR_A, 0);

    title("async-abort=off: load");
    clear();
    do_load(NOTHING);
    check("sync abort count", sync.n, 1);
    check("SError count", serr.n, 0);
    check("ESR", sync.esr, 0x96000010);
    check("ELR", sync.elr, (u64)load_insn);

    title("async-abort=off: load where the SFR range has no block");
    clear();
    do_load(empty_sfr[1]);
    check("sync abort count", sync.n, 1);
    check("SError count", serr.n, 0);
    check("ESR", sync.esr, 0x96000010);
    check("FAR", sync.far, empty_sfr[1]);
    mask();
}
#endif

void main(void)
{
    *(volatile u32 *)(UART + 0x30) = 0x301;     /* PL011: enable, transmit, receive */
#if !defined(SYNC) && !defined(ZERO)
    el3_tests();
    sfr_tests();
    mmu_tests();
    el1_tests();
#elif defined(ZERO)
    zero_tests();
#else
    sync_tests();
#endif
    done();
}
