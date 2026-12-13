/* Freestanding AArch64 test firmware, one core. No Linux or Android is involved. */
typedef unsigned int u32;
#define REG(pa) (*(volatile u32 *)(pa))
#define ISP(off) REG(0x10900000u + (off))

__attribute__((noreturn)) void _start(void)
{
    char result = 'T';                       /* bounded wait expired */
    ISP(0x00) = 1;                          /* POWER */
    for (int i = 0; i < 6; i++) {
        u32 status = ISP(0x04);             /* bit 0 PWR_OK, bit 1 CLK_OK */
        if ((status & FW_MASK) == FW_MASK) {
            ISP(0x08) = 1;                  /* START */
            result = ISP(0x0c) ? 'S' : 'R'; /* ACTIVE or rejected */
            break;
        }
    }
    REG(0x13820030) = 0x301;                /* msoc PL011, result only */
    REG(0x13820000) = result;
    REG(0x11863a00) = 2;                    /* stop this -no-reboot instance */
    for (;;) __asm__ volatile("wfi");
}
