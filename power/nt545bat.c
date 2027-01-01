// SPDX-License-Identifier: GPL-2.0-only
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/workqueue.h>

struct nt_bat {
	struct i2c_client *client;
	struct power_supply *psy;
	struct delayed_work poll;
};

#define BATTERY_MODE	0x03
#define DESIGN_VOLTAGE	0x19
#define CAPM		0x8000	/* capacity registers count in 10 mWh */

/* nt_mah: capacity register value in mAh, for either BatteryMode unit */
static int nt_mah(int raw, int mode, int design_mv)
{
	if (!(mode & CAPM))
		return raw;
	if (design_mv < 5000 || design_mv > 20000)
		return -ENODATA;
	return (raw * 10000 + design_mv / 2) / design_mv;
}

/* The bus controller returns 0xffff for a read the pack did not answer. */
static int nt_read(struct i2c_client *cl, int reg)
{
	int n = i2c_smbus_read_word_data(cl, reg);

	return n == 0xffff ? -ENODATA : n;
}

/* The unit can change at runtime, so it must be the same before and after. */
static int nt_read_mah(struct i2c_client *cl, int reg)
{
	int raw, mode, after, mv = 0;

	mode = nt_read(cl, BATTERY_MODE);
	if (mode < 0)
		return mode;
	raw = nt_read(cl, reg);
	if (raw < 0)
		return raw;
	if (mode & CAPM) {
		mv = nt_read(cl, DESIGN_VOLTAGE);
		if (mv < 0)
			return mv;
	}
	after = nt_read(cl, BATTERY_MODE);
	if (after < 0)
		return after;
	if ((mode ^ after) & CAPM)
		return -EAGAIN;
	return nt_mah(raw, mode, mv);
}

#define P(x) POWER_SUPPLY_PROP_##x
static const enum power_supply_property props[] = {
	P(PRESENT), P(STATUS), P(CAPACITY), P(VOLTAGE_NOW), P(CURRENT_NOW),
	P(CHARGE_NOW), P(CHARGE_FULL), P(CHARGE_FULL_DESIGN), P(TEMP), P(CYCLE_COUNT)
};

static int nt_get(struct power_supply *psy, enum power_supply_property p,
		  union power_supply_propval *v)
{
	struct nt_bat *b = power_supply_get_drvdata(psy);
	int reg, n, scale = 1;

	switch (p) {
	case P(PRESENT): v->intval = 1; return 0;
	case P(STATUS):
	case P(CURRENT_NOW): reg = 10; break;
	case P(CAPACITY): reg = 13; break;
	case P(VOLTAGE_NOW): reg = 9; scale = 1000; break;
	case P(CHARGE_NOW): reg = 15; scale = 1000; break;
	case P(CHARGE_FULL): reg = 16; scale = 1000; break;
	case P(CHARGE_FULL_DESIGN): reg = 24; scale = 1000; break;
	case P(TEMP): reg = 8; break;
	case P(CYCLE_COUNT): reg = 23; break;
	default: return -EINVAL;
	}
	if (reg == 15 || reg == 16 || reg == 24)
		n = nt_read_mah(b->client, reg);
	else if (reg == 10)	/* 0xffff is -1 mA here */
		n = i2c_smbus_read_word_data(b->client, reg);
	else
		n = nt_read(b->client, reg);
	if (n < 0)
		return n;
	if (p == P(STATUS)) {
		if ((s16)n > 0)
			n = POWER_SUPPLY_STATUS_CHARGING;
		else if ((s16)n < 0)
			n = POWER_SUPPLY_STATUS_DISCHARGING;
		else
			n = POWER_SUPPLY_STATUS_NOT_CHARGING;
	} else if (p == P(CURRENT_NOW)) {
		n = (s16)n * 1000;
	} else if (p == P(TEMP)) {
		n -= 2731;
	} else if (p == P(CAPACITY) && n > 100) {
		return -ENODATA;
	}
	v->intval = n * scale;
	return 0;
}

static const struct power_supply_desc desc = {
	.name = "nt545-battery", .type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = props, .num_properties = ARRAY_SIZE(props), .get_property = nt_get,
};

static void nt_poll(struct work_struct *work)
{
	struct nt_bat *b = container_of(to_delayed_work(work), struct nt_bat, poll);

	power_supply_changed(b->psy);
	queue_delayed_work(system_freezable_wq, &b->poll, 15 * HZ);
}

static int nt_probe(struct i2c_client *cl)
{
	struct power_supply_config cfg = {};
	struct nt_bat *b;
	int mode;

	if (!of_machine_is_compatible("samsung,nt545xla") || cl->addr != 0x0b)
		return -ENODEV;
	/* Both capacity units are handled. Never change BatteryMode. */
	mode = nt_read(cl, BATTERY_MODE);
	if (mode < 0)
		return -ENODEV;
	b = devm_kzalloc(&cl->dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	b->client = cl;
	cfg.drv_data = b;
	i2c_set_clientdata(cl, b);
	b->psy = devm_power_supply_register(&cl->dev, &desc, &cfg);
	if (IS_ERR(b->psy))
		return PTR_ERR(b->psy);
	INIT_DELAYED_WORK(&b->poll, nt_poll);
	queue_delayed_work(system_freezable_wq, &b->poll, 15 * HZ);
	return 0;
}

static void nt_remove(struct i2c_client *cl)
{
	struct nt_bat *b = i2c_get_clientdata(cl);

	cancel_delayed_work_sync(&b->poll);
}

static const struct i2c_device_id ids[] = { { "nt545bat" }, {} };
MODULE_DEVICE_TABLE(i2c, ids);
static struct i2c_driver nt_driver = {
	.driver = { .name = "nt545bat" },
	.probe = nt_probe, .remove = nt_remove, .id_table = ids,
};
module_i2c_driver(nt_driver);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA read-only Smart Battery monitor");
