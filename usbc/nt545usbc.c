// SPDX-License-Identifier: GPL-2.0-only
/*
 * NT545XLA: power USB devices on the two USB-C ports.
 *
 * Each port has a Samsung S2MM005 type PD controller. It negotiates on its
 * own, but the host has to close the 5 V path and to set the plug orientation
 * in the Parade PS5169 redriver and in the SoC's PHY. The order, the register
 * values and the conditions follow Samsung's Windows driver.
 *
 * nt545chg talks to the same PD controllers. Everything that is more than one
 * transfer is done here with the bus locked and ends with a switch query, so
 * that its own query and read stay valid.
 */
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/usb/typec_mux.h>
#include <linux/workqueue.h>
#include "usbc.h"

#define PD_ADDR		0x33
#define POLL_BUSY_MS	150
#define POLL_IDLE_MS	300
#define MAX_FAILS	3

struct usbc_info {
	const char *node, *pd_bus, *rd_bus;
	u8 rd_addr, tune52, tune5e;
};

static const struct usbc_info infos[2] = {
	{ "port-a", "/soc@0/geniqup@ac0000/i2c@a84000",
	  "/soc@0/geniqup@cc0000/i2c@c90000", 0x28, 0x10, 0x02 },
	{ "port-b", "/soc@0/geniqup@cc0000/i2c@c84000",
	  "/soc@0/geniqup@ac0000/i2c@a8c000", 0x30, 0x30, 0x05 },
};

struct usbc_port {
	const struct usbc_info *info;
	struct device *dev;
	struct i2c_adapter *pd, *rd;
	struct gpio_desc *vbus, *flip;
	struct typec_switch *sw;
	char name;
	bool on, chip, normal;
	int good, fails;
	u8 cp[4];	/* provider, consumer, discharge, collision */
	u8 state[4], lp[4];
};

struct usbc {
	struct usbc_port port[2];
	struct delayed_work poll;
	struct mutex lock;	/* the ports against sysfs, suspend and removal */
};

static int xfer(struct i2c_adapter *adap, u8 addr, const u8 *out, int n, u8 *in, int len)
{
	struct i2c_msg m[] = {
		{ .addr = addr, .len = n, .buf = (u8 *)out },
		{ .addr = addr, .flags = I2C_M_RD, .len = len, .buf = in },
	};
	int want = in ? 2 : 1, ret = __i2c_transfer(adap, m, want);

	return ret == want ? 0 : ret < 0 ? ret : -EIO;
}

static int pd_read(struct usbc_port *p, u8 reg, u8 *dst, int len)
{
	const u8 addr[] = { 0, reg };

	return xfer(p->pd, PD_ADDR, addr, sizeof(addr), dst, len);
}

static int pd_query(struct usbc_port *p)
{
	static const u8 query[] = { 0, 0x10, 3, 0x92 };
	int ret = xfer(p->pd, PD_ADDR, query, sizeof(query), NULL, 0);

	if (ret)
		return ret;
	usleep_range(10000, 12000);
	return pd_read(p, 0x14, p->cp, 4);
}

static void pd_wake(struct usbc_port *p)
{
	u8 tmp;
	int i;

	/* The controller sleeps and may refuse the first transfers. */
	for (i = 0; i < 5; i++)
		pd_read(p, 8, &tmp, 1);
	usleep_range(10000, 12000);
}

static int pd_update(struct usbc_port *p)
{
	int i, ret = -EIO;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	for (i = 0; i < 3 && ret; i++) {
		if (!p->on || i)
			pd_wake(p);
		ret = pd_query(p) ?: pd_read(p, 0x20, p->state, 4) ?:
		      pd_read(p, 0x60, p->lp, 4);
	}
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

/* The PD controller's own 5 V switch. The consumer path stays open. */
static int pd_provide(struct usbc_port *p, bool on)
{
	const u8 cmd[] = { 0, 0x10, 3, 0x91, on, 0, 0, on };
	int i, ret = -EIO;

	i2c_lock_bus(p->pd, I2C_LOCK_SEGMENT);
	for (i = 0; i < 3 && ret; i++) {
		pd_wake(p);
		ret = xfer(p->pd, PD_ADDR, cmd, sizeof(cmd), NULL, 0);
		usleep_range(10000, 12000);
		ret = ret ?: pd_query(p);
		if (!ret && (p->cp[0] != on || p->cp[1]))
			ret = -EAGAIN;
	}
	i2c_unlock_bus(p->pd, I2C_LOCK_SEGMENT);
	return ret;
}

static int rd_write(struct usbc_port *p, u8 reg, u8 val)
{
	const u8 b[] = { reg, val };
	int ret;

	i2c_lock_bus(p->rd, I2C_LOCK_SEGMENT);
	ret = xfer(p->rd, p->info->rd_addr, b, sizeof(b), NULL, 0);
	i2c_unlock_bus(p->rd, I2C_LOCK_SEGMENT);
	return ret;
}

static int rd_read(struct usbc_port *p, u8 reg)
{
	u8 val;
	int ret;

	i2c_lock_bus(p->rd, I2C_LOCK_SEGMENT);
	ret = xfer(p->rd, p->info->rd_addr, &reg, 1, &val, 1);
	i2c_unlock_bus(p->rd, I2C_LOCK_SEGMENT);
	return ret ?: val;
}

/* Mode 0x80 is the safe state, 0xc0 and 0xd0 are USB 3 in both orientations. */
static int rd_mode(struct usbc_port *p, u8 mode)
{
	if (!p->chip)
		return 0;
	return rd_write(p, 0x40, mode) ?: rd_write(p, 0xa0, 2) ?:
	       mode == 0x80 ? rd_write(p, 0xa1, 0) : 0;
}

static int rd_init(struct usbc_port *p)
{
	static const u8 tune[][2] = {
		{ 0x40, 0x80 }, { 0xa0, 0x02 }, { 0x8d, 0x01 }, { 0x90, 0x01 }, { 0x50, 0x20 },
		{ 0x51, 0x40 }, { 0x54, 0x00 }, { 0x5c, 0x04 }, { 0x5d, 0x44 }, { 0x55, 0x00 },
		{ 0x56, 0x00 }, { 0x57, 0x00 }, { 0x58, 0x00 }, { 0x59, 0x00 }, { 0x5a, 0x00 },
		{ 0x5b, 0x00 }, { 0x5f, 0x00 }, { 0x60, 0x00 }, { 0x61, 0x03 }, { 0x65, 0x40 },
		{ 0x66, 0x00 }, { 0x67, 0x03 },
	};
	int i, ret;

	if (rd_read(p, 0xad) != 0x69 || rd_read(p, 0xac) != 0x87)
		return -ENODEV;
	ret = rd_write(p, 0x9d, 0x80);
	usleep_range(10000, 12000);
	ret = ret ?: rd_write(p, 0x9d, 0);
	for (i = 0; i < ARRAY_SIZE(tune) && !ret; i++)
		ret = rd_write(p, tune[i][0], tune[i][1]);
	return ret ?: rd_write(p, 0x52, p->info->tune52) ?:
	       rd_write(p, 0x5e, p->info->tune5e) ?: rd_write(p, 0xa1, 0);
}

/* Attached as source, no CC or SBU short, no moisture. */
static bool usable(const struct usbc_port *p)
{
	return (p->state[3] & 3) == 3 && !(p->state[3] & 0x60) && (p->lp[0] & 0xa8) == 0xa0;
}

/* Also opens the consumer path, so never call this for a port that charges. */
static void port_off(struct usbc_port *p, const char *why)
{
	int ret;

	gpiod_set_value_cansleep(p->vbus, 0);
	ret = pd_provide(p, false);
	if (rd_mode(p, 0x80))
		dev_warn(p->dev, "port %c: redriver does not answer\n", p->name);
	if (ret)
		dev_err(p->dev, "port %c: switch did not confirm open (%d)\n", p->name, ret);
	if (p->on)
		dev_info(p->dev, "port %c: 5 V off, %s\n", p->name, why);
	p->on = false;
	p->good = 0;
}

static void port_on(struct usbc_port *p)
{
	int flip = gpiod_get_value_cansleep(p->flip);
	const char *why;

	if (flip < 0) {
		p->fails++;
		dev_warn(p->dev, "port %c: no plug orientation (%d)\n", p->name, flip);
		return;
	}
	p->normal = flip;
	if (typec_switch_set(p->sw, flip ? TYPEC_ORIENTATION_NORMAL : TYPEC_ORIENTATION_REVERSE))
		dev_warn(p->dev, "port %c: PHY orientation not set\n", p->name);
	if (rd_mode(p, flip ? 0xc0 : 0xd0))
		dev_warn(p->dev, "port %c: redriver does not answer\n", p->name);
	why = "switch not confirmed";
	if (pd_provide(p, true))
		goto fail;
	why = "port changed";
	if (pd_update(p) || !usable(p) || p->cp[0] != 1 || p->cp[1] ||
	    gpiod_get_value_cansleep(p->flip) != flip)
		goto fail;
	gpiod_set_value_cansleep(p->vbus, 1);
	p->on = true;
	p->fails = 0;
	dev_info(p->dev, "port %c: 5 V on, plug %s\n", p->name, flip ? "normal" : "reversed");
	return;
fail:
	p->fails++;
	dev_warn(p->dev, "port %c: no 5 V, %s (%d)\n", p->name, why, p->fails);
	port_off(p, why);
}

static void port_poll(struct usbc_port *p)
{
	if (pd_update(p)) {
		if (p->on)
			port_off(p, "controller does not answer");
		p->good = 0;
		return;
	}
	if (p->on) {
		if (!usable(p) || p->cp[0] != 1 || p->cp[1])
			port_off(p, p->state[3] & 1 ? "role or fault" : "unplugged");
		return;
	}
	if (!(p->state[3] & 1))
		p->fails = 0;
	/* Left closed by something else, for example a killed test. */
	if (usable(p) && p->cp[0] == 1 && !p->cp[1] && p->fails < MAX_FAILS) {
		p->fails++;
		port_off(p, "stale switch");
		return;
	}
	if (!usable(p) || p->cp[0] || p->cp[1] || p->cp[2] || p->fails >= MAX_FAILS) {
		p->good = 0;
		return;
	}
	if (++p->good == 2)
		port_on(p);
}

static void usbc_poll(struct work_struct *work)
{
	struct usbc *u = container_of(to_delayed_work(work), struct usbc, poll);
	bool busy = false;
	int i;

	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++) {
		port_poll(&u->port[i]);
		busy |= u->port[i].on || u->port[i].good;
	}
	mutex_unlock(&u->lock);
	queue_delayed_work(system_freezable_wq, &u->poll,
			   msecs_to_jiffies(busy ? POLL_BUSY_MS : POLL_IDLE_MS));
}

static ssize_t ports_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct usbc *u = dev_get_drvdata(dev);
	int i, len = 0;

	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++) {
		struct usbc_port *p = &u->port[i];

		len += sysfs_emit_at(buf, len, "%c 5V %s plug %s redriver %s phy-switch %s state %4phN lp %4phN switch %4phN fails %d\n",
				     p->name, p->on ? "on" : "off",
				     !p->on ? "-" : p->normal ? "normal" : "reversed",
				     p->chip ? "yes" : "no", p->sw ? "yes" : "no",
				     p->state, p->lp, p->cp, p->fails);
	}
	mutex_unlock(&u->lock);
	return len;
}
static DEVICE_ATTR_RO(ports);

static struct attribute *usbc_attrs[] = { &dev_attr_ports.attr, NULL };
ATTRIBUTE_GROUPS(usbc);

static void put_adapter(void *adap)
{
	i2c_put_adapter(adap);
}

static void put_switch(void *sw)
{
	typec_switch_put(sw);
}

static struct i2c_adapter *get_adapter(struct device *dev, const char *path)
{
	struct device_node *np = of_find_node_by_path(path);
	struct i2c_adapter *adap = np ? of_get_i2c_adapter_by_node(np) : NULL;
	int ret;

	of_node_put(np);
	if (!adap)
		return ERR_PTR(-EPROBE_DEFER);
	ret = devm_add_action_or_reset(dev, put_adapter, adap);
	return ret ? ERR_PTR(ret) : adap;
}

static int port_init(struct device *dev, struct usbc_port *p, int i)
{
	struct fwnode_handle *fw = device_get_named_child_node(dev, infos[i].node);
	int ret;

	if (!fw)
		return -ENODEV;
	p->dev = dev;
	p->info = &infos[i];
	p->name = 'A' + i;
	p->pd = get_adapter(dev, p->info->pd_bus);
	p->rd = get_adapter(dev, p->info->rd_bus);
	ret = PTR_ERR_OR_ZERO(p->pd) ?: PTR_ERR_OR_ZERO(p->rd);
	if (ret)
		goto out;
	p->sw = fwnode_typec_switch_get(fw);
	ret = PTR_ERR_OR_ZERO(p->sw);
	if (ret) {
		p->sw = NULL;
		goto out;
	}
	if (p->sw)
		ret = devm_add_action_or_reset(dev, put_switch, p->sw);
	if (ret)
		goto out;
	p->flip = devm_fwnode_gpiod_get(dev, fw, "flip", GPIOD_IN, "nt545-usbc-flip");
	p->vbus = devm_fwnode_gpiod_get(dev, fw, "vbus", GPIOD_OUT_LOW, "nt545-usbc-5v");
	ret = PTR_ERR_OR_ZERO(p->flip) ?: PTR_ERR_OR_ZERO(p->vbus);
	if (ret)
		goto out;
	ret = rd_init(p);
	p->chip = !ret;
	if (ret)
		dev_warn(dev, "port %c: no PS5169 (%d), USB 2 only\n", p->name, ret);
	if (!p->sw)
		dev_warn(dev, "port %c: PHY without orientation switch, USB 3 in one plug direction only\n",
			 p->name);
	ret = 0;
out:
	fwnode_handle_put(fw);
	return ret;
}

static void usbc_quiesce(struct usbc *u)
{
	int i;

	cancel_delayed_work_sync(&u->poll);
	mutex_lock(&u->lock);
	for (i = 0; i < 2; i++)
		if (u->port[i].on)
			port_off(&u->port[i], "driver stopped");
	mutex_unlock(&u->lock);
}

static int usbc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct usbc *u = devm_kzalloc(dev, sizeof(*u), GFP_KERNEL);
	int i, ret;

	if (!u)
		return -ENOMEM;
	mutex_init(&u->lock);
	for (i = 0; i < 2; i++) {
		ret = port_init(dev, &u->port[i], i);
		if (ret)
			return dev_err_probe(dev, ret, "port %c\n", 'A' + i);
	}
	platform_set_drvdata(pdev, u);
	INIT_DELAYED_WORK(&u->poll, usbc_poll);
	queue_delayed_work(system_freezable_wq, &u->poll, 0);
	return 0;
}

static void usbc_remove(struct platform_device *pdev)
{
	usbc_quiesce(platform_get_drvdata(pdev));
}

static int usbc_suspend(struct device *dev)
{
	usbc_quiesce(dev_get_drvdata(dev));
	return 0;
}

static int usbc_resume(struct device *dev)
{
	struct usbc *u = dev_get_drvdata(dev);

	queue_delayed_work(system_freezable_wq, &u->poll, 0);
	return 0;
}
static DEFINE_SIMPLE_DEV_PM_OPS(usbc_pm, usbc_suspend, usbc_resume);

static const struct of_device_id usbc_of[] = { { .compatible = "samsung,nt545-usb-c" }, {} };

static struct platform_driver usbc_driver = {
	.driver = {
		.name = "nt545usbc",
		.of_match_table = usbc_of,
		.pm = pm_sleep_ptr(&usbc_pm),
		.dev_groups = usbc_groups,
	},
	.probe = usbc_probe,
	.remove = usbc_remove,
	.shutdown = usbc_remove,
};

static const struct { const char *path; phandle handle; } expected[] = {
	{ "/soc@0/pinctrl@3100000", 0x34 },
	{ "/soc@0/phy@88e8000", 0x5e },
	{ "/soc@0/phy@88ee000", 0x61 },
};

/* The overlay stays until reboot, also when the module is unloaded. */
static int __init usbc_init(void)
{
	struct device_node *np;
	int i, overlay, ret;
	bool ok;

	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(expected); i++) {
		np = of_find_node_by_path(expected[i].path);
		ok = np && np->phandle == expected[i].handle;
		of_node_put(np);
		if (!ok) {
			pr_err("nt545usbc: unexpected device tree at %s\n", expected[i].path);
			return -ENODEV;
		}
	}
	np = of_find_node_by_path("/nt545-usb-c");
	of_node_put(np);
	if (!np) {
		ret = of_overlay_fdt_apply(usbc_dtbo, usbc_dtbo_len, &overlay, NULL);
		if (ret)
			return ret;
	}
	return platform_driver_register(&usbc_driver);
}
module_init(usbc_init);

static void __exit usbc_exit(void)
{
	platform_driver_unregister(&usbc_driver);
}
module_exit(usbc_exit);

MODULE_LICENSE("GPL");
MODULE_SOFTDEP("pre: nt545pd");
MODULE_DESCRIPTION("NT545XLA USB-C 5 V output and plug orientation");
