/*
 * Panel_Controller_Primary - starter application
 * Board: ATSAMV71-XULT (SAM V71 Xplained Ultra)
 *
 * Blinks LED0 and prints a message on the EDBG virtual COM port (115200 8N1).
 */

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/sys/printk.h>

#define BLINK_PERIOD_MS 500

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);

int main(void)
{
	uint32_t count = 0;

	if (!gpio_is_ready_dt(&led)) {
		printk("LED device not ready\n");
		return 0;
	}

	if (gpio_pin_configure_dt(&led, GPIO_OUTPUT_ACTIVE) < 0) {
		printk("Failed to configure LED\n");
		return 0;
	}

	printk("Panel_Controller_Primary started on %s\n", CONFIG_BOARD_TARGET);

	while (1) {
		gpio_pin_toggle_dt(&led);
		printk("blink %u\n", count++);
		k_msleep(BLINK_PERIOD_MS);
	}

	return 0;
}
