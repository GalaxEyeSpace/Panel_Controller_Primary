/*
 * btn: master button with debounce and re-trigger lock-out.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/devicetree.h>

#include "app_cfg.h"
#include "btn.h"
#include "cfg_push.h"

#define DEBOUNCE_MS          50
#define RETRIGGER_LOCKOUT_MS 500

#define HAS_BTN DT_NODE_HAS_STATUS(DT_ALIAS(sw0), okay)

#if HAS_BTN

static const struct gpio_dt_spec btn =
    GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);

static struct gpio_callback btn_cb;
static struct k_work_delayable debounce_work;
static uint32_t last_accept_ms = (uint32_t)(0U - RETRIGGER_LOCKOUT_MS);

static void debounce_fn(struct k_work *w)
{
    uint32_t now = k_uptime_get_32();

    ARG_UNUSED(w);

    if (gpio_pin_get_dt(&btn) <= 0) {
        return;
    }

    if ((uint32_t)(now - last_accept_ms) < RETRIGGER_LOCKOUT_MS) {
        printk("[BUTTON] Press ignored (too soon after last press).\n");
        return;
    }

    if (cfg_push_busy()) {
        printk("[BUTTON] Config send in progress. Press ignored.\n");
        return;
    }

    last_accept_ms = now;

    cfg_push_request_all();
}

static void btn_isr(const struct device *dev,
                    struct gpio_callback *cb,
                    uint32_t pins)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);

    k_work_reschedule(&debounce_work, K_MSEC(DEBOUNCE_MS));
}

bool btn_init(void)
{
    if (!gpio_is_ready_dt(&btn)) {
        return false;
    }

    if (gpio_pin_configure_dt(&btn, GPIO_INPUT) != 0) {
        return false;
    }

    k_work_init_delayable(&debounce_work, debounce_fn);

    gpio_init_callback(&btn_cb, btn_isr, BIT(btn.pin));

    if (gpio_add_callback(btn.port, &btn_cb) != 0) {
        return false;
    }

    return gpio_pin_interrupt_configure_dt(
        &btn, GPIO_INT_EDGE_TO_ACTIVE) == 0;
}

#else

bool btn_init(void)
{
    return false;
}

#endif
