/*
 * Boot storage layout of the msoc machine.
 *
 * The boot storage is a boot unit of the UFS device (A or B, 16 MiB each, both with this
 * layout from their first block on) or flash1 (16 MiB at 0x01000000), which stands in for
 * it; see msoc_io_storage.c. The images sit at fixed
 * offsets, counted in 512-byte blocks. The offsets are the ones of the public Exynos850
 * partition table (fwbl1, epbl, bl2, dram_train, bootloader, el3_mon); "tzsw" is added
 * here for the secure OS, which Exynos keeps in a GPT partition, and behind it the slots an
 * SPMC at S-EL2 needs. The place of dram_train, which this machine has no use for, holds the
 * firmware of the two always-on sub-systems (esca_phy0, esca_app).
 *
 * The Exynos chain is iROM -> BL1 -> EPBL -> BL2 (non-secure) -> EL3_Monitor -> LK. Here:
 *   iROM   TF-A BL1. Loads and checks the fwbl1 and epbl slots, enters BL1 at EL3.
 *   BL1    a 4 KiB block that only jumps to EPBL (stage_stub.S).
 *   EPBL   TF-A BL2 built to run at EL3 (msoc_epbl.c). Loads and checks the bl2 slot,
 *          runs BL2, then loads and checks the EL3 monitor, the secure world and LK and
 *          jumps to the EL3 monitor.
 *   BL2    a 4 KiB block at non-secure EL1, entered by ERET and left by SMC: the system
 *          initialisation stage, with nothing to initialise on this machine (bl2_dummy.S).
 *
 * A slot is loaded and verified as a whole: [image][zero padding][sign field]. See
 * msoc_secure_boot.h for the sign field.
 *
 * scripts/msoc_image.py reads the MSOC_SLOT_* lines of this file. Keep one definition per
 * line, with plain numbers.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#ifndef MSOC_BOOT0_H
#define MSOC_BOOT0_H

#define MSOC_BOOT0_BASE			0x01000000
#define MSOC_BOOT0_SIZE			0x01000000
#define MSOC_BOOT0_BLOCK_SIZE		512

/* first block and number of blocks of each slot; multiples of 8, UFS has 4 KiB blocks */
#define MSOC_SLOT_FWBL1_BLK		0x0000	/* BL1: a 4 KiB block that jumps to EPBL */
#define MSOC_SLOT_FWBL1_BLKS		0x0008	/* 4 KiB of the 12 KiB (0x18 blocks) Exynos850 has here */
#define MSOC_SLOT_EPBL_BLK		0x0018	/* EPBL: TF-A BL2 at EL3 */
#define MSOC_SLOT_EPBL_BLKS		0x0098	/* 76 KiB */
#define MSOC_SLOT_BL2_BLK		0x00b0	/* BL2: a 4 KiB block, the stage at non-secure EL1 */
#define MSOC_SLOT_BL2_BLKS		0x0008	/* 4 KiB of the 192 KiB (0x180 blocks) Exynos850 has here */
/* 0x02d0 .. 0x0438 is dram_train on the Exynos850; no DRAM training here */
#define MSOC_SLOT_ESCA_PHY0_BLK		0x02d0	/* ESCA firmware of APM0 (PHY layer) */
#define MSOC_SLOT_ESCA_PHY0_BLKS	0x0100	/* 128 KiB */
#define MSOC_SLOT_ESCA_APP_BLK		0x03d0	/* ESCA firmware of ASM (APP layer) */
#define MSOC_SLOT_ESCA_APP_BLKS		0x0048	/* 36 KiB */
#define MSOC_SLOT_BOOTLOADER_BLK	0x0438	/* LK (TF-A's BL33) */
#define MSOC_SLOT_BOOTLOADER_BLKS	0x1000
#define MSOC_SLOT_EL3_MON_BLK		0x1438	/* EL3_Monitor: TF-A BL31 */
#define MSOC_SLOT_EL3_MON_BLKS		0x02c0
#define MSOC_SLOT_TZSW_BLK		0x1838	/* secure OS: BL32, or the secure partition package */
#define MSOC_SLOT_TZSW_BLKS		0x6400	/* 12.5 MiB */
/* only with an SPMC at S-EL2 (Hafnium): the SPMC and the two configuration blobs */
#define MSOC_SLOT_SPMC_BLK		0x7c38	/* SPMC (then this is BL32) */
#define MSOC_SLOT_SPMC_BLKS		0x0380	/* 448 KiB */
#define MSOC_SLOT_TOS_FW_CONFIG_BLK	0x7fb8	/* SPMC manifest */
#define MSOC_SLOT_TOS_FW_CONFIG_BLKS	0x0008
#define MSOC_SLOT_TB_FW_CONFIG_BLK	0x7fc0	/* list of secure partitions for EPBL */
#define MSOC_SLOT_TB_FW_CONFIG_BLKS	0x0008

/*
 * Where the boot ROM puts BL1: internal RAM, behind the shared page and the two
 * configuration pages EPBL fills (0x02021000, 0x02022000), far below EPBL (BL2_BASE of
 * TF-A). scripts/tfa_build.sh links the block for this address.
 */
#define MSOC_FWBL1_BASE			0x02023000

/*
 * Where EPBL puts BL2: DRAM, behind the megabyte kept for the device tree. BL2 runs in the
 * non-secure world and the internal RAM of this machine is secure only.
 */
#define MSOC_BL2_BASE			0x80100000

/*
 * The always-on sub-systems whose firmware EPBL loads (machine/include/hw/arm/msoc.h): SRAM
 * of each in the internal RAM, where the firmware keeps struct esca_framework in it
 * (initdata-base of the Exynos 2600 device tree), and the run control of its first core in
 * PMU_ALIVE (bit 0 of CONFIGURATION releases the core, STATUS at +4 shows it running).
 */
#define MSOC_APM0_SRAM_BASE		0x0203b000
#define MSOC_APM0_SRAM_SIZE		0x00057000
#define MSOC_APM0_INITDATA		0xe300
#define MSOC_APM0_CPU0_CONFIGURATION	0x3500
#define MSOC_ASM_SRAM_BASE		0x02092000
#define MSOC_ASM_SRAM_SIZE		0x00008000
#define MSOC_ASM_INITDATA		0x7d00
#define MSOC_ASM_CPU0_CONFIGURATION	0x3580
#define MSOC_SUBSYS_CPU_STATUS		0x4
#define MSOC_SUBSYS_CPU_RUN		0x1

/* SMC function id with which BL2 gives control back to EPBL (SiP range, fast call, SMC64) */
#define MSOC_SMC_BL2_DONE		0xc2000001

#define MSOC_SLOT_ADDR(name)	(MSOC_BOOT0_BASE + MSOC_SLOT_##name##_BLK * MSOC_BOOT0_BLOCK_SIZE)
#define MSOC_SLOT_SIZE(name)	(MSOC_SLOT_##name##_BLKS * MSOC_BOOT0_BLOCK_SIZE)

#endif /* MSOC_BOOT0_H */
