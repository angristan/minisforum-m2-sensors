// SPDX-License-Identifier: GPL-2.0-only
/* Read-only ACPI EC sensors on the Minisforum M2. */

#include <linux/acpi.h>
#include <linux/dmi.h>
#include <linux/hwmon.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#define M2_EC_MAJOR	0x00
#define M2_EC_MINOR	0x01
#define M2_FAN1_RPM	0x35
#define M2_FAN2_RPM	0x37
#define M2_TEMP		0x70

static int m2_read_rpm(u8 reg, long *val)
{
	u8 high, low, check;
	int ret, i;

	/* The EC updates these big-endian pairs independently of our reads. */
	for (i = 0; i < 3; i++) {
		ret = ec_read(reg, &high);
		if (ret)
			return ret;
		ret = ec_read(reg + 1, &low);
		if (ret)
			return ret;
		ret = ec_read(reg, &check);
		if (ret)
			return ret;
		if (high == check) {
			*val = (high << 8) | low;
			return 0;
		}
	}
	return -EAGAIN;
}

static int m2_read(struct device *dev, enum hwmon_sensor_types type,
		   u32 attr, int channel, long *val)
{
	u8 temp;
	int ret;

	if (type == hwmon_fan && attr == hwmon_fan_input)
		return m2_read_rpm(channel ? M2_FAN2_RPM : M2_FAN1_RPM, val);

	if (type != hwmon_temp || attr != hwmon_temp_input)
		return -EOPNOTSUPP;

	ret = ec_read(M2_TEMP, &temp);
	if (ret)
		return ret;
	*val = temp * 1000;
	return 0;
}

static int m2_read_string(struct device *dev, enum hwmon_sensor_types type,
			  u32 attr, int channel, const char **str)
{
	if (type == hwmon_fan && attr == hwmon_fan_label)
		*str = channel ? "SSD/RAM" : "CPU";
	else if (type == hwmon_temp && attr == hwmon_temp_label)
		*str = "EC";
	else
		return -EOPNOTSUPP;

	return 0;
}

static const struct hwmon_ops m2_ops = {
	.visible = 0444,
	.read = m2_read,
	.read_string = m2_read_string,
};

static const struct hwmon_channel_info * const m2_info[] = {
	HWMON_CHANNEL_INFO(fan, HWMON_F_INPUT | HWMON_F_LABEL,
			   HWMON_F_INPUT | HWMON_F_LABEL),
	HWMON_CHANNEL_INFO(temp, HWMON_T_INPUT | HWMON_T_LABEL),
	NULL
};

static const struct hwmon_chip_info m2_chip = {
	.ops = &m2_ops,
	.info = m2_info,
};

static int __init m2_probe(struct platform_device *pdev)
{
	struct device *hwmon;

	hwmon = devm_hwmon_device_register_with_info(&pdev->dev, "minisforum_m2",
						    NULL, &m2_chip, NULL);
	return PTR_ERR_OR_ZERO(hwmon);
}

static struct platform_driver m2_driver = {
	.driver.name = "minisforum_m2",
};

static struct platform_device *m2_pdev;

static int __init m2_init(void)
{
	u8 major, minor;
	int ret;

	/* The IT5570 register layout is board and firmware specific. */
	if (!dmi_match(DMI_PRODUCT_NAME, "M2") ||
	    !dmi_match(DMI_BOARD_NAME, "PTBNB") ||
	    !dmi_match(DMI_BIOS_VERSION, "PB19V1.14"))
		return -ENODEV;

	ret = ec_read(M2_EC_MAJOR, &major);
	if (ret)
		return ret;
	ret = ec_read(M2_EC_MINOR, &minor);
	if (ret)
		return ret;
	if (major != 1 || minor != 6)
		return -ENODEV;

	m2_pdev = platform_create_bundle(&m2_driver, m2_probe, NULL, 0, NULL, 0);
	return PTR_ERR_OR_ZERO(m2_pdev);
}
module_init(m2_init);

static void __exit m2_exit(void)
{
	platform_device_unregister(m2_pdev);
	platform_driver_unregister(&m2_driver);
}
module_exit(m2_exit);

MODULE_DESCRIPTION("Minisforum M2 fan speeds and EC temperature");
MODULE_LICENSE("GPL");
