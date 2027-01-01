// SPDX-License-Identifier: GPL-2.0-only
/*
 * Adds the NT545XLA microSD reader and its two regulators to the running
 * device tree. It stays until reboot.
 */
#include <linux/module.h>
#include <linux/of.h>
#include "sd.h"

static const struct { const char *path; phandle handle; } expected[] = {
	{ "/soc@0/interrupt-controller@17a00000", 0x01 },
	{ "/soc@0/interconnect@9680000", 0x05 },
	{ "/interconnect-mc-virt", 0x06 },
	{ "/soc@0/rsc@18200000/clock-controller", 0x29 },
	{ "/soc@0/rsc@18200000/power-controller", 0x2b },
	{ "/soc@0/clock-controller@100000", 0x2c },
	{ "/soc@0/iommu@15000000", 0x2d },
	{ "/soc@0/interconnect@1500000", 0x2f },
	{ "/soc@0/interconnect@1700000", 0x30 },
	{ "/soc@0/pinctrl@3100000", 0x34 },
	{ "/soc@0/rsc@18200000/regulators-1/bob", 0x8c },
	{ "/soc@0/rsc@18200000/power-controller/opp-table/opp3", 0x63 },
	{ "/soc@0/rsc@18200000/power-controller/opp-table/opp4", 0x6d },
};

static int overlay;

static int __init nt545sd_init(void)
{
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
			pr_err("nt545sd: unexpected device tree at %s\n", expected[i].path);
			return -ENODEV;
		}
	}
	np = of_find_node_by_path("/soc@0/mmc@8804000");
	of_node_put(np);
	if (np)
		return -EEXIST;

	return of_overlay_fdt_apply(sd_dtbo, sd_dtbo_len, &overlay, NULL);
}
module_init(nt545sd_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA microSD reader device tree overlay");
