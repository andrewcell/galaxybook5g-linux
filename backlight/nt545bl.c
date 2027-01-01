// SPDX-License-Identifier: GPL-2.0-only
/*
 * NT545XLA panel brightness through the PMC8180C PWM.
 *
 * The firmware leaves the PWM at 0xbc00 running with 9 bits at 586 Hz, the
 * values given in the ACPI panel configuration (_ROM). LPG channel 3 (0xb300)
 * is also active but has no effect on the panel. Only the duty cycle is
 * changed. Clock, resolution, pin function and the panel enable GPIO stay as
 * the firmware set them. AUX brightness is not usable on this panel.
 */
#include <linux/backlight.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/spmi.h>

#define LPG_BASE	0xbc00
#define LPG_TYPE	0x04	/* 0x13 LPG, 0x0b plain PWM */
#define LPG_SIZE_CLK	0x41
#define LPG_PREDIV	0x42
#define LPG_VALUE	0x44
#define LPG_ENABLE	0x46
#define LPG_SYNC	0x47
#define ENABLE_OUTPUT	0x80
#define DUTY_MAX	511	/* 9 bit */
#define DUTY_MIN	10	/* about 2 percent, the panel stays readable */

static struct platform_device *pdev;
static struct spmi_device *pmic;
static struct regmap *map;
static unsigned int firmware_duty;

static int write_duty(unsigned int duty)
{
	u8 val[] = { duty & 0xff, duty >> 8 };
	int ret = regmap_bulk_write(map, LPG_BASE + LPG_VALUE, val, sizeof(val));

	return ret ?: regmap_write(map, LPG_BASE + LPG_SYNC, 1);
}

static int read_duty(unsigned int *duty)
{
	u8 val[2];
	int ret = regmap_bulk_read(map, LPG_BASE + LPG_VALUE, val, sizeof(val));

	*duty = val[0] | val[1] << 8;
	return ret;
}

/* Level 0 is DUTY_MIN, so no setting turns the panel black. */
static int nt_update(struct backlight_device *bd)
{
	return write_duty(DUTY_MIN + bd->props.brightness);
}

static int nt_get(struct backlight_device *bd)
{
	unsigned int duty;
	int ret = read_duty(&duty);

	return ret ?: clamp((int)duty - DUTY_MIN, 0, DUTY_MAX - DUTY_MIN);
}

static const struct backlight_ops nt_ops = {
	.update_status = nt_update,
	.get_brightness = nt_get,
};

/* Refuse anything but the state seen on this board. */
static int check_channel(void)
{
	unsigned int size, prediv, enable;
	u8 id[2];
	int ret;

	ret = regmap_bulk_read(map, LPG_BASE + LPG_TYPE, id, sizeof(id)) ?:
	      regmap_read(map, LPG_BASE + LPG_SIZE_CLK, &size) ?:
	      regmap_read(map, LPG_BASE + LPG_PREDIV, &prediv) ?:
	      regmap_read(map, LPG_BASE + LPG_ENABLE, &enable) ?:
	      read_duty(&firmware_duty);
	if (ret)
		return ret;
	pr_info("nt545bl: id %2ph size %#x prediv %#x enable %#x duty %u\n",
		id, size, prediv, enable, firmware_duty);
	/* 19.2 MHz / 2^6 / 512 = 586 Hz */
	if (id[0] != 0x13 || id[1] != 0x0b || size != 0x07 || prediv != 0x06 ||
	    !(enable & ENABLE_OUTPUT) ||
	    firmware_duty < DUTY_MIN || firmware_duty > DUTY_MAX)
		return -ENODEV;
	return 0;
}

static int __init nt_init(void)
{
	struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.max_brightness = DUTY_MAX - DUTY_MIN,
		.scale = BACKLIGHT_SCALE_LINEAR,
	};
	struct backlight_device *bd;
	struct device_node *np;
	int ret;

	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;
	np = of_find_node_by_path("/soc@0/spmi@c440000/pmic@5");
	pmic = np ? spmi_find_device_by_of_node(np) : NULL;
	of_node_put(np);
	if (!pmic)
		return -EPROBE_DEFER;
	ret = -ENODEV;
	map = dev_get_regmap(&pmic->dev, NULL);
	if (!map)
		goto put;
	ret = check_channel();
	if (ret)
		goto put;
	pdev = platform_device_register_simple("nt545bl", PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(pdev)) {
		ret = PTR_ERR(pdev);
		goto put;
	}
	props.brightness = firmware_duty - DUTY_MIN;
	bd = devm_backlight_device_register(&pdev->dev, "nt545-backlight", &pdev->dev,
					    NULL, &nt_ops, &props);
	if (!IS_ERR(bd))
		return 0;
	ret = PTR_ERR(bd);
	platform_device_unregister(pdev);
put:
	put_device(&pmic->dev);
	return ret;
}

static void __exit nt_exit(void)
{
	platform_device_unregister(pdev);
	write_duty(firmware_duty);
	put_device(&pmic->dev);
}
module_init(nt_init);
module_exit(nt_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA panel backlight");
