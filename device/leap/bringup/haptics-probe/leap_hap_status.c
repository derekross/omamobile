// SPDX-License-Identifier: GPL-2.0-only
/*
 * leap haptics status probe: two diagnostics on PMIH0108, then unload.
 *
 * 1. eUSB2 repeater snapshot (reads only): status, enable, the 19.2 MHz
 *    clock force registers and the tuning registers at 0xfd00, with the
 *    offsets of the mainline phy-qcom-eusb2-repeater driver. Taken before
 *    and after a haptics play to see whether the play disturbs the
 *    repeater that the USB link runs through.
 *
 * 2. The bootloader's closed-loop LRA period (tlra=1): the haptics block
 *    reports it through a status selector (MOD_STATUS_XT/SEL at 0x71/0x70,
 *    data at 0x09/0x0a), as Qualcomm's qcom-hv-haptics.c reads it at
 *    probe (GPL release by Motorola, kernel-msm MMI-W1VLS36H.59-55-5-11,
 *    haptics_get_closeloop_lra_period()). The selector is the only thing
 *    written, and its previous value is restored. The period is computed
 *    with the same formulas and printed with the raw values.
 *
 * It returns -ENODEV after printing, so nothing stays loaded.
 */
#include <linux/bitfield.h>
#include <linux/bits.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/spmi.h>

static bool tlra;
module_param(tlra, bool, 0444);
MODULE_PARM_DESC(tlra, "also read the closed-loop LRA period (writes the status selector)");

static char *tag = "";
module_param(tag, charp, 0444);
MODULE_PARM_DESC(tag, "label for the log lines, e.g. before or after");

#define RPTR_BASE		0xfd00
#define HAP_CFG			0xf000
#define HAP_STATUS_DATA_MSB	0x09
#define HAP_TLRA_OL_HIGH	0x5c
#define HAP_MOD_STATUS_SEL	0x70
#define HAP_MOD_STATUS_XT	0x71
#define HAP_CAL_EN		0x72
#define HAP_CAL_RC_CLK		GENMASK(3, 2)
#define AUTO_RES_CAL_DONE	BIT(5)
#define STS_MSB_MASK		GENMASK(4, 0)
#define TLRA_OL_MSB_MASK	GENMASK(3, 0)

enum { CAL_TLRA_CL_STS = 0, LAST_GOOD_TLRA_CL_STS = 3, TLRA_CL_ERR_STS = 4 };

static const u8 rptr_regs[] = {
	0x08, 0x46, 0xe8, 0xed,
	0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b,
};

static void dump_repeater(struct regmap *map)
{
	unsigned int i, val;
	char line[160];
	int n = 0;

	for (i = 0; i < ARRAY_SIZE(rptr_regs); i++) {
		if (regmap_read(map, RPTR_BASE + rptr_regs[i], &val))
			n += scnprintf(line + n, sizeof(line) - n, " %02x=err",
				       rptr_regs[i]);
		else
			n += scnprintf(line + n, sizeof(line) - n, " %02x=%02x",
				       rptr_regs[i], val);
	}
	pr_info("leap_hap_status: %s repeater%s\n", tag, line);
}

static int read_status(struct regmap *map, u8 sel, u16 *out)
{
	u8 data[2];
	int ret;

	ret = regmap_write(map, HAP_CFG + HAP_MOD_STATUS_XT, 0);
	if (!ret)
		ret = regmap_write(map, HAP_CFG + HAP_MOD_STATUS_SEL, sel);
	if (!ret)
		ret = regmap_bulk_read(map, HAP_CFG + HAP_STATUS_DATA_MSB, data, 2);
	if (ret)
		return ret;

	*out = (data[0] << 8) | data[1];
	return 0;
}

static void read_tlra(struct regmap *map)
{
	unsigned int sel_old, xt_old, cal_en;
	u16 cal, err, last_good, tlra_ol;
	u8 ol[2];
	u64 tmp, cl_us = 0;
	bool done;
	int mode, ret;

	ret = regmap_read(map, HAP_CFG + HAP_MOD_STATUS_SEL, &sel_old);
	if (!ret)
		ret = regmap_read(map, HAP_CFG + HAP_MOD_STATUS_XT, &xt_old);
	if (!ret)
		ret = regmap_read(map, HAP_CFG + HAP_CAL_EN, &cal_en);
	if (!ret)
		ret = regmap_bulk_read(map, HAP_CFG + HAP_TLRA_OL_HIGH, ol, 2);
	if (ret) {
		pr_err("leap_hap_status: cannot read haptics state: %d\n", ret);
		return;
	}

	ret = read_status(map, CAL_TLRA_CL_STS, &cal);
	if (!ret)
		ret = read_status(map, TLRA_CL_ERR_STS, &err);
	if (!ret)
		ret = read_status(map, LAST_GOOD_TLRA_CL_STS, &last_good);

	/* Put the selector back whatever happened. */
	regmap_write(map, HAP_CFG + HAP_MOD_STATUS_XT, xt_old);
	regmap_write(map, HAP_CFG + HAP_MOD_STATUS_SEL, sel_old);

	if (ret) {
		pr_err("leap_hap_status: status read failed: %d\n", ret);
		return;
	}

	mode = FIELD_GET(HAP_CAL_RC_CLK, cal_en);
	done = cal & (AUTO_RES_CAL_DONE << 8);
	cal &= (STS_MSB_MASK << 8) | 0xff;
	err &= (STS_MSB_MASK << 8) | 0xff;
	last_good &= (STS_MSB_MASK << 8) | 0xff;
	tlra_ol = ((ol[0] & TLRA_OL_MSB_MASK) << 8) | ol[1];

	pr_info("leap_hap_status: rc_clk_cal %d, auto_res_done %d, CAL_TLRA_CL 0x%03x, TLRA_CL_ERR 0x%03x, LAST_GOOD 0x%03x, TLRA_OL 0x%03x (%u us), selector restored to %02x/%02x\n",
		mode, done, cal, err, last_good, tlra_ol, tlra_ol * 5,
		xt_old, sel_old);

	if (mode == 0 && !done) {
		cl_us = div_u64((u64)err * 1667000, 1000000);
	} else if (mode == 0 && done) {
		cl_us = div_u64((u64)cal * 3333000, 1000000);
	} else if (mode == 1 && !done && cal) {
		tmp = (u64)err * tlra_ol * 1666667;
		cl_us = div_u64(div_u64(tmp, cal), 1000000);
	} else if (mode == 1 && done && cal) {
		tmp = (u64)last_good * last_good * 833333;
		cl_us = div_u64(div_u64(tmp, cal), 1000000);
	}

	pr_info("leap_hap_status: closed-loop LRA period %llu us (DT 5714 us)\n",
		cl_us);
}

static int __init leap_hap_status_init(void)
{
	struct spmi_device *sdev;
	struct device_node *np;
	struct regmap *map;
	u32 sid;

	np = of_find_compatible_node(NULL, NULL, "qcom,pmih0108");
	if (!np)
		return -ENODEV;
	if (of_property_read_u32_index(np, "reg", 0, &sid) || sid != 7) {
		of_node_put(np);
		return -ENODEV;
	}
	sdev = spmi_find_device_by_of_node(np);
	of_node_put(np);
	if (IS_ERR_OR_NULL(sdev))
		return -ENODEV;

	map = dev_get_regmap(&sdev->dev, NULL);
	if (map) {
		dump_repeater(map);
		if (tlra)
			read_tlra(map);
	}

	put_device(&sdev->dev);
	return -ENODEV;
}
module_init(leap_hap_status_init);

MODULE_DESCRIPTION("leap: PMIH0108 eUSB2 repeater snapshot and haptics LRA period read");
MODULE_LICENSE("GPL");
