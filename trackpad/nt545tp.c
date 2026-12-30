// SPDX-License-Identifier: GPL-2.0
#include <linux/module.h>
#include <linux/gpio/driver.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>
#include "i2c-hid.h"
#include "prime.h"

static struct i2c_client *kbd;
static struct i2chid_ops ops;
static int probe(struct i2c_client *cl)
{
	int ret = nt545_prime(cl);
	if (ret)
		return ret;
	return i2c_hid_core_probe(cl, &ops, 0x0e, 0);
}
static const struct i2c_device_id ids[] = {
	{ "nt545tp" }, {}
};
static struct i2c_driver driver = {
	.driver = { .name = "nt545tp", .pm = &i2c_hid_core_pm },
	.id_table = ids, .probe = probe, .remove = i2c_hid_core_remove,
	.shutdown = i2c_hid_core_shutdown,
};

static int __init start_kbd(void)
{
	struct i2c_board_info info = { I2C_BOARD_INFO("nt545tp", 0x40) };
	struct gpio_device *chip;
	struct gpio_desc *pin;
	struct i2c_adapter *bus;
	struct device_node *node;
	int ret;
	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;
	chip = gpio_device_find_by_label("3100000.pinctrl");
	if (!chip)
		return -ENODEV;
	pin = gpio_device_get_desc(chip, 104);
	info.irq = IS_ERR(pin) ? PTR_ERR(pin) : gpiod_to_irq(pin);
	gpio_device_put(chip);
	if (info.irq <= 0)
		return info.irq ?: -EINVAL;
	node = of_find_node_by_path("/soc@0/geniqup@8c0000/i2c@880000");
	if (!node)
		return -ENODEV;
	bus = i2c_get_adapter_by_fwnode(of_fwnode_handle(node));
	of_node_put(node);
	if (!bus)
		return -ENODEV;
	ret = i2c_add_driver(&driver);
	if (!ret) {
		kbd = i2c_new_client_device(bus, &info);
		if (IS_ERR(kbd)) {
			ret = PTR_ERR(kbd);
			i2c_del_driver(&driver);
		}
	}
	i2c_put_adapter(bus);
	return ret;
}
static void __exit stop_kbd(void)
{
	i2c_unregister_device(kbd);
	i2c_del_driver(&driver);
}
module_init(start_kbd);
module_exit(stop_kbd);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Galaxy Book Go NT545XLA SSTP0001 touchpad");
