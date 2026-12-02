/*
 * trm_mgr: TRM table of the panel (see trm_mgr.h).
 *
 * srv_com keeps only the LATEST frame of each message per node, so a poll
 * thread watches the frame counter (rec.count) of every entry: a changed
 * counter is a new frame. The poll runs every POLL_MS, far faster than the
 * 500 ms TRM period, so no periodic frame is missed. The reception time
 * comes from the driver (rec.rx_time_ms), not from the poll time.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <string.h>

#include "app_cfg.h"
#include "trm_mgr.h"
#include "cfg_push.h"
#include "ui_dash.h"

#define POLL_MS 5U      /* ack must be seen well inside ACK_TIMEOUT_MS */

static struct trm_data trm[MAX_TRM + 1];
static struct k_spinlock trm_lock;

/* Last frame counter handled, per message and node */
static uint32_t last_count[SRV_COM_RX_COUNT][MAX_TRM + 1];

/* Config sequence check state */
static uint8_t warned_seq[MAX_TRM + 1];
static uint8_t seq_mismatch[MAX_TRM + 1];

K_THREAD_STACK_DEFINE(poll_stack, 2048);
static struct k_thread poll_thr;

/* Copy one TRM's data under the lock. */
void trm_mgr_snapshot(unsigned int n, struct trm_data *out)
{
    k_spinlock_key_t key = k_spin_lock(&trm_lock);

    *out = trm[n];
    k_spin_unlock(&trm_lock, key);
}

bool trm_mgr_fresh(uint8_t seen_bit, const struct trm_data *d, uint32_t t, uint32_t now)
{
    /* "now" is read before the data is copied, so a frame that arrives in
     * between is newer than "now": the age is then negative and still fresh.
     * (An unsigned subtraction would wrap and report it as stale.) */
    int32_t age = (int32_t)(now - t);

    return (d->seen & seen_bit) && age <= (int32_t)HB_TIMEOUT_MS;
}

uint32_t trm_mgr_heard(uint32_t now)
{
    uint32_t heard = 0U;

    for (unsigned int n = 1; n <= N_TRM; n++) {
        struct trm_data d;

        trm_mgr_snapshot(n, &d);

        if (trm_mgr_fresh(SEEN_HB, &d, d.t_hb, now)) {
            heard |= NODE_BIT(n);
        }
    }

    return heard;
}

/* ---------------- Frame handlers (poll thread, never print) ------------ */

static void handle_health(const srv_com_rx_rec_t *r, unsigned int node)
{
    k_spinlock_key_t key;
    uint32_t cnt;

    if (r->len != TRM_HEALTH_LEN || r->data[0] != node) {
        return;
    }

    key = k_spin_lock(&trm_lock);

    /* End-to-end check of the 16 byte payload */
    if (proto_crc8(r->data, TRM_HEALTH_LEN - 1U) != r->data[TRM_HEALTH_LEN - 1U]) {
        trm[node].h_crc_bad++;
        k_spin_unlock(&trm_lock, key);
        return;
    }

    /* Frame counter: a jump forward means frames were lost. A counter that
     * restarts at a lower value is a TRM restart and only resynchronises. */
    cnt = proto_get_u32le(&r->data[8]);
    if ((trm[node].seen & SEEN_HEALTH) && cnt > trm[node].h_cnt_last) {
        trm[node].h_lost += cnt - trm[node].h_cnt_last - 1U;
    }
    trm[node].h_cnt_last = cnt;

    memcpy(trm[node].health, r->data, TRM_HEALTH_LEN);
    trm[node].t_health = r->rx_time_ms;
    trm[node].n_health++;
    trm[node].seen |= SEEN_HEALTH;
    k_spin_unlock(&trm_lock, key);
}

static void handle_status(const srv_com_rx_rec_t *r, unsigned int node)
{
    k_spinlock_key_t key;

    if (r->len != TRM_STATUS_LEN || r->data[0] != node) {
        return;
    }

    key = k_spin_lock(&trm_lock);
    memcpy(trm[node].status, r->data, TRM_STATUS_LEN);
    trm[node].t_status = r->rx_time_ms;
    trm[node].n_status++;
    trm[node].seen |= SEEN_STATUS;
    k_spin_unlock(&trm_lock, key);
}

static void handle_heartbeat(const srv_com_rx_rec_t *r, unsigned int node)
{
    k_spinlock_key_t key;
    uint32_t now;

    if (r->len != TRM_HB_LEN) {
        return;
    }

    now = r->rx_time_ms;
    key = k_spin_lock(&trm_lock);

    /* The heartbeat has no counter: count the periods that passed without a
     * heartbeat from the time gap (a gap over 1.5 periods = missed frames). */
    if (trm[node].seen & SEEN_HB) {
        uint32_t dt = now - trm[node].t_hb;

        if (dt > (3U * HEALTH_PERIOD_MS) / 2U) {
            trm[node].hb_missed +=
                (dt + HEALTH_PERIOD_MS / 2U) / HEALTH_PERIOD_MS - 1U;
            trm[node].hb_gaps++;
        }
    }

    memcpy(trm[node].hb, r->data, TRM_HB_LEN);
    trm[node].t_hb = now;
    trm[node].n_hb++;
    trm[node].seen |= SEEN_HB;
    k_spin_unlock(&trm_lock, key);
}

static void handle_btn(const srv_com_rx_rec_t *r, unsigned int node)
{
    if (r->len != BTN_LEN) {
        return;
    }

    /* Check the source node and requested event. */
    if (r->data[0] != node || r->data[1] != BTN_EVT_RETRY) {
        return;
    }

    cfg_push_on_button(node);
}

static void dispatch(srv_com_rx_msg_t msg, unsigned int node, const srv_com_rx_rec_t *r)
{
    switch (msg) {
    case SRV_COM_RX_TRM_HEARTBEAT: handle_heartbeat(r, node); break;
    case SRV_COM_RX_TRM_STATUS:    handle_status(r, node);    break;
    case SRV_COM_RX_TRM_HEALTH:    handle_health(r, node);    break;
    case SRV_COM_RX_TRM_CFG_ACK:   cfg_push_on_ack(node, r->data, r->len, r->rx_time_ms); break;
    case SRV_COM_RX_TRM_BTN:       handle_btn(r, node);       break;
    default: break;
    }
}

static void poll_thread_fn(void *a, void *b, void *c)
{
    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    while (1) {
        for (unsigned int n = 1; n <= N_TRM; n++) {
            for (int m = 0; m < SRV_COM_RX_COUNT; m++) {
                srv_com_rx_rec_t r;

                if (srv_com_get_rx((srv_com_rx_msg_t)m, (uint8_t)n, &r) != SRV_COM_OK ||
                    r.count == last_count[m][n]) {
                    continue;                   /* nothing, or nothing new */
                }

                last_count[m][n] = r.count;
                dispatch((srv_com_rx_msg_t)m, n, &r);
            }
        }

        k_msleep(POLL_MS);
    }
}

/* ---------------- Config sequence check ------------------------------- */

void trm_mgr_check_config(uint32_t heard)
{
    for (unsigned int n = 1; n <= N_TRM; n++) {
        struct trm_data d;
        uint32_t acked_s = cfg_push_acked_seq(n);

        if (!(heard & NODE_BIT(n)) || acked_s == 0U) {
            continue;
        }
        trm_mgr_snapshot(n, &d);
        if ((d.seen & SEEN_STATUS) && d.status[2] != acked_s) {
            /* The TRM status frame is sent every period, so it still
             * shows the old sequence for up to one period after the
             * ACK. Warn only if the mismatch lasts more than one cycle. */
            if (seq_mismatch[n] < 255U) {
                seq_mismatch[n]++;
            }
            if (seq_mismatch[n] >= 3U && warned_seq[n] != d.status[2]) {
                printk("[WARNING] TRM %u holds config sequence %u, "
                       "expected %u (restarted or config lost?)\n",
                       n, d.status[2], acked_s);
                warned_seq[n] = d.status[2];
            }
        } else {
            warned_seq[n] = 0;
            seq_mismatch[n] = 0U;
        }
    }
}

void trm_mgr_init(void)
{
    k_thread_create(&poll_thr, poll_stack,
                    K_THREAD_STACK_SIZEOF(poll_stack),
                    poll_thread_fn, NULL, NULL, NULL,
                    5, 0, K_NO_WAIT);
}
