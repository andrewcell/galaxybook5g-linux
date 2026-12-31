// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/of.h>
#include "bus.h"
static int overlay;
static int __init ntpower_init(void)
{
 struct device_node *np;
 if (!of_machine_is_compatible("samsung,nt545xla"))
  return -ENODEV;
 np = of_find_node_by_path("/soc@0/geniqup@cc0000/i2c@c88000");
 if (!np) return -ENODEV;
 if (of_device_is_available(np)) { of_node_put(np); return -EEXIST; }
 of_node_put(np);
 return of_overlay_fdt_apply(bus_dtbo, bus_dtbo_len, &overlay, NULL);
}
module_init(ntpower_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545 battery transport overlay for this boot");
