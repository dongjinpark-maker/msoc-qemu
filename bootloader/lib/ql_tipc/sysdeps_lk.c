/*
 * What ql-tipc asks of the bootloader it runs in (trusty/sysdeps.h), for LK.
 *
 * ql-tipc is used from the boot thread only, before the kernel starts; the lock still keeps
 * two callers apart. Pages for the FF-A RX/TX buffers and the IPC buffer come from the heap,
 * page aligned.
 *
 * trusty_encode_page_info() is here and not ql-tipc's arch/arm/trusty_mem.c: that one fills
 * only the old SMC interface's descriptor, not the physical address and FF-A attributes the
 * FF-A transport uses.
 */
#include <arch/ops.h>
#include <kernel/mutex.h>
#include <kernel/thread.h>
#include <kernel/vm.h>
#include <lk/debug.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <trusty/arm_ffa.h>
#include <trusty/sysdeps.h>

#define QL_PAGE_SIZE 4096

static mutex_t ql_lock = MUTEX_INITIAL_VALUE(ql_lock);

void trusty_lock(struct trusty_dev *dev) {
    mutex_acquire(&ql_lock);
}

void trusty_unlock(struct trusty_dev *dev) {
    mutex_release(&ql_lock);
}

unsigned long trusty_get_cpu_num(void) {
    return arch_curr_cpu_num();
}

void trusty_local_irq_disable(unsigned long *state) {
    *state = arch_ints_disabled();
    arch_disable_ints();
}

void trusty_local_irq_restore(unsigned long *state) {
    if (!*state) {
        arch_enable_ints();
    }
}

/*
 * Trusty has nothing to run for us right now (it waits for one of its own events, such as a
 * timer of the secure world). Give it a moment; the caller then asks again.
 */
void trusty_idle(struct trusty_dev *dev, bool event_poll) {
    thread_sleep(1);
}

void trusty_abort(void) {
    panic("ql-tipc: abort\n");
}

void trusty_printf(const char *format, ...) {
    va_list ap;

    va_start(ap, format);
    vprintf(format, ap);
    va_end(ap);
}

void *trusty_memcpy(void *dest, const void *src, size_t n) {
    return memcpy(dest, src, n);
}

void *trusty_memset(void *dest, const int c, size_t n) {
    return memset(dest, c, n);
}

char *trusty_strcpy(char *dest, const char *src) {
    return strcpy(dest, src);
}

size_t trusty_strlen(const char *str) {
    return strlen(str);
}

int trusty_strcmp(const char *str1, const char *str2) {
    return strcmp(str1, str2);
}

void *trusty_calloc(size_t n, size_t size) {
    return calloc(n, size);
}

void trusty_free(void *addr) {
    free(addr);
}

void *trusty_alloc_pages(unsigned count) {
    void *p = memalign(QL_PAGE_SIZE, (size_t)count * QL_PAGE_SIZE);

    if (p) {
        memset(p, 0, (size_t)count * QL_PAGE_SIZE);
    }
    return p;
}

void trusty_free_pages(void *vaddr, unsigned count) {
    free(vaddr);
}

/*
 * LK maps all of its memory as normal, write-back cacheable, inner shareable memory: share it
 * that way, read-write, instruction access left to the receiver (FF-A wants "not specified"
 * from the sender of a share). The old interface's value is the same in the page table
 * entry encoding ql-tipc's arch code uses (MAIR 0xff, inner shareable).
 */
int trusty_encode_page_info(struct ns_mem_page_info *inf, void *va) {
    const paddr_t pa = vaddr_to_paddr(va);

    if (!pa || (pa & (QL_PAGE_SIZE - 1))) {
        return -1;
    }
    inf->paddr = pa;
    inf->attr = pa | (0xffULL << 48) | (0x3ULL << 8);
    inf->ffa_mem_attr = FFA_MEM_ATTR_NORMAL_MEMORY_CACHED_WB | FFA_MEM_ATTR_INNER_SHAREABLE;
    inf->ffa_mem_perm = FFA_MEM_PERM_RW;
    return 0;
}

/* used by ql-tipc's RPMB proxy and AVB client, which are not built here */
bool trusty_has_possible_data_checkpoint(void) {
    return false;
}

int trusty_current_boot_slot(void) {
    return 0;
}
