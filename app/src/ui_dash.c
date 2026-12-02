/*
 * ui_dash: ui thread (prints events) and the TRM status table.
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>

#include <string.h>

#include "app_cfg.h"
#include "ui_dash.h"
#include "trm_mgr.h"

static atomic_t ui_dropped;

struct ui_evt {
    uint8_t type;
    uint8_t node;
    uint8_t v[6];
};

K_MSGQ_DEFINE(ui_q, sizeof(struct ui_evt), 32, 4);

K_THREAD_STACK_DEFINE(ui_stack, 2048);
static struct k_thread ui_thr;

void ui_post(uint8_t type, uint8_t node, const uint8_t *v, uint8_t n)
{
    struct ui_evt e = {
        .type = type,
        .node = node
    };

    if (v != NULL) {
        memcpy(e.v, v, n > sizeof(e.v) ? sizeof(e.v) : n);
    }

    if (k_msgq_put(&ui_q, &e, K_NO_WAIT) != 0) {
        atomic_inc(&ui_dropped);
    }
}

uint32_t ui_dash_dropped(void)
{
    return (uint32_t)atomic_get(&ui_dropped);
}

const char *ui_state_str(uint8_t s)
{
    switch (s) {
    case 0:  return "ACTIVE";
    case 1:  return "WARNING";
    case 2:  return "PASSIVE";
    case 3:  return "BUS-OFF";
    case 4:  return "STOPPED";
    default: return "?";
    }
}

/* Format a node mask as "TRM 1, TRM 3", or "none". */
void ui_list_str(uint32_t mask, char *buf, size_t sz)
{
    size_t o = 0;
    bool first = true;

    buf[0] = '\0';

    for (unsigned int n = 1; n <= N_TRM; n++) {
        if (mask & NODE_BIT(n)) {
            int w = snprintk(buf + o, sz - o,
                             "%sTRM %u", first ? "" : ", ", n);

            if (w < 0 || (size_t)w >= sz - o) {
                break;
            }

            o += (size_t)w;
            first = false;
        }
    }

    if (first) {
        snprintk(buf, sz, "none");
    }
}

static const char *trm_state_str(uint8_t s)
{
    switch (s) {
    case TRM_STATE_BOOT:       return "BOOT";
    case TRM_STATE_WAIT_CFG:   return "WAIT-CFG";
    case TRM_STATE_CONFIGURED: return "CONFIGURED";
    default:                   return "?";
    }
}

static const char *nmt_str(uint8_t s)
{
    switch (s) {
    case NMT_STATE_PREOP:       return "PRE-OP";
    case NMT_STATE_OPERATIONAL: return "OPER";
    case NMT_STATE_STOPPED:     return "STOP";
    default:                    return "?";
    }
}

/* Print a readable summary of all TRM nodes. */
void ui_dash_print(uint32_t heard, bool bus_failed)
{
    uint32_t now = k_uptime_get_32();
    unsigned int online_count = 0U;

    printk("\n");
    printk("==================================================================================\n");
    printk("                       TRM HEALTH / STATUS / HEARTBEAT\n");
    printk("==================================================================================\n");
    printk(" TRM | LINK    | NMT    | HB rx   lost | CAN     TEC REC | STATE      cfg | up(s)\n");
    printk("-----+---------+--------+--------------+-----------------+----------------+------\n");

    for (unsigned int n = 1; n <= N_TRM; n++) {
        struct trm_data d;
        const char *link;

        trm_mgr_snapshot(n, &d);

        if (heard & NODE_BIT(n)) {
            link = "ONLINE";
            online_count++;
        } else if (d.seen & SEEN_HB) {
            link = "LOST";
        } else {
            link = "WAITING";
        }

        if (!(d.seen & SEEN_HB)) {
            printk("  %u  | %-7s |  no frames yet\n", n, link);
            continue;
        }

        printk("  %u  | %-7s | %-6s | %6u %5u | %-7s %3u %3u | %-10s %3u | %5u%s%s\n",
               n, link, nmt_str(d.hb[0]), (unsigned int)d.n_hb,
               (unsigned int)d.hb_missed,
               trm_mgr_fresh(SEEN_HEALTH, &d, d.t_health, now) ? ui_state_str(d.health[1]) : "no-hlth",
               d.health[2], d.health[3],
               trm_mgr_fresh(SEEN_STATUS, &d, d.t_status, now) ? trm_state_str(d.status[1]) : "no-stat",
               d.status[2], (unsigned int)proto_get_u16le(&d.status[4]),
               (d.health[7] & HF_TX_ERROR) ? "  TX-ERR" : "",
               (d.health[7] & HF_MASTER_SEEN) ? "" : "  (master not seen)");
        if (d.h_crc_bad != 0U || d.h_lost != 0U) {
            printk("       health16: crc_bad %u  lost %u\n",
                   (unsigned int)d.h_crc_bad, (unsigned int)d.h_lost);
        }
    }

    printk("----------------------------------------------------------------------------------\n");
    printk(" ONLINE: %u / %u   CAN-A bus: %s   (period %u ms, %u missed heartbeats = %u ms)\n",
           online_count, N_TRM, bus_failed ? "FAILED" : "OK",
           HEALTH_PERIOD_MS, HB_MISS_LIMIT, HB_TIMEOUT_MS);
    printk("==================================================================================\n\n");
}

static void ui_thread_fn(void *a, void *b, void *c)
{
    struct ui_evt e;

    ARG_UNUSED(a);
    ARG_UNUSED(b);
    ARG_UNUSED(c);

    while (1) {
        k_msgq_get(&ui_q, &e, K_FOREVER);

        switch (e.type) {
        case UI_BTN:
            printk("[TRM %u] Local button pressed. Retry requested.\n",
                   e.node);
            break;

        case UI_BAD_ACK:
            printk("[WARNING] Ignored stale or invalid ACK from TRM %u "
                   "(sequence %u, CRC %02X)\n",
                   e.node, e.v[0], e.v[1]);
            break;

        default:
            break;
        }
    }
}

void ui_dash_init(void)
{
    k_thread_create(&ui_thr, ui_stack,
                    K_THREAD_STACK_SIZEOF(ui_stack),
                    ui_thread_fn, NULL, NULL, NULL,
                    10, 0, K_NO_WAIT);
}
