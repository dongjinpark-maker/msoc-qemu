/* QEMU msoc only. This is NOT a target-silicon register test.
 * Run on one vCPU at EL3 without stack, MMU setup, clocks or DRAM training.
 * Each UART line prints the physical address followed by the observed word.
 */
.macro read_word pa
    ldr x9, =\pa
    ldr w10, [x9]
    bl print_pair
.endm
.macro write_word pa, data
    ldr x9, =\pa
    ldr w10, =\data
    str w10, [x9]
    dsb sy
.endm
.global _start
_start:
    ldr x11, =0x10840000          // QEMU PL011 UARTDR, even before UART setup
    read_word 0x10000000          // PRO_ID
    read_word 0x14860404          // RST_STAT
    read_word 0x14860800          // INFORM0
    read_word 0x14860c00          // no named register here in msoc.c
    read_word 0x14863c00          // SYSTEM_CONFIGURATION
    read_word 0x81000000          // DRAM
    ldr x9, =0x14860404
    ldr w10, [x9]
    tbnz w10, #29, done          // stop after the in-process reset

    write_word 0x14860404, 0     // read-only
    read_word  0x14860404
    write_word 0x14860800, 0x12345678
    write_word 0x14860c00, 0x12345678
    write_word 0x10001000, 0x12345678    // msoc.sfr (unimplemented)
    write_word 0x81000000, 0x12345678
    read_word  0x14860800
    read_word  0x14860c00
    read_word  0x10001000
    read_word  0x81000000
    write_word 0x14863c00, 2     // request system reset
done:
    mov w0, #'!'
    str w0, [x11]
1:  wfi
    b 1b

print_pair:
    mov x12, x30
    mov w0, w9
    bl hex
    mov w0, #' '
    str w0, [x11]
    mov w0, w10
    bl hex
    mov w0, #10
    str w0, [x11]
    ret x12
hex:
    mov w1, #8
1:  ror w0, w0, #28
    and w2, w0, #15
    cmp w2, #10
    add w3, w2, #'0'
    add w2, w2, #87
    csel w2, w3, w2, lo
    str w2, [x11]
    subs w1, w1, #1
    b.ne 1b
    ret
