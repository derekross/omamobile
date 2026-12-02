// SPDX-License-Identifier: GPL-2.0-only
/*
 * leap bring-up only: create the PMIH0108 haptics platform device without
 * a device-tree change, so the driver can be tested on the running RAM
 * image. The device sits under the PMIC's SPMI device (for its regmap) and
 * carries the properties the DT node will carry. vmax_mv defaults to a
 * cautious 1000 mV; the driver refuses anything above 1900 mV.
 */
#include <linux/err.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/spmi.h>

static unsigned int vmax_mv = 1000;
module_param(vmax_mv, uint, 0444);
MODULE_PARM_DESC(vmax_mv, "drive voltage limit in mV (driver caps at 1900)");

static bool autores_off;
module_param(autores_off, bool, 0444);
MODULE_PARM_DESC(autores_off, "pass qcom,auto-res-disable to the driver");

static struct spmi_device *sdev;
static struct platform_device *pdev;

static int __init leap_hap_dev_init(void)
{
	static const u32 reg[] = { 0xf000, 0xf100 };
	static const u8 brake[] = { 0xff, 0x3f, 0x1f };
	struct property_entry props[] = {
		PROPERTY_ENTRY_U32_ARRAY("reg", reg),
		PROPERTY_ENTRY_U32("qcom,vmax-mv", vmax_mv),
		PROPERTY_ENTRY_U32("qcom,lra-period-us", 5714),
		PROPERTY_ENTRY_U8_ARRAY("qcom,brake-pattern", brake),
		{ },	/* qcom,auto-res-disable, if asked for */
		{ }
	};
	struct platform_device_info info = {
		.name = "pmih0108-haptics",
		.id = PLATFORM_DEVID_NONE,
		.properties = props,
	};
	struct device_node *np;
	u32 sid;

	if (autores_off)
		props[4] = PROPERTY_ENTRY_BOOL("qcom,auto-res-disable");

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

	info.parent = &sdev->dev;
	pdev = platform_device_register_full(&info);
	if (IS_ERR(pdev)) {
		put_device(&sdev->dev);
		return PTR_ERR(pdev);
	}

	return 0;
}
module_init(leap_hap_dev_init);

static void __exit leap_hap_dev_exit(void)
{
	platform_device_unregister(pdev);
	put_device(&sdev->dev);
}
module_exit(leap_hap_dev_exit);

MODULE_DESCRIPTION("leap bring-up: PMIH0108 haptics device without a DT node");
MODULE_LICENSE("GPL");
