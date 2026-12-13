/*
 * Hooks that put the signature check between "image loaded" and "image used":
 * in TF-A's names BL1 checks BL2 and BL2 checks every image it loads; in the chain's names
 * the boot ROM checks BL1 and EPBL, and EPBL checks what it loads. A failed check ends the
 * boot (the callers of these hooks call plat_error_handler()).
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include <assert.h>
#include <errno.h>

#include <platform_def.h>

#include <common/bl_common.h>
#include <common/debug.h>
#include <common/desc_image_load.h>
#include <plat/common/platform.h>

#include <msoc_secure_boot.h>

const char *msoc_image_slot_name(unsigned int image_id);
int msoc_load_bl1_stage(const char **name, uintptr_t *base, size_t *size);

static int msoc_verify_image(unsigned int image_id, const image_info_t *info)
{
	const char *name = msoc_image_slot_name(image_id);

	if (name == NULL) {
		return 0;	/* not an image of the boot storage */
	}
	if (msoc_sb_verify_slot(name, info->image_base, info->image_size) != 0) {
		return -EAUTH;
	}
	return 0;
}

#if defined(IMAGE_BL1)
/*
 * BL1 comes before EPBL in the chain: the boot ROM loads and checks it first. BL1 only
 * jumps on (stage_stub.S), so the boot ROM loads EPBL as well: EPBL is what TF-A calls BL2,
 * and BL2_IMAGE_ID below means EPBL. The boot ROM then enters BL1 at EL3 (msoc_bl1_exit.S).
 */
int bl1_plat_handle_pre_image_load(unsigned int image_id)
{
	const char *name;
	uintptr_t base;
	size_t size;
	int result;

	if (image_id != BL2_IMAGE_ID) {
		return 0;
	}

	result = msoc_load_bl1_stage(&name, &base, &size);
	if (result != 0) {
		ERROR("SB: %s: cannot read the slot (%d)\n", name, result);
		return result;
	}
	if (msoc_sb_verify_slot(name, base, size) != 0) {
		return -EAUTH;
	}
	return 0;
}

/* Replaces the default (plat/common/plat_bl1_common.c); the BL2 arguments are set as there. */
int bl1_plat_handle_post_image_load(unsigned int image_id)
{
	meminfo_t *bl1_tzram_layout;
	image_desc_t *image_desc;

	if (image_id != BL2_IMAGE_ID) {
		return 0;
	}

	image_desc = bl1_plat_get_image_desc(BL2_IMAGE_ID);
	assert(image_desc != NULL);

	if (msoc_verify_image(image_id, &image_desc->image_info) != 0) {
		return -EAUTH;
	}

	bl1_tzram_layout = bl1_plat_sec_mem_layout();
	bl1_plat_calc_bl2_layout(bl1_tzram_layout, (meminfo_t *)bl1_tzram_layout->total_base);
	image_desc->ep_info.args.arg1 = (uintptr_t)bl1_tzram_layout->total_base;

	return 0;
}
#endif /* IMAGE_BL1 */

#if defined(IMAGE_BL2)
/*
 * plat/qemu/common/qemu_bl2_setup.c defines bl2_plat_handle_post_image_load(). The link
 * wraps it (--wrap, see platform.mk) so that the check runs first.
 */
int __real_bl2_plat_handle_post_image_load(unsigned int image_id);
int __wrap_bl2_plat_handle_post_image_load(unsigned int image_id);

int __wrap_bl2_plat_handle_post_image_load(unsigned int image_id)
{
	bl_mem_params_node_t *node = get_bl_mem_params_node(image_id);

	assert(node != NULL);

	if (msoc_verify_image(image_id, &node->image_info) != 0) {
		return -EAUTH;
	}
	return __real_bl2_plat_handle_post_image_load(image_id);
}
#endif /* IMAGE_BL2 */
