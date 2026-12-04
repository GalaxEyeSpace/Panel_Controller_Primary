/*
 * srv_nmt: tells which TRMs have failed, as one 32-bit mask.
 *
 *   bit 0 = TRM1, bit 1 = TRM2, bit 2 = TRM3 ... bit 31 = TRM32
 *   bit = 1 -> TRM failed,  bit = 0 -> TRM healthy
 *
 *   TRM1 failed            -> 00000000000000000000000000000001
 *   TRM4 failed            -> 00000000000000000000000000001000
 *   TRM5 failed            -> 00000000000000000000000000010000
 *   TRM14 and TRM18 failed -> 00000000000000100010000000000000
 *
 * A TRM is "failed" when its HEARTBEAT has not arrived for NMT_TIMEOUT_MS.
 * Health and status frames are not looked at.
 * If NMT_BUS_FAIL_PERCENT of all TRMs (50 percent) or more are failed, it is a
 * BUS FAILURE.
 * The monitor starts by itself at boot (SYS_INIT), so nothing has to be
 * called from the application. It only reads, nothing is sent from here.
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/printk.h>

#include "srv_com.h"
#include "srv_nmt.h"

#define NMT_NODES        CONFIG_TRM_COUNT   /* TRMs monitored: TRM1 .. TRMn      */
#define NMT_MISS_LIMIT   3U                 /* missed heartbeats = failure       */
#define NMT_PERIOD_MS    500U               /* TRM sends a heartbeat every 500 ms */
#define NMT_TIMEOUT_MS   (NMT_MISS_LIMIT * NMT_PERIOD_MS)   /* 1500 ms           */
#define NMT_CHECK_MS     100U               /* how often the mask is refreshed   */
#define NMT_BUS_ERR_WINDOW_MS 3000U         /* how long a panel CAN error counts as the reason */
#define NMT_BUS_FAIL_PERCENT 50U            /* this share of failed TRMs = bus failure */

static volatile uint32_t failed_mask;       /* the 32-bit variable */
static volatile bool bus_failed;            /* true while 50 percent or more of the TRMs are failed */
static uint32_t start_ms;                   /* when monitoring really started */

/* Panel CAN errors, remembered for a while. A TRM is declared failed about
 * 1.5 s after the cable problem started, and by then the panel CAN state may
 * have changed again (for example after a bus-off recovery). So the reason must
 * not depend on the state at that single moment. */
static bool bus_err_seen;                   /* an error was seen at least once      */
static uint32_t bus_err_until;              /* errors count as the reason until this time */
static srv_com_bus_status_t bus_err_snap;   /* panel CAN status at the last error   */
static bool bus_primed;                     /* counters below are valid             */
static uint32_t prev_tx_failed;
static uint32_t prev_bus_off;

K_THREAD_STACK_DEFINE(nmt_stack, 2048);
static struct k_thread nmt_thr;

/* Look at the panel CAN every cycle. An error is: the CAN controller is not
 * ACTIVE, a frame of the panel failed to send, or a bus-off happened. The last
 * error and its time are kept for the failure reason. */
static void nmt_watch_bus(uint32_t now_ms)
{
    srv_com_bus_status_t bus;
    bool error;

    if (srv_com_get_bus_status(SRV_NET_B, SRV_BUS_PRIMARY, &bus) != SRV_COM_OK) {
        return;
    }

    error = (bus.state != 0U);
    if (bus_primed) {                       /* the counters only count from the first look */
        error = error || (bus.tx_failed > prev_tx_failed) ||
                (bus.bus_off_events > prev_bus_off);
    }

    if (error) {
        bus_err_seen = true;
        bus_err_until = now_ms + NMT_BUS_ERR_WINDOW_MS;
        bus_err_snap = bus;
    }

    prev_tx_failed = bus.tx_failed;
    prev_bus_off = bus.bus_off_events;
    bus_primed = true;
}

/* Rebuild the mask from scratch: set the bit of every TRM whose heartbeat
 * is missing. Returns false while srv_com is not initialised yet. */
static bool nmt_update(uint32_t now_ms)
{
    srv_com_rx_rec_t rec;
    uint32_t mask = 0U;

    /* srv_com is started later by the application. Until then nothing can be
     * received, so keep restarting the timer instead of reporting failures. */
    if (srv_com_get_rx(SRV_COM_RX_TRM_HEARTBEAT, 1U, &rec) == SRV_COM_ERR_NOT_INIT) {
        start_ms = now_ms;
        return false;
    }

    nmt_watch_bus(now_ms);

    for (uint8_t n = 1U; n <= NMT_NODES; n++) {
        uint32_t last = start_ms;           /* never heard: count from start */

        /* time of the last heartbeat of TRM n, if there is one */
        if (srv_com_get_rx(SRV_COM_RX_TRM_HEARTBEAT, n, &rec) == SRV_COM_OK) {
            last = rec.rx_time_ms;
        }

        if ((int32_t)(now_ms - last) >= (int32_t)NMT_TIMEOUT_MS) {
            mask |= (1UL << (n - 1U));      /* TRM n -> bit (n-1) */
        }
    }

    failed_mask = mask;                     /* a bit clears again when the heartbeat returns */
    return true;
}

/* Print the mask as 32 bits, bit 31 on the left, bit 0 (TRM1) on the right */
static void nmt_print(uint32_t mask)
{
    char bits[33];

    for (int i = 0; i < 32; i++) {
        bits[i] = (mask & (1UL << (31 - i))) ? '1' : '0';
    }
    bits[32] = '\0';

    printk("[NMT] failed mask: %s (0x%08X)\n", bits, mask);
}

uint32_t srv_nmt_get_failed_mask(void)
{
    return failed_mask;
}

bool srv_nmt_bus_failed(void)
{
    return bus_failed;
}

/* Name of the panel CAN controller state (0 active ... 4 stopped) */
static const char *bus_state_name(uint8_t state)
{
    switch (state) {
    case 0:  return "ACTIVE";
    case 1:  return "WARNING";
    case 2:  return "PASSIVE";
    case 3:  return "BUS-OFF";
    default: return "STOPPED";
    }
}

/* Write the log lines for the TRMs that failed since the last check, and
 * declare or clear the bus failure. "old" is the mask of the last check. */
static void nmt_report(uint32_t mask, uint32_t old)
{
    /* panel CAN had errors in the last NMT_BUS_ERR_WINDOW_MS */
    bool bus_error = bus_err_seen && ((int32_t)(bus_err_until - k_uptime_get_32()) > 0);
    uint32_t newly_failed = mask & ~old;
    unsigned int failed_count = __builtin_popcount(mask);

    /* One line for every TRM that has just failed, with the reason.
     * The reason comes from the panel's own CAN errors (see nmt_watch_bus):
     *  - the panel had bus errors recently -> the bus itself is faulty
     *  - the panel had none                -> only that TRM is lost (others still answer) */
    for (uint8_t n = 1U; n <= NMT_NODES; n++) {
        if (!(newly_failed & (1UL << (n - 1U)))) {
            continue;
        }

        if (bus_error) {
            printk("[NMT] TRM %u FAILED: no heartbeat for %u ms. Reason: CAN bus fault, "
                   "panel CAN had errors (last seen: %s, TEC %u, REC %u). "
                   "CAN_H or CAN_L open or shorted, or no TRM powered.\n",
                   n, NMT_TIMEOUT_MS, bus_state_name(bus_err_snap.state),
                   bus_err_snap.tec, bus_err_snap.rec);
        } else {
            printk("[NMT] TRM %u FAILED: no heartbeat for %u ms. Reason: panel CAN had no "
                   "errors. Only this TRM is lost (TRM power or reset, "
                   "or its own CAN connection).\n",
                   n, NMT_TIMEOUT_MS);
        }
    }

    /* Bus failure: 50 percent or more of all TRMs failed at the same time
     * (5 TRMs: 3 failed, 4 TRMs: 2 failed) */
    bool bus_down = (failed_count * 100U >= NMT_NODES * NMT_BUS_FAIL_PERCENT);

    if (bus_down && !bus_failed) {
        bus_failed = true;
        printk("[NMT] BUS FAILURE: %u of %u TRMs failed (%u percent or more).\n",
               failed_count, NMT_NODES, NMT_BUS_FAIL_PERCENT);
    } else if (!bus_down) {
        bus_failed = false;                 /* below 50 percent again */
    }
}

static void nmt_thread_fn(void *a, void *b, void *c)
{
    uint32_t old = 0U;                      /* mask at the last change */
    bool first = true;                      /* forces one print of the first value */

    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    while (1) {
        if (nmt_update(k_uptime_get_32()) && (first || failed_mask != old)) {
            uint32_t mask = failed_mask;    /* print only when the value changes */

            nmt_report(mask, old);          /* which TRM failed and why */
            nmt_print(mask);                /* the 32-bit variable */
            old = mask;
            first = false;
        }
        k_msleep(NMT_CHECK_MS);
    }
}

/* Runs once at boot, starts the monitor thread */
static int nmt_start(void)
{
    start_ms = k_uptime_get_32();

    k_thread_create(&nmt_thr, nmt_stack, K_THREAD_STACK_SIZEOF(nmt_stack),
                    nmt_thread_fn, NULL, NULL, NULL, 6, 0, K_NO_WAIT);
    return 0;
}

SYS_INIT(nmt_start, APPLICATION, 90);
