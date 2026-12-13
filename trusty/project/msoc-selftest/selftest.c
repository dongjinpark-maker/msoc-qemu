/*
 * msoc: boot-time check for Trusty running as a secure partition.
 *
 * Under an SPMC Trusty has no interrupt controller of its own. Its timer is the SPMC's
 * emulation of the EL1 physical timer, and the timer interrupt is a virtual interrupt
 * that the interrupt driver fetches from the SPMC. If one link of that chain is missing
 * the system still boots; only a thread that sleeps never wakes up. This check makes
 * the chain visible on the console with two sleeps:
 *
 * - a short one during initialization, while Trusty still has the CPU. The interrupt
 *   arrives while Trusty runs.
 * - a longer one in a thread of its own, which ends after Trusty has handed the CPU to
 *   the normal world. The SPMC keeps that interrupt pending and raises the schedule
 *   receiver interrupt; the thread wakes up, and reports, when the normal world gives
 *   Trusty the CPU again with FFA_RUN, however long that takes. (A direct request does
 *   not do it: Trusty answers those with interrupts masked.)
 */

#include <kernel/thread.h>
#include <lk/init.h>
#include <platform.h>
#include <stdio.h>

#define MSOC_SELFTEST_SLEEP_MS 20
#define MSOC_SELFTEST_LATE_SLEEP_MS 1000

/*
 * In the formats below, the "x" after a conversion is a modifier of Trusty's printf: print
 * the number as it is. Without it a release build prints numbers above 4096 as "***".
 */

static int msoc_selftest_late(void* arg) {
    lk_time_ns_t start = current_time_ns();

    thread_sleep(MSOC_SELFTEST_LATE_SLEEP_MS);
    printf("msoc selftest: the thread that slept %d ms woke up after %llux ms, "
           "when Trusty ran again\n",
           MSOC_SELFTEST_LATE_SLEEP_MS,
           (unsigned long long)((current_time_ns() - start) / 1000000));
    return 0;
}

static void msoc_selftest(uint level) {
    lk_time_ns_t start;
    lk_time_ns_t elapsed;
    thread_t* thread;

    printf("msoc selftest: sleeping %d ms\n", MSOC_SELFTEST_SLEEP_MS);
    start = current_time_ns();
    thread_sleep(MSOC_SELFTEST_SLEEP_MS);
    elapsed = current_time_ns() - start;
    printf("msoc selftest: woke up after %llux us, the timer interrupt works\n",
           (unsigned long long)(elapsed / 1000));

    thread = thread_create("msoc-selftest", msoc_selftest_late, NULL,
                           DEFAULT_PRIORITY, DEFAULT_STACK_SIZE);
    if (!thread) {
        printf("msoc selftest: cannot create the thread for the second sleep\n");
        return;
    }
    thread_detach_and_resume(thread);
}

/* After the platform and lib/sm are up, before the apps start */
LK_INIT_HOOK(msoc_selftest, msoc_selftest, LK_INIT_LEVEL_APPS - 1);
