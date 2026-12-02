/*
 * cfg_push: beam configuration send state machine (see cfg_push.h).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>

#include <string.h>

#include "app_cfg.h"
#include "cfg_push.h"
#include "ui_dash.h"

#define ACK_TIMEOUT_MS       CONFIG_ACK_TIMEOUT_MS
#define AUTO_RETRIES         CONFIG_AUTO_RETRIES
#define RETRY_GAP_MS         20
#define COALESCE_MS          50

/* Beam configuration for all TRMs, hardcoded for now (later from C&DH). */
static const uint8_t beam_cfg[CFG_DATA_LEN] = {
    0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
};

static atomic_t cfg_busy;
static atomic_t cur_seq;
static atomic_t ack_mask;
static atomic_t cfg_t0;
static atomic_t btn_flag;
static atomic_t retry_req_mask;
static atomic_t acked_seq[MAX_TRM + 1];
static atomic_t ack_ms[MAX_TRM + 1];

static uint8_t seq_counter;

static K_SEM_DEFINE(trigger_sem, 0, 1);
static K_SEM_DEFINE(ack_sem, 0, K_SEM_MAX_LIMIT);

K_THREAD_STACK_DEFINE(cfg_stack, 2048);
static struct k_thread cfg_thr;

/* ---------------- Inputs from the receive path ------------------------- */

void cfg_push_on_ack(unsigned int node, const uint8_t *data, uint8_t len, uint32_t rx_ms)
{
    uint8_t seq;
    uint8_t crc;

    if (len != ACK_LEN) {
        return;
    }

    seq = data[0];
    crc = data[2];

    /* Check that the payload identifies the same node as the CAN ID. */
    if (data[1] != node) {
        uint8_t v[2] = { seq, crc };
        ui_post(UI_BAD_ACK, (uint8_t)node, v, sizeof(v));
        return;
    }

    if ((atomic_get(&cur_seq) == seq) &&
        (crc == proto_crc8(beam_cfg, CFG_DATA_LEN))) {

        atomic_or(&ack_mask, NODE_BIT(node));

        atomic_set(&acked_seq[node], seq);

        atomic_set(&ack_ms[node],
                   (atomic_val_t)(rx_ms - (uint32_t)atomic_get(&cfg_t0)));

        k_sem_give(&ack_sem);
    } else {
        uint8_t v[2] = { seq, crc };
        ui_post(UI_BAD_ACK, (uint8_t)node, v, sizeof(v));
    }
}

void cfg_push_on_button(unsigned int node)
{
    atomic_or(&retry_req_mask, NODE_BIT(node));

    ui_post(UI_BTN, (uint8_t)node, NULL, 0);

    k_sem_give(&trigger_sem);
}

void cfg_push_request_all(void)
{
    atomic_set(&btn_flag, 1);
    k_sem_give(&trigger_sem);
}

bool cfg_push_busy(void)
{
    return atomic_get(&cfg_busy) != 0;
}

uint8_t cfg_push_cur_seq(void)
{
    return (uint8_t)atomic_get(&cur_seq);
}

uint32_t cfg_push_acked_seq(unsigned int node)
{
    return (uint32_t)atomic_get(&acked_seq[node]);
}

/* ---------------- Configuration send state machine -------------------- */

static void report_config(uint32_t target,
                          uint32_t acked,
                          srv_com_ret_t last_err,
                          uint8_t seq)
{
    char got_s[64];
    char miss_s[64];
    char line[96];

    uint32_t got = acked & target;
    uint32_t miss = target & ~acked;

    ui_list_str(got, got_s, sizeof(got_s));
    ui_list_str(miss, miss_s, sizeof(miss_s));

    if (miss == 0U) {
        if (target == ALL_MASK) {
            printk("[CFG seq %u] Config data acknowledged by all "
                   "%u TRMs\n", seq, N_TRM);
        } else {
            printk("[CFG seq %u] Config data acknowledged by "
                   "requested TRMs (%s)\n", seq, got_s);
        }

    } else if (got == 0U) {
        if (last_err != SRV_COM_OK) {
            printk("[CFG seq %u] TRANSMISSION FAILED: srv_com error %d, "
                   "frame not sent. Check wiring, termination and power.\n",
                   seq, (int)last_err);
        } else {
            printk("[CFG seq %u] TRANSMISSION FAILED: no TRM "
                   "acknowledged the config data\n", seq);
        }

    } else {
        printk("[CFG seq %u] PARTIAL: acknowledged by [%s]; "
               "FAILED for [%s]\n", seq, got_s, miss_s);
    }

    for (unsigned int n = 1; n <= N_TRM; n++) {
        if (!(target & NODE_BIT(n))) {
            continue;
        }

        if (acked & NODE_BIT(n)) {
            snprintk(line, sizeof(line),
                     "  TRM %u acknowledged the data (%u ms)",
                     n, (unsigned int)atomic_get(&ack_ms[n]));
        } else {
            snprintk(line, sizeof(line),
                     "  TRM %u FAILED -> press the button on TRM %u "
                     "to request a retry", n, n);
        }

        printk("%s\n", line);
    }

    if (miss != 0U) {
        printk("  (or press the master button to resend to all TRMs)\n");
    }
}

static void send_config(uint32_t target)
{
    uint8_t frame[CFG_FRAME_LEN];
    char list[64];

    uint32_t remaining = target;
    srv_com_ret_t last_err = SRV_COM_OK;
    uint8_t seq;

    if (target == 0U) {
        return;
    }

    if (!atomic_cas(&cfg_busy, 0, 1)) {
        printk("[CFG] Config send already running. Request ignored.\n");
        return;
    }

    seq = ++seq_counter;

    if (seq == 0U) {
        seq = ++seq_counter;
    }

    atomic_set(&cur_seq, seq);
    atomic_set(&ack_mask, 0);

    ui_list_str(target, list, sizeof(list));

    printk("\n[CFG seq %u] Sending beam configuration to: %s\n",
           seq, list);

    for (int attempt = 0;
         attempt <= AUTO_RETRIES && remaining != 0U;
         attempt++) {

        int64_t deadline;

        proto_pack_cfg(frame, seq, (uint8_t)remaining, beam_cfg);

        k_sem_reset(&ack_sem);

        atomic_set(&cfg_t0,
                   (atomic_val_t)k_uptime_get_32());

        last_err = srv_com_send(APP_NET, ID_CFG, frame, CFG_FRAME_LEN);

        if (last_err != SRV_COM_OK) {
            printk("  Attempt %d: send error %d\n",
                   attempt + 1, (int)last_err);

            k_msleep(RETRY_GAP_MS);
            continue;
        }

        deadline = k_uptime_get() + ACK_TIMEOUT_MS;

        while ((remaining &
                ~(uint32_t)atomic_get(&ack_mask)) != 0U) {

            int64_t left = deadline - k_uptime_get();

            if (left <= 0) {
                break;
            }

            (void)k_sem_take(&ack_sem, K_MSEC(left));
        }

        remaining = target &
                    ~(uint32_t)atomic_get(&ack_mask);

        if (remaining != 0U && attempt < AUTO_RETRIES) {
            ui_list_str(remaining, list, sizeof(list));

            printk("  Attempt %d: no ACK from [%s]. "
                   "Retrying only those TRMs.\n",
                   attempt + 1, list);

            k_msleep(RETRY_GAP_MS);
        }
    }

    report_config(target,
                  (uint32_t)atomic_get(&ack_mask),
                  last_err,
                  seq);

    atomic_set(&cfg_busy, 0);
}

static void cfg_thread_fn(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    while (1) {
        uint32_t target = 0;

        k_sem_take(&trigger_sem, K_FOREVER);

        /* Combine requests that arrive close together. */
        k_msleep(COALESCE_MS);

        if (atomic_set(&btn_flag, 0) != 0) {
            target = ALL_MASK;
        }

        target |= (uint32_t)atomic_set(&retry_req_mask, 0)
                  & ALL_MASK;

        if (target != 0U) {
            send_config(target);
        }
    }
}

void cfg_push_init(void)
{
    k_thread_create(&cfg_thr, cfg_stack,
                    K_THREAD_STACK_SIZEOF(cfg_stack),
                    cfg_thread_fn, NULL, NULL, NULL,
                    7, 0, K_NO_WAIT);
}
