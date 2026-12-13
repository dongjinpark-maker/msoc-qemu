/* SPDX-License-Identifier: GPL-2.0-or-later
 * Demonstration only. Included in a private copy of hw/arm/msoc.c.
 * The harness obtains START_MASK from this example's elaborated RTL.
 * An access slot is one observed bus transaction, not a CPU or PLL cycle.
 */
typedef struct {
    MemoryRegion io;
    unsigned slot, clk_slot, mask;
    bool powered, running;
} BriefIsp;

static unsigned brief_status(BriefIsp *s)
{
    return s->powered ? ((s->slot >= 1) | ((s->slot >= s->clk_slot) << 1)) : 0;
}

static uint64_t brief_read(void *opaque, hwaddr addr, unsigned size)
{
    BriefIsp *s = opaque;
    uint32_t value = addr == 4 ? brief_status(s) : (addr == 12 ? s->running : 0);
    s->slot++;
    return value;
}

static void brief_write(void *opaque, hwaddr addr, uint64_t data, unsigned size)
{
    BriefIsp *s = opaque;
    if (addr == 0) {
        s->powered = data & 1;
        if (!s->powered) {
            s->running = false;
        }
    } else if (addr == 8 && (data & 1) && (brief_status(s) & s->mask) == s->mask) {
        s->running = true;
    }
    s->slot++;
}

static const MemoryRegionOps brief_ops = {
    .read = brief_read, .write = brief_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void brief_attach(MemoryRegion *sysmem, MachineState *owner)
{
    static BriefIsp isp;
    isp.mask = g_ascii_strtoull(g_getenv("DEMO_START_MASK"), NULL, 10);
    isp.clk_slot = g_ascii_strtoull(g_getenv("DEMO_CLOCK_SLOT"), NULL, 10);
    memory_region_init_io(&isp.io, OBJECT(owner), &brief_ops, &isp,
                          "briefing.isp", 0x1000);
    memory_region_add_subregion(sysmem, 0x10900000, &isp.io);
}
