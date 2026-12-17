/*
 * rtrace: QEMU TCG plugin that records the exception level transitions of all vCPUs while a
 * guest program asks for it, for scripts/rtrace/analyze.py.
 *
 * The guest switches recording on and off with an otherwise unused hint instruction, HINT #122
 * (0xd5032f5f, a NOP on the CPU), and x0 = command, x1 = argument:
 *   x0 = 1  start (x1: run number)        x0 = 2  stop, the records go to <out>.<run>.bin
 *   x0 = 3  mark (x1: a number of the program's choosing)
 * While recording, each of these is one record with the time, the vCPU and its context
 * registers (PSTATE, SCR_EL3, TTBR0/1_EL1, VTTBR_EL2, VSTTBR_EL2, TPIDR_EL0, SP_EL0):
 *   SVC, HVC, SMC   before the instruction runs, in the caller's context: its address, x0 - x8,
 *                   x29, x30, sp. The address is the PC register, which in a callback holds the
 *                   start of the translation block, plus the instruction's offset in the block:
 *                   blocks are PC-relative and run at every address of the same code (a library
 *                   of many processes), so the address seen at translation is not the one now.
 *                   and the return addresses of up to RT_FRAMES frames of its frame pointer chain
 *   ERET            before it runs: ELR and SPSR of the current exception level
 *   exception, interrupt   after the entry (QEMU's discontinuity callback): from and to PC, the
 *                   ESR of the exception level that took it
 * Instructions are instrumented when QEMU translates them; the callbacks are conditional on a
 * per-vCPU flag, so a QEMU that is not recording runs them as a compare and a branch.
 *
 * Build: scripts/rtrace/build.sh. Load: QEMU_PLUGIN in scripts/qemu-wrap/config.sh.
 * Arguments: out=<path prefix> (default /tmp/rtrace), max=<records per vCPU> (default 200000),
 *            comm=<offset of comm in the Linux task_struct> (optional: then each record of the
 *            host's EL1 also has the name of the current task: from SP_EL0, which holds it in
 *            the kernel, or, at the kernel's entry and exit where SP_EL0 is still the user's,
 *            from the per-CPU __entry_task),
 *            entry_task=<address of __entry_task minus that of vectors> (with comm: the per-CPU
 *            variable is at VBAR_EL1 + this + TPIDR_EL1; the same for every boot of one kernel).
 */
#include <glib.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <qemu-plugin.h>

QEMU_PLUGIN_EXPORT int qemu_plugin_version = QEMU_PLUGIN_VERSION;

#define RT_MAGIC 0x31544352u  /* "RCT1" */
#define RT_FRAMES 12
#define RT_MAX_VCPUS 32
#define HINT_122 0xd5032f5fu

enum { EV_SVC = 1, EV_HVC, EV_SMC, EV_ERET, EV_EXC, EV_IRQ, EV_MARK, EV_HOSTCALL };

/* one record; written as it is (little endian), analyze.py reads the same layout */
struct ev {
    uint64_t t_ns;
    uint32_t vcpu, type;
    uint64_t pc;         /* instruction, or from_pc of a discontinuity */
    uint64_t to;         /* ERET: ELR; discontinuity: to_pc; mark: x1 */
    uint64_t pstate, scr, esr, spsr;
    uint64_t ttbr0, ttbr1, vttbr, vsttbr, tpidr, sp_el0;
    uint64_t x[9], fp, lr, sp;
    uint32_t insn, nframes;
    uint64_t frames[RT_FRAMES];
    char comm[16];
};

enum reg_id {
    R_X0, R_X1, R_X2, R_X3, R_X4, R_X5, R_X6, R_X7, R_X8, R_X29, R_X30, R_SP, R_PC, R_CPSR,
    R_SCR3, R_TTBR0, R_TTBR1, R_VTTBR, R_VSTTBR, R_TPIDR0, R_SPEL0,
    R_ELR1, R_ELR2, R_ELR3, R_SPSR1, R_SPSR2, R_SPSR3, R_ESR1, R_ESR2, R_ESR3,
    R_VBAR1, R_TPIDR1, R_COUNT
};
static const char *reg_names[R_COUNT] = {
    "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x29", "x30", "sp", "pc", "cpsr",
    "SCR_EL3", "TTBR0_EL1", "TTBR1_EL1", "VTTBR_EL2", "VSTTBR_EL2", "TPIDR_EL0", "SP_EL0",
    "ELR_EL1", "ELR_EL2", "ELR_EL3", "SPSR_EL1", "SPSR_EL2", "SPSR_EL3",
    "ESR_EL1", "ESR_EL2", "ESR_EL3", "VBAR_EL1", "TPIDR_EL1",
};

struct vcpu_state {
    struct qemu_plugin_register *reg[R_COUNT];
    uint64_t task;       /* the last task whose name was read, and its name */
    char task_comm[16];
    GByteArray *buf;
    struct ev *ev;
    uint64_t n;          /* records in ev */
    uint64_t dropped;
};

static struct vcpu_state vcpus[RT_MAX_VCPUS];
static struct qemu_plugin_scoreboard *armed_sb;
static qemu_plugin_u64 armed;
static volatile int recording;
static uint64_t max_per_vcpu = 200000;
static char out_prefix[512] = "/tmp/rtrace";
static long comm_off = -1;
static long entry_task_off = -1;
static uint64_t run_id;
static GMutex out_lock;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static uint64_t rd(struct vcpu_state *s, enum reg_id r)
{
    uint64_t v = 0;
    if (!s->reg[r]) {
        return 0;
    }
    g_byte_array_set_size(s->buf, 0);
    if (qemu_plugin_read_register(s->reg[r], s->buf) && s->buf->len) {
        memcpy(&v, s->buf->data, s->buf->len < 8 ? s->buf->len : 8);
    }
    return v;
}

static bool rd_mem(struct vcpu_state *s, uint64_t va, void *dst, size_t len)
{
    g_byte_array_set_size(s->buf, 0);
    if (!qemu_plugin_read_memory_vaddr(va, s->buf, len) || s->buf->len < len) {
        return false;
    }
    memcpy(dst, s->buf->data, len);
    return true;
}

static struct ev *new_ev(unsigned int vcpu, uint32_t type)
{
    struct vcpu_state *s = &vcpus[vcpu];
    struct ev *e;

    if (vcpu >= RT_MAX_VCPUS || !s->ev) {
        return NULL;
    }
    if (s->n >= max_per_vcpu) {
        s->dropped++;
        return NULL;
    }
    e = &s->ev[s->n];
    memset(e, 0, sizeof(*e));
    e->t_ns = now_ns();
    e->vcpu = vcpu;
    e->type = type;
    e->pstate = rd(s, R_CPSR);
    e->scr = rd(s, R_SCR3);
    e->ttbr0 = rd(s, R_TTBR0);
    e->ttbr1 = rd(s, R_TTBR1);
    e->vttbr = rd(s, R_VTTBR);
    e->vsttbr = rd(s, R_VSTTBR);
    e->tpidr = rd(s, R_TPIDR0);
    e->sp_el0 = rd(s, R_SPEL0);
    /* the current task's name, for EL1 of the normal world (Linux keeps current in SP_EL0) */
    if (comm_off >= 0 && ((e->pstate >> 2) & 3) == 1 && (e->scr & 1) && !(e->vttbr >> 48)) {
        uint64_t task = e->sp_el0;
        if ((task >> 48) != 0xffff && entry_task_off >= 0) {
            uint64_t pcpu = rd(s, R_VBAR1) + entry_task_off + rd(s, R_TPIDR1);
            if (!rd_mem(s, pcpu, &task, sizeof(task))) {
                task = 0;
            }
        }
        if ((task >> 48) == 0xffff) {
            /* one read per task switch: reading guest memory is a page table walk */
            if (task != s->task) {
                memset(s->task_comm, 0, sizeof(s->task_comm));
                rd_mem(s, task + comm_off, s->task_comm, sizeof(s->task_comm) - 1);
                s->task = task;
            }
            memcpy(e->comm, s->task_comm, sizeof(e->comm));
        }
    }
    return e;
}

static void commit(unsigned int vcpu)
{
    __atomic_store_n(&vcpus[vcpu].n, vcpus[vcpu].n + 1, __ATOMIC_RELEASE);
}

static void write_run(uint64_t id)
{
    char path[600];
    FILE *f;
    uint32_t hdr[4] = { RT_MAGIC, sizeof(struct ev), qemu_plugin_num_vcpus(), RT_FRAMES };

    snprintf(path, sizeof(path), "%s.%" PRIu64 ".bin", out_prefix, id);
    f = fopen(path, "wb");
    if (!f) {
        return;
    }
    fwrite(hdr, sizeof(hdr), 1, f);
    for (int i = 0; i < RT_MAX_VCPUS; i++) {
        uint64_t n = __atomic_load_n(&vcpus[i].n, __ATOMIC_ACQUIRE);
        if (vcpus[i].ev && n) {
            fwrite(vcpus[i].ev, sizeof(struct ev), n, f);
        }
    }
    fclose(f);
    {
        char msg[700];
        uint64_t total = 0, dropped = 0;
        for (int i = 0; i < RT_MAX_VCPUS; i++) {
            total += vcpus[i].n;
            dropped += vcpus[i].dropped;
        }
        snprintf(msg, sizeof(msg), "rtrace: run %" PRIu64 ": %" PRIu64 " records, %" PRIu64
                 " dropped -> %s\n", id, total, dropped, path);
        qemu_plugin_outs(msg);
    }
}

static void set_armed(int on)
{
    for (int i = 0; i < qemu_plugin_num_vcpus() && i < RT_MAX_VCPUS; i++) {
        qemu_plugin_u64_set(armed, i, on);
    }
    __atomic_store_n(&recording, on, __ATOMIC_SEQ_CST);
}

/* HINT #122: start, stop, mark */
static void on_mark(unsigned int vcpu, void *udata)
{
    struct vcpu_state *s = &vcpus[vcpu];
    uint64_t cmd = rd(s, R_X0), arg = rd(s, R_X1);
    struct ev *e;

    if (cmd == 1) {
        g_mutex_lock(&out_lock);
        if (!recording) {
            for (int i = 0; i < RT_MAX_VCPUS; i++) {
                vcpus[i].n = 0;
                vcpus[i].dropped = 0;
            }
            run_id = arg;
            set_armed(1);
        }
        g_mutex_unlock(&out_lock);
    }
    if (!recording) {
        return;
    }
    e = new_ev(vcpu, EV_MARK);
    if (e) {
        e->pc = rd(s, R_PC) + (uintptr_t)udata;
        e->to = arg;
        e->x[0] = cmd;
        commit(vcpu);
    }
    if (cmd == 2) {
        g_mutex_lock(&out_lock);
        if (recording) {
            set_armed(0);
            write_run(run_id);
        }
        g_mutex_unlock(&out_lock);
    }
}

/* SVC, HVC, SMC: the caller's registers and frame chain */
static void on_call(unsigned int vcpu, void *udata)
{
    struct vcpu_state *s = &vcpus[vcpu];
    uint64_t off = (uintptr_t)udata;  /* offset in the block, the kind in bits 1:0 */
    struct ev *e;
    uint64_t fp;

    if (!recording) {
        return;
    }
    e = new_ev(vcpu, EV_SVC + (off & 3) - 1);
    if (!e) {
        return;
    }
    e->insn = off & 3;
    e->pc = rd(s, R_PC) + (off & ~3ull);
    for (int i = 0; i < 9; i++) {
        e->x[i] = rd(s, R_X0 + i);
    }
    e->fp = fp = rd(s, R_X29);
    e->lr = rd(s, R_X30);
    e->sp = rd(s, R_SP);
    for (uint32_t i = 0; i < RT_FRAMES; i++) {
        uint64_t rec[2];
        if (!fp || (fp & 7) || !rd_mem(s, fp, rec, sizeof(rec))) {
            break;
        }
        e->frames[i] = rec[1];
        e->nframes = i + 1;
        if (rec[0] <= fp || rec[0] - fp > (1u << 20)) {
            break;
        }
        fp = rec[0];
    }
    commit(vcpu);
}

static void on_eret(unsigned int vcpu, void *udata)
{
    struct vcpu_state *s = &vcpus[vcpu];
    struct ev *e;
    int el;

    if (!recording) {
        return;
    }
    e = new_ev(vcpu, EV_ERET);
    if (!e) {
        return;
    }
    e->pc = rd(s, R_PC) + (uintptr_t)udata;
    el = (e->pstate >> 2) & 3;
    e->to = rd(s, el == 3 ? R_ELR3 : el == 2 ? R_ELR2 : R_ELR1);
    e->spsr = rd(s, el == 3 ? R_SPSR3 : el == 2 ? R_SPSR2 : R_SPSR1);
    e->x[0] = rd(s, R_X0);
    e->x[1] = rd(s, R_X1);
    commit(vcpu);
}

static void on_discon(unsigned int vcpu, enum qemu_plugin_discon_type type,
                      uint64_t from_pc, uint64_t to_pc, void *udata)
{
    struct vcpu_state *s = &vcpus[vcpu];
    struct ev *e;
    int el;

    if (!recording) {
        return;
    }
    e = new_ev(vcpu, type == QEMU_PLUGIN_DISCON_INTERRUPT ? EV_IRQ :
                     type == QEMU_PLUGIN_DISCON_HOSTCALL ? EV_HOSTCALL : EV_EXC);
    if (!e) {
        return;
    }
    e->pc = from_pc;
    e->to = to_pc;
    el = (e->pstate >> 2) & 3;
    e->esr = rd(s, el == 3 ? R_ESR3 : el == 2 ? R_ESR2 : R_ESR1);
    e->x[0] = rd(s, R_X0);
    commit(vcpu);
}

static void on_tb_trans(struct qemu_plugin_tb *tb, void *udata)
{
    size_t n = qemu_plugin_tb_n_insns(tb);

    for (size_t i = 0; i < n; i++) {
        struct qemu_plugin_insn *insn = qemu_plugin_tb_get_insn(tb, i);
        /* offset in the block: the block runs at other addresses too (see on_call) */
        uint64_t va = qemu_plugin_insn_vaddr(insn) - qemu_plugin_tb_vaddr(tb);
        uint32_t w = 0;

        if (qemu_plugin_insn_data(insn, &w, sizeof(w)) != sizeof(w)) {
            continue;
        }
        if (w == HINT_122) {
            qemu_plugin_register_vcpu_insn_exec_cb(insn, on_mark, QEMU_PLUGIN_CB_R_REGS,
                                                   (void *)(uintptr_t)va);
        } else if ((w & 0xffe0001cu) == 0xd4000000u && (w & 3) != 0) {
            /* SVC (..01), HVC (..10), SMC (..11) */
            qemu_plugin_register_vcpu_insn_exec_cond_cb(insn, on_call, QEMU_PLUGIN_CB_R_REGS,
                                                        QEMU_PLUGIN_COND_NE, armed, 0,
                                                        (void *)(uintptr_t)(va | (w & 3)));
        } else if (w == 0xd69f03e0u || w == 0xd69f0bffu || w == 0xd69f0fffu) {
            /* ERET, ERETAA, ERETAB */
            qemu_plugin_register_vcpu_insn_exec_cond_cb(insn, on_eret, QEMU_PLUGIN_CB_R_REGS,
                                                        QEMU_PLUGIN_COND_NE, armed, 0,
                                                        (void *)(uintptr_t)va);
        }
    }
}

static void on_vcpu_init(unsigned int vcpu, void *udata)
{
    struct vcpu_state *s;
    GArray *regs;

    if (vcpu >= RT_MAX_VCPUS) {
        return;
    }
    s = &vcpus[vcpu];
    s->buf = g_byte_array_new();
    s->ev = g_try_malloc0(sizeof(struct ev) * max_per_vcpu);
    regs = qemu_plugin_get_registers();
    for (guint i = 0; i < regs->len; i++) {
        qemu_plugin_reg_descriptor *d = &g_array_index(regs, qemu_plugin_reg_descriptor, i);
        for (int r = 0; r < R_COUNT; r++) {
            if (!s->reg[r] && !g_ascii_strcasecmp(d->name, reg_names[r])) {
                s->reg[r] = d->handle;
            }
        }
    }
    g_array_free(regs, true);
    if (vcpu == 0) {
        GString *msg = g_string_new("rtrace: registers not found:");
        for (int r = 0; r < R_COUNT; r++) {
            if (!s->reg[r]) {
                g_string_append_printf(msg, " %s", reg_names[r]);
            }
        }
        g_string_append_printf(msg, "; %" PRIu64 " records of %zu bytes per vCPU\n",
                               max_per_vcpu, sizeof(struct ev));
        qemu_plugin_outs(msg->str);
        g_string_free(msg, true);
    }
}

QEMU_PLUGIN_EXPORT int qemu_plugin_install(qemu_plugin_id_t id, const qemu_info_t *info,
                                           int argc, char **argv)
{
    for (int i = 0; i < argc; i++) {
        if (g_str_has_prefix(argv[i], "out=")) {
            g_strlcpy(out_prefix, argv[i] + 4, sizeof(out_prefix));
        } else if (g_str_has_prefix(argv[i], "max=")) {
            max_per_vcpu = g_ascii_strtoull(argv[i] + 4, NULL, 0);
        } else if (g_str_has_prefix(argv[i], "entry_task=")) {
            entry_task_off = strtol(argv[i] + 11, NULL, 0);
        } else if (g_str_has_prefix(argv[i], "comm=")) {
            comm_off = strtol(argv[i] + 5, NULL, 0);
        } else {
            fprintf(stderr, "rtrace: unknown argument %s\n", argv[i]);
            return -1;
        }
    }
    g_mutex_init(&out_lock);
    armed_sb = qemu_plugin_scoreboard_new(sizeof(uint64_t));
    armed = qemu_plugin_scoreboard_u64(armed_sb);
    qemu_plugin_register_vcpu_init_cb(id, on_vcpu_init, NULL);
    qemu_plugin_register_vcpu_tb_trans_cb(id, on_tb_trans, NULL);
    qemu_plugin_register_vcpu_discon_cb(id, QEMU_PLUGIN_DISCON_ALL, on_discon, NULL);
    return 0;
}
