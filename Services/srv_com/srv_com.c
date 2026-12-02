/*
 * srv_com.c: network communication service of the Panel Controller (base version).
 *
 *   init   ->  start  ->  main_cyclic sends,  rx_main receives,  get_rx reads
 *
 * Threads (owned by srv_com, started by srv_com_init()):
 *   com_rx      loops on rx_main()
 *   com_cyclic  calls main_cyclic() every SRV_COM_TICK_MS
 * Shared data and its protection:
 *   rx[][]   written by com_rx, read by any thread       -> rx_lock
 *   tx[]     written by srv_com_start(), read by cyclic   -> tx_lock
 *   nets[]   written only by srv_com_init(), before the threads use it
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <string.h>

#include "srv_com.h"
#include "srv_com_cfg.h"

/* ---------------------------------------------------------------------- */
/* State                                                                  */
/* ---------------------------------------------------------------------- */

typedef struct
{
    bool      started;
    bool      bus_ok[SRV_BUS_COUNT];
    srv_bus_t tx_bus;                   /* bus in normal mode, SRV_BUS_COUNT = none */
} net_state_t;

typedef struct
{
    bool     active;                    /* scheduled (set by srv_com_start)  */
    uint32_t next_ms;                   /* time of the next send             */
} tx_state_t;

typedef struct
{
    bool             has_data;
    srv_com_rx_rec_t rec;
} rx_entry_t;

static bool          initialised;
static srv_com_ret_t init_result;
static net_state_t   nets[SRV_NET_COUNT];
static tx_state_t    tx[SRV_COM_TX_COUNT];
static rx_entry_t    rx[SRV_COM_RX_COUNT][SRV_COM_MAX_NODES];
static uint8_t       tx_data[SRV_COM_TX_COUNT][SRV_COM_MAX_DATA];   /* ABHISHEK: payload set by the application */

/* Threads, defined at the end of this file */
extern const k_tid_t srv_com_rx_tid;
extern const k_tid_t srv_com_cyclic_tid;

K_MUTEX_DEFINE(rx_lock);
K_MUTEX_DEFINE(tx_lock);
K_MUTEX_DEFINE(init_lock);

/* ---------------------------------------------------------------------- */
/* Configuration check                                                    */
/* ---------------------------------------------------------------------- */

static bool valid_fd_len(uint8_t len)
{
    return (len <= 8U || len == 12U || len == 16U || len == 20U ||
            len == 24U || len == 32U || len == 48U || len == 64U);
}

/*
 * Reject a table that would make the code index out of range or send
 * invalid frames. Runs before any controller is touched.
 */
static bool cfg_valid(void)
{
    bool used[DRV_CANFD_CTRL_COUNT] = { false };

    for (int n = 0; n < SRV_NET_COUNT; n++) {
        const srv_com_net_cfg_t *nc = &srv_com_net_cfg[n];

        if (!nc->enabled) {
            continue;
        }

        if (nc->default_bus >= SRV_BUS_COUNT || !nc->bus[nc->default_bus].present ||
            (nc->rx_filter_count > 0U && nc->rx_filters == NULL)) {
            printk("srv_com cfg: net %d invalid\n", n);
            return false;
        }

        for (int b = 0; b < SRV_BUS_COUNT; b++) {
            drv_canfd_ctrl_t c = nc->bus[b].ctrl;

            if (!nc->bus[b].present) {
                continue;
            }
            if (c >= DRV_CANFD_CTRL_COUNT || used[c]) {
                printk("srv_com cfg: net %d bus %d controller invalid or used twice\n", n, b);
                return false;
            }
            used[c] = true;
        }
    }

    for (int i = 0; i < SRV_COM_TX_COUNT; i++) {
        const srv_com_tx_cfg_t *tc = &srv_com_tx_cfg[i];

        if (tc->net >= SRV_NET_COUNT || !srv_com_net_cfg[tc->net].enabled ||
            tc->id > 0x7FFU || !valid_fd_len(tc->len)) {
            printk("srv_com cfg: TX message %d invalid\n", i);
            return false;
        }
    }

    for (int i = 0; i < SRV_COM_RX_COUNT; i++) {
        const srv_com_rx_cfg_t *rc = &srv_com_rx_cfg[i];

        if (rc->net >= SRV_NET_COUNT || rc->node_count == 0U ||
            rc->node_count > SRV_COM_MAX_NODES ||
            rc->id_base + rc->node_count - 1U > 0x7FFU) {
            printk("srv_com cfg: RX message %d invalid\n", i);
            return false;
        }
    }

    return true;
}

/* ---------------------------------------------------------------------- */
/* Init                                                                   */
/* ---------------------------------------------------------------------- */

/* One controller in normal or listen-only mode, with the network's filters */
static bool init_bus(int net, srv_bus_t bus, bool listen_only)
{
    const srv_com_net_cfg_t *nc = &srv_com_net_cfg[net];
    drv_canfd_ctrl_t ctrl = nc->bus[bus].ctrl;
    drv_canfd_cfg_t cfg = nc->can;

    cfg.listen_only = listen_only;

    if (drv_canfd_init(ctrl, &cfg) != DRV_CANFD_OK) {
        printk("srv_com: net %d bus %d init failed\n", net, bus);
        return false;
    }

    for (uint8_t f = 0U; f < nc->rx_filter_count; f++) {
        if (drv_canfd_add_rx(ctrl, nc->rx_filters[f].id, nc->rx_filters[f].mask,
                             false) != DRV_CANFD_OK) {
            printk("srv_com: net %d bus %d filter failed\n", net, bus);
            return false;
        }
    }

    return true;
}

srv_com_ret_t srv_com_init(void)
{
    srv_com_ret_t result = SRV_COM_OK;

    k_mutex_lock(&init_lock, K_FOREVER);

    if (initialised) {
        result = init_result;                   /* second call: no change */
        goto out;
    }

    if (!cfg_valid()) {
        result = SRV_COM_ERR_CFG;               /* not initialised: may retry after fixing */
        goto out;
    }

    for (int n = 0; n < SRV_NET_COUNT; n++) {
        const srv_com_net_cfg_t *nc = &srv_com_net_cfg[n];
        net_state_t *ns = &nets[n];
        srv_bus_t def = nc->default_bus;
        srv_bus_t alt = (def == SRV_BUS_PRIMARY) ? SRV_BUS_REDUNDANT : SRV_BUS_PRIMARY;

        ns->tx_bus = SRV_BUS_COUNT;

        if (!nc->enabled) {
            continue;
        }

        /* Default bus in normal mode */
        ns->bus_ok[def] = init_bus(n, def, false);
        if (ns->bus_ok[def]) {
            ns->tx_bus = def;
        }

        /* Other bus listen-only, or normal if the default bus failed */
        if (nc->bus[alt].present) {
            bool take_over = (ns->tx_bus == SRV_BUS_COUNT);

            ns->bus_ok[alt] = init_bus(n, alt, !take_over);
            if (take_over && ns->bus_ok[alt]) {
                ns->tx_bus = alt;
                printk("srv_com: net %d using bus %d instead of default\n", n, alt);
            }
        }

        /* Result: FAILED beats DEGRADED beats OK */
        if (ns->tx_bus == SRV_BUS_COUNT) {
            result = SRV_COM_FAILED;
        } else if (!ns->bus_ok[def] || (nc->bus[alt].present && !ns->bus_ok[alt])) {
            if (result == SRV_COM_OK) {
                result = SRV_COM_DEGRADED;
            }
        }
    }

    init_result = result;
    initialised = true;

    /* Threads only after the state above is complete */
    k_thread_start(srv_com_rx_tid);
    k_thread_start(srv_com_cyclic_tid);

out:
    k_mutex_unlock(&init_lock);
    return result;
}

/* ---------------------------------------------------------------------- */
/* Start                                                                  */
/* ---------------------------------------------------------------------- */

srv_com_ret_t srv_com_start(srv_net_t net)
{
    uint32_t now;

    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (net >= SRV_NET_COUNT) {
        return SRV_COM_ERR_PARAM;
    }

    if (nets[net].tx_bus == SRV_BUS_COUNT) {
        return SRV_COM_ERR_STATE;               /* disabled or no working bus */
    }

    k_mutex_lock(&tx_lock, K_FOREVER);

    if (!nets[net].started) {
        now = k_uptime_get_32();

        for (int i = 0; i < SRV_COM_TX_COUNT; i++) {
            if (srv_com_tx_cfg[i].net == net) {
                tx[i].next_ms = now + srv_com_tx_cfg[i].offset_ms;
                tx[i].active  = true;
            }
        }

        nets[net].started = true;
    }

    k_mutex_unlock(&tx_lock);
    return SRV_COM_OK;
}

/* ---------------------------------------------------------------------- */
/* TX: every 10 ms                                                        */
/* ---------------------------------------------------------------------- */

static void main_cyclic(void)
{
    uint32_t now = k_uptime_get_32();
    uint8_t data[SRV_COM_MAX_DATA];

    k_mutex_lock(&tx_lock, K_FOREVER);

    for (int i = 0; i < SRV_COM_TX_COUNT; i++) {
        const srv_com_tx_cfg_t *tc = &srv_com_tx_cfg[i];
        drv_canfd_err_t err;

        if (!tx[i].active || (int32_t)(now - tx[i].next_ms) < 0) {
            continue;                           /* not scheduled, or not due yet */
        }

        memset(data, 0, tc->len);
        if (tc->pack != NULL) {
            tc->pack(data, tc->len);
        } else {
            memcpy(data, tx_data[i], tc->len);  /* ABHISHEK: payload from srv_com_set_tx_data() */
        }

        err = drv_canfd_send_nb(srv_com_net_cfg[tc->net].bus[nets[tc->net].tx_bus].ctrl,
                                tc->id, false, data, tc->len);

        if (tc->period_ms == 0U) {
            /* One-shot: done once accepted; TX buffers full -> retry next tick */
            if (err != DRV_CANFD_ERR_BUSY) {
                tx[i].active = false;
            }
            continue;
        }

        /* Periodic: fixed rhythm; if late, skip the missed slot (no burst) */
        tx[i].next_ms += tc->period_ms;
        if ((int32_t)(now - tx[i].next_ms) >= 0) {
            tx[i].next_ms = now + tc->period_ms;
        }
    }

    k_mutex_unlock(&tx_lock);
}

/* ---------------------------------------------------------------------- */
/* RX: com_rx thread                                                      */
/* ---------------------------------------------------------------------- */

/* Store one frame if it is a configured message received on a bus in use */
static void store_frame(const drv_canfd_msg_t *m)
{
    if (m->ext || m->len > SRV_COM_MAX_DATA) {
        return;                                 /* only 11-bit IDs are configured */
    }

    for (int n = 0; n < SRV_NET_COUNT; n++) {
        srv_bus_t bus = nets[n].tx_bus;

        /* Only frames from the bus this network is using */
        if (bus == SRV_BUS_COUNT || srv_com_net_cfg[n].bus[bus].ctrl != m->ctrl) {
            continue;
        }

        for (int i = 0; i < SRV_COM_RX_COUNT; i++) {
            const srv_com_rx_cfg_t *rc = &srv_com_rx_cfg[i];

            if ((int)rc->net == n && m->id >= rc->id_base &&
                m->id < rc->id_base + rc->node_count) {
                rx_entry_t *e = &rx[i][m->id - rc->id_base];

                k_mutex_lock(&rx_lock, K_FOREVER);
                e->has_data       = true;
                e->rec.count++;                 /* ABHISHEK: new-frame marker */
                e->rec.rx_time_ms = m->time_ms;
                e->rec.len        = m->len;
                memcpy(e->rec.data, m->data, m->len);
                k_mutex_unlock(&rx_lock);
                return;
            }
        }

        return;                                 /* our bus, but not a configured ID */
    }
}

static void rx_main(void)
{
    drv_canfd_msg_t m;

    /* Wait for one frame, then take what is already waiting (bounded) */
    if (drv_canfd_receive_any(&m, SRV_COM_RX_WAIT_MS) != DRV_CANFD_OK) {
        return;
    }

    for (uint32_t count = 1U; ; count++) {
        store_frame(&m);

        if (count >= SRV_COM_RX_BATCH ||
            drv_canfd_receive_any(&m, DRV_CANFD_NO_WAIT) != DRV_CANFD_OK) {
            break;
        }
    }
}

/* ---------------------------------------------------------------------- */
/* Threads                                                                */
/* ---------------------------------------------------------------------- */

static void com_rx_entry(void *p1, void *p2, void *p3)
{
    (void)p1; (void)p2; (void)p3;

    for (;;) {
        rx_main();                              /* waits up to SRV_COM_RX_WAIT_MS */
    }
}

static void com_cyclic_entry(void *p1, void *p2, void *p3)
{
    int64_t next = k_uptime_get();

    (void)p1; (void)p2; (void)p3;

    for (;;) {
        main_cyclic();
        next += SRV_COM_TICK_MS;
        k_sleep(K_TIMEOUT_ABS_MS(next));        /* fixed period, no drift */
    }
}

/* Defined here, started by srv_com_init() (delay SYS_FOREVER_MS = not started) */
K_THREAD_DEFINE(srv_com_rx_tid, SRV_COM_RX_STACK, com_rx_entry, NULL, NULL, NULL,
                SRV_COM_RX_PRIO, 0, SYS_FOREVER_MS);
K_THREAD_DEFINE(srv_com_cyclic_tid, SRV_COM_CYCLIC_STACK, com_cyclic_entry, NULL, NULL, NULL,
                SRV_COM_CYCLIC_PRIO, 0, SYS_FOREVER_MS);

/* ---------------------------------------------------------------------- */
/* Read                                                                   */
/* ---------------------------------------------------------------------- */

srv_com_ret_t srv_com_get_rx(srv_com_rx_msg_t msg, uint8_t node, srv_com_rx_rec_t *rec)
{
    srv_com_ret_t ret = SRV_COM_OK;

    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (msg >= SRV_COM_RX_COUNT || rec == NULL || node >= srv_com_rx_cfg[msg].node_count) {
        return SRV_COM_ERR_PARAM;
    }

    k_mutex_lock(&rx_lock, K_FOREVER);
    if (rx[msg][node].has_data) {
        *rec = rx[msg][node].rec;               /* whole record, never half an update */
    } else {
        ret = SRV_COM_ERR_NO_DATA;
    }
    k_mutex_unlock(&rx_lock);

    return ret;
}

/* ---------------------------------------------------------------------- */
/* ABHISHEK: send, bus status, recover                                     */
/* ---------------------------------------------------------------------- */

srv_com_ret_t srv_com_send(srv_net_t net, uint32_t id, const uint8_t *data, uint8_t len)
{
    drv_canfd_err_t err = DRV_CANFD_ERR_BUSY;

    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (net >= SRV_NET_COUNT || id > 0x7FFU || !valid_fd_len(len) ||
        (len > 0U && data == NULL)) {
        return SRV_COM_ERR_PARAM;
    }

    if (nets[net].tx_bus == SRV_BUS_COUNT) {
        return SRV_COM_ERR_STATE;               /* disabled or no working bus */
    }

    for (int attempt = 0; attempt < 5 && err == DRV_CANFD_ERR_BUSY; attempt++) {
        err = drv_canfd_send_nb(srv_com_net_cfg[net].bus[nets[net].tx_bus].ctrl,
                                id, false, data, len);
        if (err == DRV_CANFD_ERR_BUSY) {
            k_msleep(1);                        /* all TX buffers busy: wait a moment */
        }
    }

    return (err == DRV_CANFD_OK) ? SRV_COM_OK : SRV_COM_ERR_TX;
}

srv_com_ret_t srv_com_set_tx_data(srv_com_tx_msg_t msg, const uint8_t *data, uint8_t len)
{
    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (msg >= SRV_COM_TX_COUNT || data == NULL || len != srv_com_tx_cfg[msg].len) {
        return SRV_COM_ERR_PARAM;
    }

    k_mutex_lock(&tx_lock, K_FOREVER);
    memcpy(tx_data[msg], data, len);
    k_mutex_unlock(&tx_lock);

    return SRV_COM_OK;
}

srv_com_ret_t srv_com_get_bus_status(srv_net_t net, srv_bus_t bus, srv_com_bus_status_t *st)
{
    drv_canfd_status_t ds;

    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (net >= SRV_NET_COUNT || bus >= SRV_BUS_COUNT || st == NULL) {
        return SRV_COM_ERR_PARAM;
    }

    if (!srv_com_net_cfg[net].enabled || !srv_com_net_cfg[net].bus[bus].present ||
        !nets[net].bus_ok[bus]) {
        return SRV_COM_ERR_STATE;
    }

    if (drv_canfd_get_status(srv_com_net_cfg[net].bus[bus].ctrl, &ds) != DRV_CANFD_OK) {
        return SRV_COM_ERR_STATE;
    }

    st->state          = (uint8_t)ds.state;
    st->tec            = ds.tec;
    st->rec            = ds.rec;
    st->tx_ok          = ds.tx_ok;
    st->tx_failed      = ds.tx_failed;
    st->rx_ok          = ds.rx_ok;
    st->rx_dropped     = ds.rx_dropped;
    st->bus_off_events = ds.bus_off_events;

    return SRV_COM_OK;
}

srv_com_ret_t srv_com_recover(srv_net_t net, uint32_t timeout_ms)
{
    if (!initialised) {
        return SRV_COM_ERR_NOT_INIT;
    }

    if (net >= SRV_NET_COUNT) {
        return SRV_COM_ERR_PARAM;
    }

    if (nets[net].tx_bus == SRV_BUS_COUNT) {
        return SRV_COM_ERR_STATE;
    }

    return (drv_canfd_recover(srv_com_net_cfg[net].bus[nets[net].tx_bus].ctrl, timeout_ms)
            == DRV_CANFD_OK) ? SRV_COM_OK : SRV_COM_ERR_TX;
}
