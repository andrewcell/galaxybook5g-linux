// SPDX-License-Identifier: GPL-2.0-only
/*
 * Adds the NT545XLA Bluetooth controller to the running device tree.
 * It stays until reboot. Load bluetooth, hci_uart and pwrseq-qcom-wcn as well
 * for a usable controller.
 *
 * BT_EN is an "egpio" pad: its output only reaches the pin when the
 * application processor owns it (bit 12 of the control register). The
 * firmware leaves BT_EN unowned, the Windows GPIO driver claims it, and
 * pinctrl-sc8180x has no egpio support, so claim it here. pinctrl keeps the
 * bit afterwards because it only changes the fields it knows.
 */
#include <linux/bits.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include "bt.h"

#define TLMM_PHANDLE	0x34

#define BT_EN_REGS	0x3daa000	/* TLMM south tile, GPIO170 */
#define CTL		0x0
#define EGPIO_PRESENT	BIT(11)
#define EGPIO_ENABLE	BIT(12)
#define IN_OUT		0x4
#define OUT_HIGH	BIT(1)

static int overlay;

static int __init claim_bt_en(void)
{
	void __iomem *p = ioremap(BT_EN_REGS, 0x1000);
	u32 ctl;
	int ret = 0;

	if (!p)
		return -ENOMEM;
	ctl = readl(p + CTL);
	if (!(ctl & EGPIO_PRESENT)) {
		pr_err("nt545bt: unexpected BT_EN state %08x\n", ctl);
		ret = -ENODEV;
	} else if (!(ctl & EGPIO_ENABLE)) {
		/* Keep the controller off until its driver turns it on. */
		writel(readl(p + IN_OUT) & ~OUT_HIGH, p + IN_OUT);
		writel(ctl | EGPIO_ENABLE, p + CTL);
	}
	iounmap(p);
	return ret;
}

static int __init nt545bt_init(void)
{
	struct device_node *np;
	bool ok;
	int ret;

	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;

	np = of_find_node_by_path("/soc@0/pinctrl@3100000");
	ok = np && np->phandle == TLMM_PHANDLE;
	of_node_put(np);
	if (!ok) {
		pr_err("nt545bt: unexpected device tree, rebuild the overlay\n");
		return -ENODEV;
	}

	np = of_find_node_by_path("/soc@0/geniqup@cc0000/serial@c8c000");
	if (!np)
		return -ENODEV;
	ok = !of_device_is_available(np);
	of_node_put(np);
	if (!ok)
		return -EEXIST;

	ret = claim_bt_en();
	if (ret)
		return ret;

	return of_overlay_fdt_apply(bt_dtbo, bt_dtbo_len, &overlay, NULL);
}
module_init(nt545bt_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA Bluetooth device tree overlay");
