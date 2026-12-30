// SPDX-License-Identifier: GPL-2.0
#include <linux/platform_device.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
static int __init tcpd_start(void)
{
 struct device_node *np;
 struct platform_device *pdev;
 struct property *p,*names;
 int r=-ENODEV;
 if (!of_machine_is_compatible("samsung,nt545xla")) return r;
 np=of_find_node_by_path("/soc@0/geniqup@8c0000/i2c@880000");
 if (!np) return r;
 pdev=of_find_device_by_node(np);
 if (!pdev) goto out;
 device_lock(&pdev->dev);
 p=of_find_property(np,"pinctrl-0",NULL);
 names=of_find_property(np,"pinctrl-names",NULL);
 if (!pdev->dev.driver && p && names) {
  r=of_remove_property(np,names);
  if (!r) {
   r=of_remove_property(np,p);
   if (r) of_add_property(np,names);
  }
 }
 device_unlock(&pdev->dev);
 put_device(&pdev->dev);
out:
 of_node_put(np);
 return r;
}
module_init(tcpd_start);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Preserve firmware I2C pin configuration on NT545XLA");
