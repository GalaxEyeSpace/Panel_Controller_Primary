/*
 * link_mon: link supervision (see link_mon.h).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>

#include "app_cfg.h"
#include "link_mon.h"
#include "trm_mgr.h"
#include "nmt_ctl.h"
#include "cfg_push.h"
#include "ui_dash.h"

#define STATUS_PRINT_MS      5000

/* TRMs send their first heartbeat shortly after boot, staggered across one
 * period. Give all TRMs time to report before the first evaluation. */
#define HEALTH_STARTUP_GRACE_MS (HEALTH_PERIOD_MS + 100U)

static bool bus_failed;                 /* written by the cycle thread only */

K_THREAD_STACK_DEFINE(cycle_stack, 2048);
static struct k_thread cycle_thr;

bool link_mon_bus_failed(void)
{
    return bus_failed;
}

static void cycle_thread_fn(void *a, void *b, void *c)
{
    uint32_t prev_heard = 0;
    uint32_t last_reported_heard = UINT32_MAX;
    uint32_t ever_online = 0;       /* TRMs that were ONLINE at least once */
    bool last_bus_failed = false;
    bool last_reported_bus = false;
    uint32_t last_summary_ms = 0U;
    uint8_t cycle = 0U;

    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    /* Allow the TRMs to send their first staggered frames. */
    k_msleep(HEALTH_STARTUP_GRACE_MS);

    while (1) {
        uint32_t now = k_uptime_get_32();
        uint32_t heard;

        /* ONLINE = heartbeat received within the timeout */
        heard = trm_mgr_heard(now);

        ever_online |= heard;

        /* Report every change of a TRM's link at once */
        for (unsigned int n = 1; n <= N_TRM; n++) {
            uint32_t bit = NODE_BIT(n);

            if ((heard & bit) && !(prev_heard & bit)) {
                printk("[HEARTBEAT] TRM %u ONLINE\n", n);
            } else if (!(heard & bit) && (prev_heard & bit)) {
                printk("[WARNING] TRM %u HEARTBEAT LOST (nothing for "
                       "more than %u ms)\n", n, HB_TIMEOUT_MS);
            }
        }

        if (heard == ALL_MASK && prev_heard != ALL_MASK) {
            printk("[HEARTBEAT] All %u TRMs are sending a heartbeat.\n", N_TRM);
        }
        prev_heard = heard;

        /* Bus failure: every TRM that was online before is silent now.
         * Needs at least one TRM seen before, so a cold start is no failure. */
        bus_failed = (ever_online != 0U) && (heard == 0U);

        if (bus_failed != last_bus_failed) {
            if (bus_failed) {
                printk("[BUS] CAN-A FAILURE: no heartbeat from any TRM for "
                       "%u missed heartbeats (%u ms).\n",
                       HB_MISS_LIMIT, HB_TIMEOUT_MS);
                /* TODO: switch communication to CAN-R here (redundancy task). */
            } else {
                printk("[BUS] CAN-A recovered: heartbeats are back.\n");
            }
            last_bus_failed = bus_failed;
        }

        nmt_ctl_step(heard, now);
        trm_mgr_check_config(heard);

        /* Dashboard: on change, every 5 s, or every period if verbose */
        if (IS_ENABLED(CONFIG_APP_VERBOSE_HEALTH) ||
            heard != last_reported_heard ||
            bus_failed != last_reported_bus ||
            (now - last_summary_ms) >= STATUS_PRINT_MS) {

            ui_dash_print(heard, bus_failed);

            last_reported_heard = heard;
            last_reported_bus = bus_failed;
            last_summary_ms = now;
        }

        /* Tell the TRMs who is being heard (srv_com sends it every period) */
        {
            uint8_t st[STATUS_LEN];

            st[0] = cycle++;
            st[1] = (uint8_t)heard;
            st[2] = cfg_push_cur_seq();

            (void)srv_com_set_tx_data(SRV_COM_TX_MASTER_STATUS, st, STATUS_LEN);
        }

        k_msleep(HEALTH_PERIOD_MS);
    }
}

void link_mon_housekeeping(void)
{
    static int64_t next_print;
    srv_com_bus_status_t st;

    if (next_print == 0) {
        next_print = k_uptime_get() + STATUS_PRINT_MS;
    }

    if (srv_com_get_bus_status(APP_NET, SRV_BUS_PRIMARY, &st) == SRV_COM_OK &&
        st.state == 3U) {

        printk("[CAN-FD] BUS-OFF detected. Recovering...\n");
        (void)srv_com_recover(APP_NET, 1000);
    }

    if (k_uptime_get() >= next_print) {
        next_print += STATUS_PRINT_MS;

        if (srv_com_get_bus_status(APP_NET, SRV_BUS_PRIMARY, &st) == SRV_COM_OK) {
            printk("[CAN-FD] State: %s | TEC: %u | REC: %u | "
                   "TX OK: %u | TX Failed: %u | "
                   "RX OK: %u | RX Dropped: %u | "
                   "UI Dropped: %u\n",
                   ui_state_str(st.state),
                   st.tec, st.rec,
                   st.tx_ok, st.tx_failed,
                   st.rx_ok, st.rx_dropped,
                   ui_dash_dropped());
        }

        /* CAN-R (listen-only for now): shows whether frames arrive there */
        if (srv_com_get_bus_status(APP_NET, SRV_BUS_REDUNDANT, &st) == SRV_COM_OK) {
            printk("[CAN-R] State: %s | TEC: %u | REC: %u | RX OK: %u | RX Dropped: %u\n",
                   ui_state_str(st.state), st.tec, st.rec, st.rx_ok, st.rx_dropped);
        }
    }
}

void link_mon_init(void)
{
    k_thread_create(&cycle_thr, cycle_stack,
                    K_THREAD_STACK_SIZEOF(cycle_stack),
                    cycle_thread_fn, NULL, NULL, NULL,
                    8, 0, K_NO_WAIT);
}
