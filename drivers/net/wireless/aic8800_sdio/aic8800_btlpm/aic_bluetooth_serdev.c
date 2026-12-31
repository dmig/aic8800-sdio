// SPDX-License-Identifier: GPL-2.0
/*
 * AIC8800 Bluetooth H4 UART support for the Transpeed 8K618-T.
 *
 * The AIC BSP owns shared Wi-Fi/Bluetooth power and SDIO firmware setup.
 * The HCI UART core owns the UART and H4 framing after registration.
 */

#include <linux/atomic.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/errno.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/ktime.h>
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
	struct gpio_desc *host_wake;
	struct gpio_desc *reset;
	int host_wake_irq;
	atomic64_t host_wake_edges;
	atomic64_t host_wake_asserted;
	atomic64_t host_wake_deasserted;
	atomic_t host_wake_last_level;
	atomic64_t host_wake_last_ns;
	bool power_vote;
	bool host_wake_irq_requested;
	bool reset_output;
};

static irqreturn_t aic_bluetooth_host_wake_irq(int irq, void *data)
{
	struct aic_bluetooth *bt = data;
	int level;

	level = gpiod_get_value_cansleep(bt->host_wake);
	if (level < 0) {
		dev_err_ratelimited(&bt->hu.serdev->dev,
				    "Failed to sample host-wake GPIO: %d\n", level);
		return IRQ_HANDLED;
	}

	atomic64_inc(&bt->host_wake_edges);
	if (level)
		atomic64_inc(&bt->host_wake_asserted);
	else
		atomic64_inc(&bt->host_wake_deasserted);
	atomic_set(&bt->host_wake_last_level, level);
	atomic64_set(&bt->host_wake_last_ns, ktime_get_ns());

	return IRQ_HANDLED;
}

static ssize_t host_wake_stats_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct hci_uart *hu = dev_get_drvdata(dev);
	struct aic_bluetooth *bt = container_of(hu, struct aic_bluetooth, hu);

	return sysfs_emit(buf,
			  "edges=%lld active=%lld inactive=%lld last=%d ns=%lld\n",
			  (long long)atomic64_read(&bt->host_wake_edges),
			  (long long)atomic64_read(&bt->host_wake_asserted),
			  (long long)atomic64_read(&bt->host_wake_deasserted),
			  atomic_read(&bt->host_wake_last_level),
			  (long long)atomic64_read(&bt->host_wake_last_ns));
}
static DEVICE_ATTR_RO(host_wake_stats);

static struct attribute *aic_bluetooth_attrs[] = {
	&dev_attr_host_wake_stats.attr,
	NULL,
};

static const struct attribute_group aic_bluetooth_attr_group = {
	.attrs = aic_bluetooth_attrs,
};

static void aic_bluetooth_release(struct aic_bluetooth *bt)
{
	if (bt->host_wake_irq_requested) {
		free_irq(bt->host_wake_irq, bt);
		bt->host_wake_irq_requested = false;
	}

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

	bt->host_wake = devm_gpiod_get_optional(dev, "host-wake", GPIOD_IN);
	if (IS_ERR(bt->host_wake))
		return dev_err_probe(dev, PTR_ERR(bt->host_wake),
				     "Failed to get host-wake GPIO\n");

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
	if (bt->host_wake) {
		int level;

		atomic64_set(&bt->host_wake_edges, 0);
		atomic64_set(&bt->host_wake_asserted, 0);
		atomic64_set(&bt->host_wake_deasserted, 0);
		atomic64_set(&bt->host_wake_last_ns, 0);

		level = gpiod_get_value_cansleep(bt->host_wake);
		if (level < 0) {
			ret = level;
			goto err_power;
		}
		atomic_set(&bt->host_wake_last_level, level);

		bt->host_wake_irq = gpiod_to_irq(bt->host_wake);
		if (bt->host_wake_irq < 0) {
			ret = bt->host_wake_irq;
			goto err_power;
		}

		ret = request_threaded_irq(bt->host_wake_irq, NULL,
					   aic_bluetooth_host_wake_irq,
					   IRQF_TRIGGER_RISING |
					   IRQF_TRIGGER_FALLING |
				   IRQF_ONESHOT, dev_name(dev), bt);
		if (ret)
			goto err_power;
		bt->host_wake_irq_requested = true;

		ret = devm_device_add_group(dev, &aic_bluetooth_attr_group);
		if (ret)
			goto err_power;

		dev_info(dev,
			 "host-wake observation armed on IRQ %d, initial logical level %d\n",
			 bt->host_wake_irq, level);
	}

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
