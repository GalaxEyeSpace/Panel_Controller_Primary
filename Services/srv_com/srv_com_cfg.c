/*
 * srv_com_cfg.c: Panel Controller configuration, CAN POC Phase 2, PC-P (SAM V71).
 *  - Network A: not connected (disabled)
 *  - Network B: primary bus MCAN1 (CTRL_1), redundant bus MCAN0 (CTRL_0)
 * CAN IDs are placeholders until the Network B message ID table is final.
 */

#include <stddef.h>

#include "srv_com_cfg.h"

/* Accept all standard IDs until the ID table is final */
static const srv_com_rx_filter_t netb_filters[] = {
    { .id = 0x000U, .mask = 0x000U },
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
        .rx_filter_count = 1U,
    },
};

/* PC heartbeat payload: bytes 0..3 = alive counter, rest 0 (POC layout) */
static void pack_pc_heartbeat(uint8_t *data, uint8_t len)
{
    static uint32_t counter;

    (void)len;
    counter++;
    data[0] = (uint8_t)(counter);
    data[1] = (uint8_t)(counter >> 8);
    data[2] = (uint8_t)(counter >> 16);
    data[3] = (uint8_t)(counter >> 24);
}

const srv_com_tx_cfg_t srv_com_tx_cfg[SRV_COM_TX_COUNT] = {
    [SRV_COM_TX_PC_HEARTBEAT] = {
        .net = SRV_NET_B, .id = 0x100U, .len = 8U,
        .period_ms = 500U, .offset_ms = 0U, .pack = pack_pc_heartbeat,
    },
    [SRV_COM_TX_TRM_WAKEUP] = {
        .net = SRV_NET_B, .id = 0x050U, .len = 8U,
        .period_ms = 0U, .offset_ms = 10U, .pack = NULL,   /* once, after the first heartbeat */
    },
};

/* TRM n (1..28) sends on id_base + n */
const srv_com_rx_cfg_t srv_com_rx_cfg[SRV_COM_RX_COUNT] = {
    [SRV_COM_RX_TRM_HEARTBEAT] = { .net = SRV_NET_B, .id_base = 0x700U, .node_count = 29U },
    [SRV_COM_RX_TRM_STATUS]    = { .net = SRV_NET_B, .id_base = 0x180U, .node_count = 29U },
    [SRV_COM_RX_TRM_HEALTH]    = { .net = SRV_NET_B, .id_base = 0x280U, .node_count = 29U },
};
