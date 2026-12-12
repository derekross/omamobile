// SPDX-License-Identifier: GPL-2.0-only
/*
 * leap haptics probe: read-only revision read of PMIH0108's haptics block.
 *
 * Reads the CFG, PTN and HBOOST revision bytes and the CFG driver-type bit
 * through the PMIC's own SPMI regmap and prints them, so the hardware
 * version (HAP525_HV or HAP530_HV) can be confirmed before a driver writes
 * anything. Offsets follow Qualcomm's qcom-hv-haptics.c as released by
 * Motorola (GPL-2.0), see device/leap/HAPTICS-PLAN.md. It never writes a
 * register, and it refuses to load (returns -ENODEV) after printing, so
 * nothing stays loaded.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/spmi.h>

#define HAP_CFG		0xf000
#define HAP_PTN		0xf100
#define HAP_HBOOST	0xf200
#define REV1		0x00	/* minor */
#define REV2		0x01	/* major */
#define CFG_STATUS_DATA_MSB	0x0d	/* bit 1: HV driver */

static const struct { u16 addr; const char *name; } regs[] = {
	{ HAP_CFG + REV1, "cfg rev1 (minor)" },
	{ HAP_CFG + REV2, "cfg rev2 (major)" },
	{ HAP_CFG + CFG_STATUS_DATA_MSB, "cfg 0x0d (bit1 HV)" },
	{ HAP_PTN + REV1, "ptn rev1 (minor)" },
	{ HAP_PTN + REV2, "ptn rev2 (major)" },
	{ HAP_HBOOST + REV1, "hboost rev1 (minor)" },
	{ HAP_HBOOST + REV2, "hboost rev2 (major)" },
};

static int __init leap_hap_probe_init(void)
{
	struct spmi_device *sdev;
	struct device_node *np;
	struct regmap *map;
	unsigned int i, val;
	u32 sid;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "qcom,pmih0108");
	if (!np)
		return -ENODEV;
	if (of_property_read_u32_index(np, "reg", 0, &sid) || sid != 7) {
		pr_err("leap_hap_probe: pmih0108 node is not at sid 7\n");
		of_node_put(np);
		return -ENODEV;
	}

	sdev = spmi_find_device_by_of_node(np);
	of_node_put(np);
	if (IS_ERR_OR_NULL(sdev)) {
		pr_err("leap_hap_probe: no spmi device for pmih0108\n");
		return -ENODEV;
	}

	map = dev_get_regmap(&sdev->dev, NULL);
	if (!map) {
		pr_err("leap_hap_probe: %s has no regmap\n", dev_name(&sdev->dev));
		put_device(&sdev->dev);
		return -ENODEV;
	}

	for (i = 0; i < ARRAY_SIZE(regs); i++) {
		ret = regmap_read(map, regs[i].addr, &val);
		if (ret)
			pr_info("leap_hap_probe: %s 0x%04x: read error %d\n",
				dev_name(&sdev->dev), regs[i].addr, ret);
		else
			pr_info("leap_hap_probe: %s 0x%04x %-20s = 0x%02x\n",
				dev_name(&sdev->dev), regs[i].addr, regs[i].name, val);
	}

	put_device(&sdev->dev);
	/* Nothing to keep: report and refuse to stay loaded. */
	return -ENODEV;
}
module_init(leap_hap_probe_init);

MODULE_DESCRIPTION("leap: read-only revision read of the PMIH0108 haptics block");
MODULE_LICENSE("GPL");
