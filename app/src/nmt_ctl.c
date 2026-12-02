/*
 * nmt_ctl: NMT wake-up (see nmt_ctl.h).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "app_cfg.h"
#include "nmt_ctl.h"
#include "trm_mgr.h"
#include "ui_dash.h"

/* Resend the wake-up only after the TRM had time to answer with a heartbeat
 * that shows its new state (one TRM period plus one panel period). */
#define WAKE_RETRY_MS        (2U * HEALTH_PERIOD_MS)
#define WAKE_WARN_MS         (6U * HEALTH_PERIOD_MS)
#define WAKE_MAX_TRIES       CONFIG_WAKE_MAX_TRIES

static bool     awake[MAX_TRM + 1];         /* heartbeat showed OPERATIONAL */
static uint32_t wake_tries[MAX_TRM + 1];    /* wake-up frames since PRE-OP */
static bool     wake_warned[MAX_TRM + 1];
static uint32_t wake_ms[MAX_TRM + 1];       /* when the last one was sent */
static uint32_t last_gaps[MAX_TRM + 1];     /* hb_gaps seen at the last cycle */

/* NMT wake-up: every ONLINE TRM that still reports PRE-OPERATIONAL
 * gets NMT START. A TRM that restarts shows PRE-OP again and is
 * woken again; a lost wake-up frame is repeated. */
void nmt_ctl_step(uint32_t heard, uint32_t now)
{
    uint32_t need = 0;

    for (unsigned int n = 1; n <= N_TRM; n++) {
        struct trm_data d;
        uint32_t bit = NODE_BIT(n);

        if (!(heard & bit)) {
            /* a TRM that returns after a loss is a new episode */
            awake[n] = false;
            wake_tries[n] = 0U;
            wake_warned[n] = false;
            continue;
        }

        trm_mgr_snapshot(n, &d);

        /* A gap in the heartbeat while the TRM reports PRE-OP means it
         * restarted (a reset is quicker than a LOST, and the heartbeat
         * has no counter). That is a new episode: wake it once more. */
        bool gap_seen = (d.hb_gaps != last_gaps[n]);

        last_gaps[n] = d.hb_gaps;

        /* Never re-arm while the first START is still in flight: a late
         * heartbeat right after the START must not trigger a second one. */
        if (gap_seen && d.hb[0] == NMT_STATE_PREOP &&
            (awake[n] || wake_tries[n] == 0U ||
             (uint32_t)(now - wake_ms[n]) >= WAKE_WARN_MS)) {
            if (awake[n]) {
                printk("[NMT] TRM %u is back in PRE-OPERATIONAL "
                       "(restarted?)\n", n);
            }
            awake[n] = false;
            wake_tries[n] = 0U;
            wake_warned[n] = false;
        }

        if (d.hb[0] == NMT_STATE_OPERATIONAL) {
            if (!awake[n]) {
                if (wake_tries[n] != 0U) {
                    printk("[NMT] TRM %u is OPERATIONAL (woke up "
                           "after %u wake-up frame%s)\n", n,
                           (unsigned int)wake_tries[n],
                           wake_tries[n] == 1U ? "" : "s");
                } else {
                    printk("[NMT] TRM %u is OPERATIONAL\n", n);
                }
                awake[n] = true;
                wake_tries[n] = 0U;
                wake_warned[n] = false;
            }
        } else if (d.hb[0] == NMT_STATE_PREOP) {
            if (awake[n]) {
                printk("[NMT] TRM %u is back in PRE-OPERATIONAL "
                       "(restarted?)\n", n);
                awake[n] = false;
                wake_tries[n] = 0U;
                wake_warned[n] = false;
            }

            if (wake_tries[n] == 0U) {
                need |= bit;            /* first and normally only START */
            } else if (wake_tries[n] < WAKE_MAX_TRIES &&
                       (uint32_t)(now - wake_ms[n]) >= WAKE_RETRY_MS) {
                need |= bit;            /* optional resend (limit > 1) */
            } else if (!wake_warned[n] &&
                       (uint32_t)(now - wake_ms[n]) >= WAKE_WARN_MS) {
                wake_warned[n] = true;
                printk("[WARNING] TRM %u is still PRE-OPERATIONAL %u ms "
                       "after the wake-up (START sent %u time%s, no "
                       "more will be sent).\n", n, WAKE_WARN_MS,
                       (unsigned int)wake_tries[n],
                       wake_tries[n] == 1U ? "" : "s");
            }
        }
    }

    if (IS_ENABLED(CONFIG_AUTO_WAKEUP) && need != 0U) {
        uint8_t nmt[NMT_LEN];
        bool show = false;
        char list[64];

        if (need == heard && (need & (need - 1U)) != 0U) {
            /* every ONLINE TRM sleeps: one broadcast wakes them all */
            nmt[0] = NMT_CMD_START;
            nmt[1] = NMT_NODE_ALL;
            (void)srv_com_send(APP_NET, ID_NMT, nmt, NMT_LEN);
        } else {
            for (unsigned int n = 1; n <= N_TRM; n++) {
                if (need & NODE_BIT(n)) {
                    nmt[0] = NMT_CMD_START;
                    nmt[1] = (uint8_t)n;
                    (void)srv_com_send(APP_NET, ID_NMT, nmt, NMT_LEN);
                }
            }
        }

        for (unsigned int n = 1; n <= N_TRM; n++) {
            if (need & NODE_BIT(n)) {
                wake_tries[n]++;
                wake_ms[n] = now;
                /* print the first attempts, then only every 10th */
                if (wake_tries[n] <= 3U || (wake_tries[n] % 10U) == 0U) {
                    show = true;
                }
            }
        }

        if (show) {
            ui_list_str(need, list, sizeof(list));
            printk("[NMT] Wake-up (START, CAN ID 0x%03X) sent to: %s\n",
                   ID_NMT, list);
        }
    }
}
