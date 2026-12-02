/*
 * srv_com_cfg.c: Panel Controller configuration, CAN POC Phase 2, PC-P (SAM V71).
 *  - Network A: not connected (disabled)
 *  - Network B: primary bus MCAN1 (CTRL_1), redundant bus MCAN0 (CTRL_0)
 *
 * CAN IDs and payload layouts come from Common/proto.h (shared with the TRM
 * firmware). Placeholder IDs of the base version were replaced by the tested
 * protocol: heartbeat 0x700, health 0x180, status 0x280, ack 0x100,
 * button 0x120, MASTER_STATUS 0x140.
 */

#include <stddef.h>

#include "srv_com_cfg.h"
#include "proto.h"

/* Frames from the TRMs: CFG_ACK, BTN_EVENT, TRM_HEALTH, TRM_STATUS, TRM_HEARTBEAT.
 * Each filter accepts 16 consecutive IDs (mask 0x7F0). */
static const srv_com_rx_filter_t netb_filters[] = {
    { .id = ID_CFG_ACK_BASE,    .mask = 0x7F0U },
    { .id = ID_BTN_BASE,        .mask = 0x7F0U },
    { .id = ID_TRM_HEALTH_BASE, .mask = 0x7F0U },
    { .id = ID_TRM_STATUS_BASE, .mask = 0x7F0U },
    { .id = ID_TRM_HB_BASE,     .mask = 0x7F0U },
};

const srv_com_net_cfg_t srv_com_net_cfg[SRV_NET_COUNT] = {
    [SRV_NET_A] = {
        .enabled = false,
    },
    [SRV_NET_B] = {
        .enabled     = true,
        .default_bus = SRV_BUS_PRIMARY,
        .can = {
            .nominal_bps = 500000U,
            .data_bps    = 2000000U,
            .brs         = true,
        },
        .bus = {
            [SRV_BUS_PRIMARY]   = { .present = true, .ctrl = DRV_CANFD_CTRL_1 },
            [SRV_BUS_REDUNDANT] = { .present = true, .ctrl = DRV_CANFD_CTRL_0 },
        },
        .rx_filters      = netb_filters,
        .rx_filter_count = sizeof(netb_filters) / sizeof(netb_filters[0]),
    },
};

const srv_com_tx_cfg_t srv_com_tx_cfg[SRV_COM_TX_COUNT] = {
    [SRV_COM_TX_MASTER_STATUS] = {
        .net = SRV_NET_B, .id = ID_MASTER_STATUS, .len = STATUS_LEN,
        .period_ms = CONFIG_HEALTH_PERIOD_MS, .offset_ms = CONFIG_HEALTH_PERIOD_MS,
        .pack = NULL,           /* payload set by the application: srv_com_set_tx_data() */
    },
};

/* TRM n (1..MAX_TRM) sends on id_base + n; index 0 is unused */
const srv_com_rx_cfg_t srv_com_rx_cfg[SRV_COM_RX_COUNT] = {
    [SRV_COM_RX_TRM_HEARTBEAT] = { .net = SRV_NET_B, .id_base = ID_TRM_HB_BASE,     .node_count = MAX_TRM + 1U },
    [SRV_COM_RX_TRM_STATUS]    = { .net = SRV_NET_B, .id_base = ID_TRM_STATUS_BASE, .node_count = MAX_TRM + 1U },
    [SRV_COM_RX_TRM_HEALTH]    = { .net = SRV_NET_B, .id_base = ID_TRM_HEALTH_BASE, .node_count = MAX_TRM + 1U },
    [SRV_COM_RX_TRM_CFG_ACK]   = { .net = SRV_NET_B, .id_base = ID_CFG_ACK_BASE,    .node_count = MAX_TRM + 1U },
    [SRV_COM_RX_TRM_BTN]       = { .net = SRV_NET_B, .id_base = ID_BTN_BASE,        .node_count = MAX_TRM + 1U },
};
