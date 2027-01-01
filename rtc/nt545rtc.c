// SPDX-License-Identifier: GPL-2.0-only
/*
 * Real-time clock of the NT545XLA: the seconds counter of the first PMC8180.
 *
 * The counter is shared with Windows, which keeps its own offset to it. This
 * driver therefore never writes to the PMIC. The time is counter + offset. The
 * offset is given at load time, follows every set_time call and can be read
 * back from the module parameters, so user space can keep it across boots.
 */
#include <linux/bits.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/rtc.h>
#include <linux/unaligned.h>

#define RTC_CTRL	0x6046
#define RTC_ENABLED	BIT(7)
#define RTC_READ	0x6048

static struct regmap *map;

static unsigned int offset;
module_param(offset, uint, 0444);
MODULE_PARM_DESC(offset, "Unix time minus counter, 0 if unknown");

static unsigned int min_counter;
module_param(min_counter, uint, 0444);
MODULE_PARM_DESC(min_counter, "Ignore the offset if the counter is below this value");

static int read_counter(u32 *secs)
{
	u8 v[4];
	unsigned int lsb;
	int ret, i;

	/* Read again if the low byte wrapped during the read. */
	for (i = 0; i < 3; i++) {
		ret = regmap_bulk_read(map, RTC_READ, v, sizeof(v));
		if (!ret)
			ret = regmap_read(map, RTC_READ, &lsb);
		if (ret)
			return ret;
		if (lsb >= v[0]) {
			*secs = get_unaligned_le32(v);
			return 0;
		}
	}
	return -EIO;
}

static int counter_get(char *buf, const struct kernel_param *kp)
{
	u32 secs;
	int ret;

	if (!map)
		return -ENODEV;
	ret = read_counter(&secs);
	return ret ? ret : sysfs_emit(buf, "%u\n", secs);
}

static const struct kernel_param_ops counter_ops = { .get = counter_get };
module_param_cb(counter, &counter_ops, NULL, 0444);
MODULE_PARM_DESC(counter, "Current PMIC counter in seconds");

static int nt545rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	u32 secs;
	int ret;

	if (!offset)
		return -ENODATA;
	ret = read_counter(&secs);
	if (ret)
		return ret;
	rtc_time64_to_tm((time64_t)secs + offset, tm);
	return 0;
}

static int nt545rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	time64_t t = rtc_tm_to_time64(tm);
	u32 secs;
	int ret = read_counter(&secs);

	if (ret)
		return ret;
	if (t <= secs || t - secs > U32_MAX)
		return -ERANGE;
	offset = t - secs;
	return 0;
}

static const struct rtc_class_ops nt545rtc_ops = {
	.read_time = nt545rtc_read_time,
	.set_time = nt545rtc_set_time,
};

static int nt545rtc_probe(struct platform_device *pdev)
{
	struct rtc_device *rtc;
	unsigned int ctrl;
	u32 secs;
	int ret;

	map = dev_get_regmap(pdev->dev.parent, NULL);
	if (!map)
		return -ENODEV;
	ret = regmap_read(map, RTC_CTRL, &ctrl);
	if (!ret)
		ret = read_counter(&secs);
	if (!ret && !(ctrl & RTC_ENABLED))
		ret = -ENODEV;
	if (ret) {
		dev_err(&pdev->dev, "counter not usable: %d\n", ret);
		goto fail;
	}
	if (offset && secs < min_counter) {
		dev_warn(&pdev->dev, "counter was reset, ignoring the saved offset\n");
		offset = 0;
	}
	dev_info(&pdev->dev, "counter %u offset %u\n", secs, offset);

	rtc = devm_rtc_allocate_device(&pdev->dev);
	if (IS_ERR(rtc)) {
		ret = PTR_ERR(rtc);
		goto fail;
	}
	rtc->ops = &nt545rtc_ops;
	rtc->range_max = U32_MAX;
	clear_bit(RTC_FEATURE_ALARM, rtc->features);
	ret = devm_rtc_register_device(rtc);
	if (!ret)
		return 0;
fail:
	map = NULL;
	return ret;
}

static const struct of_device_id nt545rtc_match[] = {
	{ .compatible = "qcom,pm8941-rtc" },
	{ }
};

static struct platform_driver nt545rtc_driver = {
	.probe = nt545rtc_probe,
	.driver = {
		.name = "nt545rtc",
		.of_match_table = nt545rtc_match,
	},
};

static int __init nt545rtc_init(void)
{
	if (!of_machine_is_compatible("samsung,nt545xla"))
		return -ENODEV;
	return platform_driver_register(&nt545rtc_driver);
}
module_init(nt545rtc_init);

static void __exit nt545rtc_exit(void)
{
	platform_driver_unregister(&nt545rtc_driver);
}
module_exit(nt545rtc_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("NT545XLA real-time clock, read-only PMIC counter");
