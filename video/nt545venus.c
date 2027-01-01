// SPDX-License-Identifier: GPL-2.0-only
/*
 * Adds the NT545XLA video decoder to the running device tree until reboot.
 * Load videocc-sm8150 first. Based on sq2_venus_overlay by Robert Ijtsma.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include "venus.h"

#define VIDEOCC_PHANDLE	0x1f5

static const struct { const char *path; phandle handle; } expected[] = {
	{ "/soc@0/clock-controller@100000", 0x2c },
	{ "/soc@0/iommu@15000000", 0x2d },
	{ "/soc@0/interconnect@1500000", 0x2f },
	{ "/soc@0/interconnect@9680000", 0x05 },
	{ "/soc@0/interconnect@1740000", 0x65 },
	{ "/interconnect-mc-virt", 0x06 },
};

static int overlay;

static int __init nt545venus_init(void)
{
	struct platform_device *pdev;
	struct device_node *np;
	bool ok;
	int i;

	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;

	for (i = 0; i < ARRAY_SIZE(expected); i++) {
		np = of_find_node_by_path(expected[i].path);
		ok = np && np->phandle == expected[i].handle;
		of_node_put(np);
		if (!ok) {
			pr_err("nt545venus: unexpected device tree at %s\n", expected[i].path);
			return -ENODEV;
		}
	}
	np = of_find_node_by_path("/soc@0/venus-sq2@aa00000");
	of_node_put(np);
	if (np)
		return -EEXIST;
	np = of_find_node_by_phandle(VIDEOCC_PHANDLE);
	of_node_put(np);
	if (np)
		return -EEXIST;

	np = of_find_node_by_path("/soc@0/clock-controller@ab00000");
	if (!np || np->phandle) {
		of_node_put(np);
		return -ENODEV;
	}
	pdev = of_find_device_by_node(np);
	ok = pdev && pdev->dev.driver;
	if (pdev)
		put_device(&pdev->dev);
	if (!ok) {
		of_node_put(np);
		pr_err("nt545venus: load videocc-sm8150 first\n");
		return -ENODEV;
	}
	/*
	 * An overlay cannot set the phandle of an existing node. The node
	 * reference is kept, so the handle stays valid.
	 */
	np->phandle = VIDEOCC_PHANDLE;

	return of_overlay_fdt_apply(venus_dtbo, venus_dtbo_len, &overlay, NULL);
}
module_init(nt545venus_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA video decoder device tree overlay");
