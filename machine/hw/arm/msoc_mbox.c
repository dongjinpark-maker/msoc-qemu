/*
 * msoc-mailbox: mailbox block between the AP and a sub-system (see include/hw/arm/msoc.h).
 *
 * Register layout and behaviour as the SoC's kernel drivers use it (Galaxy S26 kernel source:
 * drivers/staging/nanohub/ipc_hw.h and ipc_hw.c, soc/samsung/exynos/esca/esca_ipc_hw.h): a
 * write to INTGRn sets pending bits of group n, a write to INTCRn clears them, INTMRn masks,
 * INTMSRn is what is pending and not masked. The shared registers start at 0x100 in that
 * source and at 0x80 in older SoCs (property "issr-offset").
 *
 * Both sides call into this device with the big QEMU lock held, so a register access of one
 * side is atomic for the other.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/arm/msoc.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"

#define MBOX_MCUCTL     0x00
#define MBOX_INTGR0     0x08
#define MBOX_INTCR0     0x0c
#define MBOX_INTMR0     0x10
#define MBOX_INTSR0     0x14
#define MBOX_INTMSR0    0x18
#define MBOX_INTGR1     0x1c
#define MBOX_INTCR1     0x20
#define MBOX_INTMR1     0x24
#define MBOX_INTSR1     0x28
#define MBOX_INTMSR1    0x2c

static void msoc_mailbox_update(MsocMailboxState *s)
{
    for (int g = 0; g < 2; g++) {
        qemu_set_irq(s->irq[g], (s->intsr[g] & ~s->intmr[g]) != 0);
    }
}

static uint64_t msoc_mailbox_read(void *opaque, hwaddr offset, unsigned size)
{
    MsocMailboxState *s = opaque;

    switch (offset) {
    case MBOX_MCUCTL:
        return s->mcuctl;
    case MBOX_INTGR0:
    case MBOX_INTCR0:
    case MBOX_INTGR1:
    case MBOX_INTCR1:
        return 0;
    case MBOX_INTMR0:
        return s->intmr[0];
    case MBOX_INTSR0:
        return s->intsr[0];
    case MBOX_INTMSR0:
        return s->intsr[0] & ~s->intmr[0];
    case MBOX_INTMR1:
        return s->intmr[1];
    case MBOX_INTSR1:
        return s->intsr[1];
    case MBOX_INTMSR1:
        return s->intsr[1] & ~s->intmr[1];
    default:
        if (offset >= s->issr_offset && offset < s->issr_offset + 4 * s->num_issr) {
            return s->issr[(offset - s->issr_offset) / 4];
        }
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-mailbox: read of offset 0x%" HWADDR_PRIx "\n",
                      offset);
        return 0;
    }
}

static void msoc_mailbox_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    MsocMailboxState *s = opaque;

    switch (offset) {
    case MBOX_MCUCTL:
        s->mcuctl = value;
        break;
    case MBOX_INTGR0:
        s->intsr[0] |= value;
        break;
    case MBOX_INTCR0:
        s->intsr[0] &= ~value;
        break;
    case MBOX_INTMR0:
        s->intmr[0] = value;
        break;
    case MBOX_INTGR1:
        s->intsr[1] |= value;
        break;
    case MBOX_INTCR1:
        s->intsr[1] &= ~value;
        break;
    case MBOX_INTMR1:
        s->intmr[1] = value;
        break;
    case MBOX_INTSR0:
    case MBOX_INTMSR0:
    case MBOX_INTSR1:
    case MBOX_INTMSR1:
        /* read only */
        break;
    default:
        if (offset >= s->issr_offset && offset < s->issr_offset + 4 * s->num_issr) {
            s->issr[(offset - s->issr_offset) / 4] = value;
            return;
        }
        qemu_log_mask(LOG_GUEST_ERROR, "msoc-mailbox: write to offset 0x%" HWADDR_PRIx "\n",
                      offset);
        return;
    }
    msoc_mailbox_update(s);
}

static const MemoryRegionOps msoc_mailbox_ops = {
    .read = msoc_mailbox_read,
    .write = msoc_mailbox_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void msoc_mailbox_reset_hold(Object *obj, ResetType type)
{
    MsocMailboxState *s = MSOC_MAILBOX(obj);

    s->mcuctl = 0;
    memset(s->intsr, 0, sizeof(s->intsr));
    memset(s->intmr, 0, sizeof(s->intmr));
    memset(s->issr, 0, sizeof(s->issr));
    msoc_mailbox_update(s);
}

static void msoc_mailbox_realize(DeviceState *dev, Error **errp)
{
    MsocMailboxState *s = MSOC_MAILBOX(dev);

    if (s->num_issr > MSOC_MAILBOX_MAX_ISSR ||
        s->issr_offset < 0x30 || (s->issr_offset & 3) ||
        s->issr_offset + 4 * s->num_issr > MSOC_MAILBOX_SIZE) {
        error_setg(errp, "msoc-mailbox: shared registers do not fit (offset 0x%x, %u)",
                   s->issr_offset, s->num_issr);
        return;
    }
}

static void msoc_mailbox_init(Object *obj)
{
    MsocMailboxState *s = MSOC_MAILBOX(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &msoc_mailbox_ops, s, "msoc-mailbox",
                          MSOC_MAILBOX_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq[0]);
    sysbus_init_irq(sbd, &s->irq[1]);
}

static const VMStateDescription vmstate_msoc_mailbox = {
    .name = "msoc-mailbox",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mcuctl, MsocMailboxState),
        VMSTATE_UINT32_ARRAY(intsr, MsocMailboxState, 2),
        VMSTATE_UINT32_ARRAY(intmr, MsocMailboxState, 2),
        VMSTATE_UINT32_ARRAY(issr, MsocMailboxState, MSOC_MAILBOX_MAX_ISSR),
        VMSTATE_END_OF_LIST()
    }
};

static const Property msoc_mailbox_properties[] = {
    DEFINE_PROP_UINT32("issr-offset", MsocMailboxState, issr_offset, 0x100),
    DEFINE_PROP_UINT32("num-issr", MsocMailboxState, num_issr, MSOC_MAILBOX_MAX_ISSR),
};

static void msoc_mailbox_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = msoc_mailbox_realize;
    dc->vmsd = &vmstate_msoc_mailbox;
    rc->phases.hold = msoc_mailbox_reset_hold;
    device_class_set_props(dc, msoc_mailbox_properties);
}

static const TypeInfo msoc_mailbox_types[] = {
    {
        .name          = TYPE_MSOC_MAILBOX,
        .parent        = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MsocMailboxState),
        .instance_init = msoc_mailbox_init,
        .class_init    = msoc_mailbox_class_init,
    },
};

DEFINE_TYPES(msoc_mailbox_types)
