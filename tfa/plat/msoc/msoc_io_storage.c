/*
 * Image sources of the msoc boot chain: fixed slots of the boot storage. Replaces
 * plat/qemu/common/qemu_io_storage.c, which takes the images from a FIP. Layout:
 * include/msoc_boot0.h.
 *
 * The boot storage is the flash at MSOC_BOOT0_BASE, read through the memory-mapped I/O
 * driver, or the boot unit of the UFS device (msoc_ufs.c). The PMU shows which one the
 * machine boots from, as the operating mode pins do on silicon. The firmware is the same.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>

#include <platform_def.h>

#include <arch_helpers.h>
#include <common/debug.h>
#include <drivers/io/io_driver.h>
#include <drivers/io/io_memmap.h>
#include <common/desc_image_load.h>
#include <drivers/io/io_storage.h>
#include <lib/mmio.h>
#include <plat/common/platform.h>

#include <msoc_boot0.h>
#include <msoc_ufs.h>
#include "qemu_private.h"

static uintptr_t boot_dev_handle;

/* offset: the address of the slot in the flash; the UFS driver below takes the base off */
#define SLOT_SPEC(name)	{ .offset = MSOC_SLOT_ADDR(name), .length = MSOC_SLOT_SIZE(name) }

static const struct {
	unsigned int image_id;
	const char *name;
	io_block_spec_t spec;
} slots[] = {
	{ BL2_IMAGE_ID,  "epbl",       SLOT_SPEC(EPBL) },	/* TF-A's BL2 is EPBL here */
	{ BL31_IMAGE_ID, "el3_mon",    SLOT_SPEC(EL3_MON) },
#if defined(SPD_spmd)
	/* SPMC at S-EL2 as BL32; the secure OS is its (first) secure partition */
	{ BL32_IMAGE_ID,    "spmc",          SLOT_SPEC(SPMC) },
	{ TOS_FW_CONFIG_ID, "tos_fw_config", SLOT_SPEC(TOS_FW_CONFIG) },
	{ TB_FW_CONFIG_ID,  "tb_fw_config",  SLOT_SPEC(TB_FW_CONFIG) },
	{ SP_PKG1_ID,       "tzsw",          SLOT_SPEC(TZSW) },
#else
	{ BL32_IMAGE_ID, "tzsw",       SLOT_SPEC(TZSW) },
#endif
	{ BL33_IMAGE_ID, "bootloader", SLOT_SPEC(BOOTLOADER) },
};

/*
 * The two stages TF-A has no image id for: BL1, which the boot ROM loads in front of EPBL
 * (stage_stub.S), and BL2, which EPBL loads and runs at non-secure EL1 (bl2_dummy.S). Their
 * slots are read as a whole, with the I/O driver the other images use.
 */
struct small_stage {
	const char *name;
	io_block_spec_t spec;
	uintptr_t load_addr;
};

static int load_small_stage(const struct small_stage *stage, const char **name,
			    uintptr_t *base, size_t *size)
{
	uintptr_t handle;
	size_t length = stage->spec.length;
	size_t done = 0U;
	int result;

	*name = stage->name;
	*base = stage->load_addr;
	*size = length;

	result = io_dev_init(boot_dev_handle, (uintptr_t)NULL);
	if (result != 0) {
		return result;
	}
	result = io_open(boot_dev_handle, (uintptr_t)&stage->spec, &handle);
	if (result != 0) {
		return result;
	}
	result = io_read(handle, stage->load_addr, length, &done);
	(void)io_close(handle);
	if ((result != 0) || (done != length)) {
		return -EIO;
	}
	/* the stage runs with the MMU and the caches off */
	flush_dcache_range(stage->load_addr, length);
	return 0;
}

#if defined(IMAGE_BL1)
static const struct small_stage bl1_stage = { "fwbl1", SLOT_SPEC(FWBL1), MSOC_FWBL1_BASE };

CASSERT(MSOC_FWBL1_BASE >= TOS_FW_CONFIG_LIMIT, assert_fwbl1_behind_the_config_pages);
CASSERT(MSOC_FWBL1_BASE + MSOC_SLOT_SIZE(FWBL1) <= BL2_BASE, assert_fwbl1_below_epbl);

/* Boot ROM: read the fwbl1 slot to BL1's load address; name, base and size are returned. */
int msoc_load_bl1_stage(const char **name, uintptr_t *base, size_t *size)
{
	return load_small_stage(&bl1_stage, name, base, size);
}
#endif /* IMAGE_BL1 */

#if defined(IMAGE_BL2)
static const struct small_stage bl2_stage = { "bl2", SLOT_SPEC(BL2), MSOC_BL2_BASE };

CASSERT(MSOC_BL2_BASE >= PLAT_QEMU_DT_BASE + PLAT_QEMU_DT_MAX_SIZE, assert_bl2_behind_the_device_tree);
CASSERT(MSOC_BL2_BASE + MSOC_SLOT_SIZE(BL2) <= NS_IMAGE_OFFSET, assert_bl2_below_the_bootloader);

/* EPBL: read the bl2 slot to BL2's load address in DRAM; name, base and size are returned. */
int msoc_load_bl2_stage(const char **name, uintptr_t *base, size_t *size)
{
	return load_small_stage(&bl2_stage, name, base, size);
}

/*
 * The firmware of the always-on sub-systems. A slot is read to the place in DRAM BL2 was
 * in (BL2 has returned by then) and checked there; EPBL copies the image to the sub-system's
 * SRAM afterwards (msoc_epbl.c).
 */
static const struct small_stage esca_stages[] = {
	{ "esca_phy0", SLOT_SPEC(ESCA_PHY0), MSOC_BL2_BASE },
	{ "esca_app",  SLOT_SPEC(ESCA_APP),  MSOC_BL2_BASE },
};

CASSERT(MSOC_BL2_BASE + MSOC_SLOT_SIZE(ESCA_PHY0) <= NS_IMAGE_OFFSET, assert_esca_phy0_below_the_bootloader);
CASSERT(MSOC_BL2_BASE + MSOC_SLOT_SIZE(ESCA_APP) <= NS_IMAGE_OFFSET, assert_esca_app_below_the_bootloader);
/* the two SRAMs lie between BL1 and EPBL in the internal RAM */
CASSERT(MSOC_APM0_SRAM_BASE >= MSOC_FWBL1_BASE + MSOC_SLOT_SIZE(FWBL1), assert_apm0_sram_behind_bl1);
CASSERT(MSOC_APM0_SRAM_BASE + MSOC_APM0_SRAM_SIZE <= MSOC_ASM_SRAM_BASE, assert_apm0_sram_below_asm_sram);
CASSERT(MSOC_ASM_SRAM_BASE + MSOC_ASM_SRAM_SIZE <= BL2_BASE, assert_asm_sram_below_epbl);

int msoc_load_esca_stage(unsigned int layer, const char **name, uintptr_t *base, size_t *size)
{
	if (layer >= ARRAY_SIZE(esca_stages)) {
		return -ENOENT;
	}
	return load_small_stage(&esca_stages[layer], name, base, size);
}
#endif /* IMAGE_BL2 */

#if defined(SPD_spmd) && SPMD_SPM_AT_SEL2
/*
 * EPBL (TF-A's BL2) found a secure partition in TB_FW_CONFIG (plat/qemu/common/qemu_bl2_setup.c). Its
 * package is the tzsw slot; there is room for one partition. The descriptor of the package
 * gets the load address and is no longer skipped.
 */
int qemu_io_register_sp_pkg(const char *name, const char *uuid, uintptr_t load_addr)
{
	static bool registered;
	bl_mem_params_node_t *mem_params = get_bl_mem_params_node(SP_PKG1_ID);

	if (registered || (mem_params == NULL)) {
		ERROR("Secure partition %s: no slot left in the boot storage\n", name);
		return -1;
	}
	registered = true;

	mem_params->image_info.image_base = load_addr;
	mem_params->image_info.image_max_size = MSOC_SLOT_SIZE(TZSW);
	mem_params->image_info.h.attr &= ~IMAGE_ATTRIB_SKIP_LOADING;
	return 0;
}
#endif

/*
 * I/O driver for the boot unit of the UFS device. One file is open at a time. The data goes
 * straight to the caller's buffer, so what is read starts and ends at a 4 KiB block; every
 * slot does (msoc_boot0.h).
 */
static struct {
	bool in_use;
	uint64_t offset;
	size_t length;
	size_t pos;
} ufs_file;

static io_type_t ufs_dev_type(void)
{
	return IO_TYPE_BLOCK;
}

static int ufs_open(io_dev_info_t *dev_info, const uintptr_t spec, io_entity_t *entity)
{
	const io_block_spec_t *slot = (const io_block_spec_t *)spec;

	if (ufs_file.in_use) {
		return -ENOMEM;
	}
	ufs_file.in_use = true;
	ufs_file.offset = slot->offset - MSOC_BOOT0_BASE;
	ufs_file.length = slot->length;
	ufs_file.pos = 0U;
	entity->info = (uintptr_t)&ufs_file;
	return 0;
}

static int ufs_len(io_entity_t *entity, size_t *length)
{
	*length = ufs_file.length;
	return 0;
}

static int ufs_read(io_entity_t *entity, uintptr_t buffer, size_t length, size_t *length_read)
{
	int result;

	if (length > ufs_file.length - ufs_file.pos) {
		return -EINVAL;
	}
	result = msoc_ufs_read_boot(ufs_file.offset + ufs_file.pos, buffer, length);
	if (result != 0) {
		return result;
	}
	ufs_file.pos += length;
	*length_read = length;
	return 0;
}

static int ufs_close(io_entity_t *entity)
{
	ufs_file.in_use = false;
	entity->info = 0U;
	return 0;
}

static int ufs_dev_close(io_dev_info_t *dev_info)
{
	return 0;
}

static const io_dev_funcs_t ufs_dev_funcs = {
	.type = ufs_dev_type,
	.open = ufs_open,
	.size = ufs_len,
	.read = ufs_read,
	.close = ufs_close,
	.dev_close = ufs_dev_close,
};

static const io_dev_info_t ufs_dev_info = { .funcs = &ufs_dev_funcs };

static int ufs_dev_open(const uintptr_t dev_spec, io_dev_info_t **dev_info)
{
	*dev_info = (io_dev_info_t *)&ufs_dev_info;
	return 0;
}

static const io_dev_connector_t ufs_dev_connector = { .dev_open = ufs_dev_open };

static bool boots_from_ufs(void)
{
	return mmio_read_32(MSOC_PMU_BASE + MSOC_PMU_OM_STAT) == MSOC_OM_STAT_UFS;
}

void plat_qemu_io_setup(void)
{
	const io_dev_connector_t *con = &ufs_dev_connector;
	int result;

	if (boots_from_ufs()) {
#if defined(IMAGE_BL1)
		result = msoc_ufs_init();
#else
		result = msoc_ufs_take_over();
#endif
		if (result == 0) {
			result = io_register_device(&ufs_dev_info);
		}
	} else {
		result = register_io_dev_memmap(&con);
	}
	if (result == 0) {
		result = io_dev_open(con, (uintptr_t)NULL, &boot_dev_handle);
	}
	if (result != 0) {
		ERROR("Boot storage: not usable (%d)\n", result);
		plat_error_handler(result);
	}
}

#if defined(IMAGE_BL2)
/*
 * EPBL has read everything and jumps to the EL3 monitor (TF-A calls this with the MMU off).
 * The bootloader and Android use the UFS controller next, in the non-secure world.
 */
void bl2_el3_plat_prepare_exit(void)
{
	if (boots_from_ufs()) {
		msoc_ufs_release();
	}
}
#endif

/* Name of the slot an image comes from, NULL if the image has none. */
const char *msoc_image_slot_name(unsigned int image_id)
{
	for (unsigned int i = 0U; i < ARRAY_SIZE(slots); i++) {
		if (slots[i].image_id == image_id) {
			return slots[i].name;
		}
	}
	return NULL;
}

int plat_get_image_source(unsigned int image_id, uintptr_t *dev_handle, uintptr_t *image_spec)
{
	for (unsigned int i = 0U; i < ARRAY_SIZE(slots); i++) {
		if (slots[i].image_id == image_id) {
			int result = io_dev_init(boot_dev_handle, (uintptr_t)NULL);

			if (result != 0) {
				return result;
			}
			*dev_handle = boot_dev_handle;
			*image_spec = (uintptr_t)&slots[i].spec;
			return 0;
		}
	}
	ERROR("No boot storage slot for image id %u\n", image_id);
	return -ENOENT;
}
