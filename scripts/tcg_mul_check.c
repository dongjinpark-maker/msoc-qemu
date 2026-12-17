/*
 * Check of QEMU's TCG: the overflow check clang emits for a 64-bit multiplication by 1.
 *
 * "mov w9, #1; smulh x9, x9, x10" gave 1 with QEMU v11.1.0 (optimizer, fold_multiply2), so code
 * built with the integer sanitizer aborted on "ubsan: mul-overflow". Fixed upstream in v11.1.2
 * (issue #4448).
 *
 *   aarch64-linux-gnu-gcc -static -O2 -o build/apps/tcg_mul_check scripts/tcg_mul_check.c
 *   adb push build/apps/tcg_mul_check /data/local/tmp/ && adb shell /data/local/tmp/tcg_mul_check
 *
 * Exit 0 and "RESULT PASS" when all products are right.
 */
#include <stdint.h>
#include <stdio.h>

/* one factor is the constant 1 in the same translation block, the result goes to its register */
static int mul_by_constant_one(const int64_t *p, int64_t *hi) {
    int64_t h;
    int overflow;

    __asm__ volatile("b 1f\n1: mov w9, #1\n ldr x10, [%2]\n mul x8, x9, x10\n smulh x9, x9, x10\n"
                     "cmp x9, x8, asr #63\n cset %w1, ne\n mov %0, x9"
                     : "=&r"(h), "=&r"(overflow)
                     : "r"(p)
                     : "x8", "x9", "x10", "cc", "memory");
    *hi = h;
    return overflow;
}

int main(void) {
    static const int64_t v[] = {0, 1, 2048, INT32_MAX, INT64_MAX, -1, -2048, INT64_MIN};
    int fail = 0;

    for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
        int64_t hi;
        const int overflow = mul_by_constant_one(&v[i], &hi);
        const int ok = !overflow && hi == (v[i] < 0 ? -1 : 0);

        printf("1 * %lld: high half %lld, overflow %d%s\n", (long long)v[i], (long long)hi, overflow,
               ok ? "" : "   WRONG");
        fail |= !ok;
    }
    puts(fail ? "RESULT FAIL" : "RESULT PASS");
    return fail;
}
