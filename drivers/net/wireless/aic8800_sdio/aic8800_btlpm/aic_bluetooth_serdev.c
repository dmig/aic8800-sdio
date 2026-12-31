// SPDX-License-Identifier: GPL-2.0
/*
 * AIC8800 Bluetooth H4 UART support for the Transpeed 8K618-T.
 *
 * The AIC BSP owns shared Wi-Fi/Bluetooth power and SDIO firmware setup.
 * The HCI UART core owns the UART and H4 framing after registration.
 */

#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/property.h>
#include <linux/serdev.h>

#include "aic_bsp_export.h"
#include "../aic8800_fdrv/aic_wifi_ready.h"
#include "hci_uart.h"

#define AIC_BT_UART_SPEED 1500000

struct aic_bluetooth {
	struct hci_uart hu;
	struct gpio_desc *device_wake;
	struct gpio_desc *reset;
	bool power_vote;
	bool reset_output;
};

static void aic_bluetooth_release(struct aic_bluetooth *bt)
{
	if (bt->device_wake)
		gpiod_set_value_cansleep(bt->device_wake, 0);
	/* PG19 resets Bluetooth only; Wi-Fi has its separate PG18 reset. */
	if (bt->reset_output)
		gpiod_set_value_cansleep(bt->reset, 1);

	if (bt->power_vote) {
		int ret;

		ret = aicbsp_set_subsys(AIC_BLUETOOTH, AIC_PWR_OFF);
		if (ret < 0)
			dev_err(&bt->hu.serdev->dev,
				"Failed to release Bluetooth power vote: %d\n", ret);
		bt->power_vote = false;
	}
}

static int aic_bluetooth_probe(struct serdev_device *serdev)
{
	struct device *dev = &serdev->dev;
	struct aic_bluetooth *bt;
	u32 speed;
	int ret;

	bt = devm_kzalloc(dev, sizeof(*bt), GFP_KERNEL);
	if (!bt)
		return -ENOMEM;
	bt->hu.serdev = serdev;

	ret = device_property_read_u32(dev, "max-speed", &speed);
	if (ret)
		return dev_err_probe(dev, ret, "Missing max-speed\n");
	if (speed != AIC_BT_UART_SPEED)
		return dev_err_probe(dev, -EINVAL,
				     "Unsupported UART speed %u\n", speed);

	bt->device_wake = devm_gpiod_get(dev, "device-wake", GPIOD_ASIS);
	if (IS_ERR(bt->device_wake))
		return dev_err_probe(dev, PTR_ERR(bt->device_wake),
				     "Failed to get device-wake GPIO\n");

	bt->reset = devm_gpiod_get(dev, "reset", GPIOD_ASIS);
	if (IS_ERR(bt->reset))
		return dev_err_probe(dev, PTR_ERR(bt->reset),
				     "Failed to get reset GPIO\n");

	/*
	 * The module import holds aic8800_fdrv in memory and loads it before
	 * this module. Its init waits for the SDIO firmware and Wi-Fi driver.
	 */
	if (!aicwf_wifi_ready())
		return dev_err_probe(dev, -ENODEV,
				     "AIC SDIO firmware driver is not ready\n");

	ret = aicbsp_set_subsys(AIC_BLUETOOTH, AIC_PWR_ON);
	if (ret < 0)
		return dev_err_probe(dev, -EIO,
				     "Failed to acquire Bluetooth power vote\n");
	bt->power_vote = true;

	/* Match the tested userspace sequence: release reset and assert wake. */
	ret = gpiod_direction_output(bt->device_wake, 1);
	if (ret)
		goto err_power;

	ret = gpiod_direction_output(bt->reset, 0);
	if (ret)
		goto err_power;
	bt->reset_output = true;

	usleep_range(10000, 12000);

	bt->hu.init_speed = speed;
	serdev_device_set_drvdata(serdev, &bt->hu);

	ret = hci_uart_register_h4_device(&bt->hu);
	if (ret)
		goto err_power;

	dev_info(dev, "AIC Bluetooth H4 UART registered at %u baud\n", speed);
	return 0;

err_power:
	aic_bluetooth_release(bt);
	return dev_err_probe(dev, ret, "Bluetooth initialization failed\n");
}

static void aic_bluetooth_remove(struct serdev_device *serdev)
{
	struct hci_uart *hu = serdev_device_get_drvdata(serdev);
	struct aic_bluetooth *bt =
		container_of(hu, struct aic_bluetooth, hu);

	hci_uart_unregister_device(hu);
	aic_bluetooth_release(bt);
}

static const struct of_device_id aic_bluetooth_of_match[] = {
	{ .compatible = "aic,aic8801-bt" },
	{ }
};
MODULE_DEVICE_TABLE(of, aic_bluetooth_of_match);

static struct serdev_device_driver aic_bluetooth_driver = {
	.probe = aic_bluetooth_probe,
	.remove = aic_bluetooth_remove,
	.driver = {
		.name = "aic8801-bt",
		.of_match_table = aic_bluetooth_of_match,
	},
};
module_serdev_device_driver(aic_bluetooth_driver);

MODULE_DESCRIPTION("AIC8800 Bluetooth H4 UART serdev driver");
MODULE_AUTHOR("OpenAI");
MODULE_LICENSE("GPL");
