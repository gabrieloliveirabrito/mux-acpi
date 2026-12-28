// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * MUXACPI - safe Linux kernel module for firmware GPU mode switching
 *
 * Target platform: Tongfang GM6PC5X / Daten Estelar (UniWill firmware).
 * See include/mux_protocol.h for the firmware variable layout.
 *
 * Design rules:
 *  - Fail-open: any error (no EFI, variable absent, unknown layout/value,
 *    write error, readback mismatch) only logs and lets the boot continue.
 *  - Only writes when the current value is known, the target is valid and the
 *    current value differs from the target.
 *  - Writes the complete variable back with its original attributes, checks
 *    the optional mirror if it exists, and verifies by reading it back.
 *  - Never requests a reboot unless *this load* successfully changed the
 *    variable.  On the next boot the value already matches, so it does not
 *    write or reboot again -> no reboot loop.
 *  - No raw ioremap()/MMIO access.  No writable proc/sysfs interface.
 *
 * This module runs after the Linux graphics drivers have started.  The BIOS
 * applies the stored mode at POST, so changing the variable only takes effect
 * after a reboot.  It cannot switch the MUX live.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/efi.h>
#include <linux/dmi.h>
#include <linux/errno.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/reboot.h>

#include "../include/mux_protocol.h"

#define MUX_PREFIX "muxacpi: "
#define MUX_MAX_VAR_DATA 512

MODULE_LICENSE("GPL");
MODULE_AUTHOR("MUXACPI");
MODULE_DESCRIPTION("Safe Tongfang/UniWill firmware GPU mode (MUX) switcher");
MODULE_IMPORT_NS("EFIVAR");

/* --------------------------------------------------------------------------
 * Module parameters
 * -------------------------------------------------------------------------- */

static char *mode = "MsHybrid";
module_param(mode, charp, 0444);
MODULE_PARM_DESC(mode,
	"Target mode: MsHybrid (default), dGPU or iGPU (aliases: dynamic/hybrid, "
	"discrete, integrated/uma)");

/*
 * Convenience aliases requested by the original interface.  If more than one
 * is set, or one conflicts with an explicit mode=, the module refuses to act.
 */
static bool param_mshybrid;
module_param_named(MsHybrid, param_mshybrid, bool, 0444);
MODULE_PARM_DESC(MsHybrid, "Select Dynamic/Hybrid mode (same as mode=MsHybrid)");

static bool param_dgpu;
module_param_named(dGPU, param_dgpu, bool, 0444);
MODULE_PARM_DESC(dGPU, "Select dGPU-only mode (same as mode=dGPU)");

static bool param_igpu;
module_param_named(iGPU, param_igpu, bool, 0444);
MODULE_PARM_DESC(iGPU, "Select iGPU-only mode (same as mode=iGPU)");

static bool apply;
module_param(apply, bool, 0444);
MODULE_PARM_DESC(apply,
	"Actually write the firmware variable when it differs (default: 0, "
	"read-only/dry-run)");

static bool auto_reboot;
module_param(auto_reboot, bool, 0444);
MODULE_PARM_DESC(auto_reboot,
	"If apply=1 changed the mode, request an orderly reboot (default: 0). "
	"Never requested when the mode already matches or a write failed");

static char *platform = "auto";
module_param(platform, charp, 0444);
MODULE_PARM_DESC(platform,
	"Firmware platform: auto (default) or tongfang_uniwill");

/* --------------------------------------------------------------------------
 * Platform description: Tongfang/UniWill NVRAM variables
 * -------------------------------------------------------------------------- */

static efi_guid_t uniwill_guid = {
	{ 0x5c, 0xf8, 0x33, 0x9f, 0xca, 0x13, 0xd1, 0x4f,
	  0x9c, 0x4a, 0x96, 0x21, 0x77, 0x22, 0xc5, 0x93 }
};
static efi_guid_t tpv_guid = {
	{ 0xd5, 0x83, 0x34, 0x1c, 0x7e, 0x1e, 0x50, 0x44,
	  0x98, 0x06, 0xde, 0xde, 0x00, 0x2c, 0x97, 0x4b }
};

static efi_char16_t uniwill_name[] = {
	'U', 'n', 'i', 'W', 'i', 'l', 'l', 'V', 'a', 'r', 'i', 'a', 'b', 'l', 'e', 0
};
static efi_char16_t tpv_name[] = {
	'T', 'p', 'v', 'S', 'e', 't', 'u', 'p', 0
};

struct mux_var_desc {
	const char *label;
	efi_char16_t *name;
	efi_guid_t *guid;
	u16 offset;
	unsigned long expected_len;
	bool optional;
};

static struct mux_var_desc uniwill_var = {
	.label = MUXACPI_UNIWILL_NAME,
	.name = uniwill_name,
	.guid = &uniwill_guid,
	.offset = MUXACPI_UNIWILL_OFFSET,
	.expected_len = MUXACPI_UNIWILL_LENGTH,
	.optional = false,
};

static struct mux_var_desc tpv_var = {
	.label = MUXACPI_TPV_NAME,
	.name = tpv_name,
	.guid = &tpv_guid,
	.offset = MUXACPI_TPV_OFFSET,
	.expected_len = MUXACPI_TPV_LENGTH,
	.optional = true,
};

struct mux_snapshot {
	const struct mux_var_desc *desc;
	bool present;
	u32 attr;
	unsigned long len;
	u8 *data;
};

/* --------------------------------------------------------------------------
 * Mode helpers
 * -------------------------------------------------------------------------- */

static const char *mode_name(u8 raw)
{
	switch (raw) {
	case MUXACPI_MODE_IGPU:
		return "iGPU";
	case MUXACPI_MODE_DGPU:
		return "dGPU";
	case MUXACPI_MODE_HYBRID:
		return "MsHybrid";
	default:
		return "unknown";
	}
}

static bool mode_valid(u8 raw)
{
	return raw == MUXACPI_MODE_IGPU ||
	       raw == MUXACPI_MODE_DGPU ||
	       raw == MUXACPI_MODE_HYBRID;
}

static int parse_mode(const char *name, u8 *out)
{
	if (!name || !*name)
		return -EINVAL;

	if (!strcasecmp(name, "MsHybrid") || !strcasecmp(name, "hybrid") ||
	    !strcasecmp(name, "dynamic"))
		*out = MUXACPI_MODE_HYBRID;
	else if (!strcasecmp(name, "dGPU") || !strcasecmp(name, "dgpu") ||
		 !strcasecmp(name, "MsDiscrete") || !strcasecmp(name, "discrete") ||
		 !strcasecmp(name, "dedicated"))
		*out = MUXACPI_MODE_DGPU;
	else if (!strcasecmp(name, "iGPU") || !strcasecmp(name, "igpu") ||
		 !strcasecmp(name, "MsIntegrated") ||
		 !strcasecmp(name, "integrated") || !strcasecmp(name, "uma"))
		*out = MUXACPI_MODE_IGPU;
	else
		return -EINVAL;

	return 0;
}

static int resolve_target(u8 *out)
{
	int aliases = (param_mshybrid ? 1 : 0) + (param_dgpu ? 1 : 0) +
		      (param_igpu ? 1 : 0);
	u8 parsed, alias_mode;
	int rc;

	rc = parse_mode(mode ? mode : "MsHybrid", &parsed);
	if (rc) {
		pr_err(MUX_PREFIX "invalid mode '%s' (use MsHybrid, dGPU or iGPU)\n",
		       mode ? mode : "(null)");
		return rc;
	}

	if (aliases > 1) {
		pr_err(MUX_PREFIX "multiple mode aliases set (MsHybrid/dGPU/iGPU); refusing\n");
		return -EINVAL;
	}
	if (aliases == 1) {
		alias_mode = param_mshybrid ? MUXACPI_MODE_HYBRID :
			     param_dgpu ? MUXACPI_MODE_DGPU : MUXACPI_MODE_IGPU;
		if (strcasecmp(mode ? mode : "MsHybrid", "MsHybrid") != 0 &&
		    alias_mode != parsed) {
			pr_err(MUX_PREFIX "mode='%s' conflicts with MsHybrid/dGPU/iGPU alias; refusing\n",
			       mode);
			return -EINVAL;
		}
		parsed = alias_mode;
	}

	*out = parsed;
	return 0;
}

/* --------------------------------------------------------------------------
 * EFI variable access (caller must hold efivar_lock for reads)
 * -------------------------------------------------------------------------- */

static int read_efi_var(const struct mux_var_desc *desc,
			struct mux_snapshot *snap)
{
	unsigned long size = MUX_MAX_VAR_DATA;
	efi_status_t status;
	u32 attr = 0;
	u8 *buf;
	int rc = 0;

	memset(snap, 0, sizeof(*snap));
	snap->desc = desc;

	buf = kzalloc(size, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	if (efivar_lock()) {
		kfree(buf);
		return -EINTR;
	}
	status = efivar_get_variable(desc->name, desc->guid, &attr, &size, buf);
	efivar_unlock();

	if (status == EFI_NOT_FOUND) {
		kfree(buf);
		if (desc->optional)
			return 0;
		pr_warn(MUX_PREFIX "%s: EFI variable not found\n", desc->label);
		return -ENOENT;
	}

	if (status != EFI_SUCCESS) {
		pr_warn(MUX_PREFIX "%s: efivar_get_variable failed (status=0x%lx)\n",
			desc->label, (unsigned long)status);
		kfree(buf);
		return -EIO;
	}

	if (size != desc->expected_len) {
		pr_warn(MUX_PREFIX "%s: unexpected data size %lu (expected %lu); refusing\n",
			desc->label, size, desc->expected_len);
		kfree(buf);
		return -EINVAL;
	}

	if (attr != MUXACPI_VAR_ATTR_EXPECTED) {
		pr_warn(MUX_PREFIX "%s: unexpected attributes 0x%x (expected 0x%x); refusing\n",
			desc->label, attr, MUXACPI_VAR_ATTR_EXPECTED);
		kfree(buf);
		return -EINVAL;
	}

	snap->present = true;
	snap->attr = attr;
	snap->len = size;
	snap->data = buf;
	return rc;
}

static void free_snapshot(struct mux_snapshot *snap)
{
	kfree(snap->data);
	snap->data = NULL;
	snap->present = false;
}

static int write_efi_var(const struct mux_var_desc *desc,
			 const struct mux_snapshot *snap, u8 value)
{
	efi_status_t status;
	u8 *buf;

	if (!snap->present || !snap->data || snap->len != desc->expected_len)
		return -EINVAL;
	if (desc->offset >= snap->len)
		return -EINVAL;

	buf = kmemdup(snap->data, snap->len, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	buf[desc->offset] = value;

	status = efivar_set_variable(desc->name, desc->guid, snap->attr,
				     snap->len, buf);
	kfree(buf);

	if (status != EFI_SUCCESS) {
		pr_err(MUX_PREFIX "%s: efivar_set_variable failed (status=0x%lx)\n",
		       desc->label, (unsigned long)status);
		return -EIO;
	}
	return 0;
}

static int verify_var(const struct mux_var_desc *desc, u8 expected)
{
	struct mux_snapshot snap;
	u8 raw;
	int rc;

	rc = read_efi_var(desc, &snap);
	if (rc)
		return rc;
	if (!snap.present)
		return -ENOENT;

	raw = snap.data[desc->offset];
	free_snapshot(&snap);

	if (raw != expected) {
		pr_err(MUX_PREFIX "%s: readback mismatch (got 0x%02x, wanted 0x%02x)\n",
		       desc->label, raw, expected);
		return -EIO;
	}
	return 0;
}

/* --------------------------------------------------------------------------
 * Tongfang/UniWill platform implementation
 * -------------------------------------------------------------------------- */

static int tongfang_uniwill_apply(u8 target, bool do_write, u8 *current_out,
				  bool *changed_out, bool *attempted_out)
{
	struct mux_snapshot primary, mirror;
	u8 cur, mirror_cur;
	int rc;

	*changed_out = false;
	*attempted_out = false;
	*current_out = 0;
	memset(&primary, 0, sizeof(primary));
	memset(&mirror, 0, sizeof(mirror));

	rc = read_efi_var(&uniwill_var, &primary);
	if (rc)
		return rc;
	if (!primary.present)
		return -ENOENT;

	cur = primary.data[uniwill_var.offset];
	*current_out = cur;

	pr_info(MUX_PREFIX "current mode: 0x%02x (%s); target: 0x%02x (%s)\n",
		cur, mode_name(cur), target, mode_name(target));

	if (!mode_valid(cur)) {
		pr_err(MUX_PREFIX "stored value 0x%02x is not a known mode; refusing to write\n",
		       cur);
		rc = -EINVAL;
		goto out_primary;
	}

	rc = read_efi_var(&tpv_var, &mirror);
	if (rc)
		goto out_primary;

	if (mirror.present) {
		mirror_cur = mirror.data[tpv_var.offset];
		if (!mode_valid(mirror_cur) || mirror_cur != cur) {
			pr_err(MUX_PREFIX "%s disagrees with %s (primary=0x%02x mirror=0x%02x); "
			       "refusing to write - resync in BIOS setup\n",
			       tpv_var.label, uniwill_var.label, cur, mirror_cur);
			rc = -EINVAL;
			goto out_mirror;
		}
		pr_info(MUX_PREFIX "mirror %s present and consistent (0x%02x)\n",
			tpv_var.label, mirror_cur);
	} else {
		pr_info(MUX_PREFIX "mirror %s absent; using %s only\n",
			tpv_var.label, uniwill_var.label);
	}

	if (cur == target) {
		pr_info(MUX_PREFIX "already in requested mode (%s); nothing to do\n",
			mode_name(target));
		rc = 0;
		goto out_mirror;
	}

	if (!do_write) {
		pr_warn(MUX_PREFIX "mode differs (%s -> %s), but apply=0 (dry-run); "
			"not writing. Load with apply=1 to change it.\n",
			mode_name(cur), mode_name(target));
		rc = 0;
		goto out_mirror;
	}

	/* Write primary, then optional mirror, with rollback on failure. */
	*attempted_out = true;
	rc = write_efi_var(&uniwill_var, &primary, target);
	if (rc)
		goto out_mirror;

	if (mirror.present) {
		rc = write_efi_var(&tpv_var, &mirror, target);
		if (rc) {
			pr_err(MUX_PREFIX "mirror write failed; rolling back %s\n",
			       uniwill_var.label);
			write_efi_var(&uniwill_var, &primary, cur);
			goto out_mirror;
		}
	}

	rc = verify_var(&uniwill_var, target);
	if (!rc && mirror.present)
		rc = verify_var(&tpv_var, target);

	if (rc) {
		pr_err(MUX_PREFIX "verification failed; rolling back firmware variables\n");
		write_efi_var(&uniwill_var, &primary, cur);
		if (mirror.present)
			write_efi_var(&tpv_var, &mirror, cur);
		rc = -EIO;
		goto out_mirror;
	}

	*changed_out = true;
	pr_info(MUX_PREFIX "stored target mode %s (0x%02x) successfully; "
		"BIOS will apply it at next POST/reboot\n",
		mode_name(target), target);
	rc = 0;

out_mirror:
	free_snapshot(&mirror);
out_primary:
	free_snapshot(&primary);
	return rc;
}

/* --------------------------------------------------------------------------
 * Module state and read-only /proc/mux_state
 * -------------------------------------------------------------------------- */

struct mux_result {
	bool supported;
	bool changed;
	bool write_attempted;
	bool reboot_requested;
	u8 current_raw;
	u8 target_raw;
	int rc;
	char platform[32];
	char message[192];
};

static struct mux_result result;

static void set_result_msg(const char *msg)
{
	strscpy(result.message, msg, sizeof(result.message));
}

static int mux_proc_show(struct seq_file *m, void *v)
{
	(void)v;
	seq_printf(m, "platform: %s\n", result.platform[0] ? result.platform : "none");
	seq_printf(m, "supported: %s\n", result.supported ? "yes" : "no");
	seq_printf(m, "current_raw: 0x%02x\n", result.current_raw);
	seq_printf(m, "current_mode: %s\n", mode_name(result.current_raw));
	seq_printf(m, "target_raw: 0x%02x\n", result.target_raw);
	seq_printf(m, "target_mode: %s\n", mode_name(result.target_raw));
	seq_printf(m, "changed: %s\n", result.changed ? "yes" : "no");
	seq_printf(m, "write_attempted: %s\n", result.write_attempted ? "yes" : "no");
	seq_printf(m, "reboot_requested: %s\n", result.reboot_requested ? "yes" : "no");
	seq_printf(m, "rc: %d\n", result.rc);
	seq_printf(m, "message: %s\n", result.message);
	return 0;
}

static int mux_proc_open(struct inode *inode, struct file *file)
{
	(void)inode;
	return single_open(file, mux_proc_show, NULL);
}

static const struct proc_ops mux_proc_ops = {
	.proc_open = mux_proc_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* --------------------------------------------------------------------------
 * Init / exit
 * -------------------------------------------------------------------------- */

static bool platform_selected(const char *id)
{
	if (!platform || !strcmp(platform, "auto"))
		return true;
	return !strcmp(platform, id);
}

static int __init mux_init(void)
{
	u8 target = 0;
	bool changed = false;
	bool attempted = false;
	u8 cur_raw = 0;
	int rc;

	memset(&result, 0, sizeof(result));
	strscpy(result.message, "initializing", sizeof(result.message));

	pr_info(MUX_PREFIX "DMI system_vendor='%s' product='%s' board='%s' bios='%s'\n",
		dmi_get_system_info(DMI_SYS_VENDOR) ?: "?",
		dmi_get_system_info(DMI_PRODUCT_NAME) ?: "?",
		dmi_get_system_info(DMI_BOARD_NAME) ?: "?",
		dmi_get_system_info(DMI_BIOS_VERSION) ?: "?");

	rc = resolve_target(&target);
	if (rc) {
		result.rc = rc;
		set_result_msg("invalid module parameters; no action taken");
		goto out_proc;
	}
	result.target_raw = target;

	if (!efivar_is_available()) {
		pr_info(MUX_PREFIX "EFI variables/runtime not available; continuing without changes\n");
		result.rc = -ENODEV;
		set_result_msg("EFI runtime unavailable; fail-open");
		goto out_proc;
	}

	if (!platform_selected("tongfang_uniwill")) {
		pr_warn(MUX_PREFIX "unknown platform '%s'; continuing without changes\n",
			platform);
		result.rc = -ENODEV;
		set_result_msg("unsupported platform parameter; fail-open");
		goto out_proc;
	}

	strscpy(result.platform, "tongfang_uniwill", sizeof(result.platform));
	result.supported = true;

	rc = tongfang_uniwill_apply(target, apply, &cur_raw, &changed, &attempted);
	result.write_attempted = attempted;
	result.current_raw = cur_raw;
	result.rc = rc;

	if (rc) {
		pr_warn(MUX_PREFIX "operation not applied (rc=%d); continuing boot\n", rc);
		snprintf(result.message, sizeof(result.message),
			 "not applied (rc=%d); fail-open", rc);
	} else if (changed) {
		result.changed = true;
		set_result_msg("mode stored in firmware; reboot required");

		if (auto_reboot) {
			result.reboot_requested = true;
			set_result_msg("mode stored; orderly reboot requested");
			pr_info(MUX_PREFIX "requesting orderly reboot to apply %s\n",
				mode_name(target));
			orderly_reboot();
		} else {
			pr_warn(MUX_PREFIX "mode changed; reboot to apply (auto_reboot=0)\n");
		}
	} else if (cur_raw == target) {
		set_result_msg("already in requested mode; no write, no reboot");
	} else {
		set_result_msg("mode differs but apply=0; no write");
	}

out_proc:
	proc_create_single("mux_state", 0444, NULL, mux_proc_show);
	return 0; /* fail-open: never prevent boot/load */
}

static void __exit mux_exit(void)
{
	remove_proc_entry("mux_state", NULL);
	pr_info(MUX_PREFIX "unloaded\n");
}

module_init(mux_init);
module_exit(mux_exit);
