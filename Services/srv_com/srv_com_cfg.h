#ifndef SRV_COM_CFG_H
#define SRV_COM_CFG_H

/* Configuration of srv_com. Only srv_com.c reads it; values in srv_com_cfg.c. */

#include "srv_com_types.h"
#include "srv_com_msg.h"
#include "drv_canfd.h"

#define SRV_COM_MAX_NODES   32U   /* node numbers 0..31 per RX message */
#define SRV_COM_RX_WAIT_MS  10U   /* max wait of srv_com_rx_main()     */
#define SRV_COM_RX_BATCH    32U   /* max frames per RX loop pass       */
#define SRV_COM_TICK_MS     10    /* period of the cyclic thread       */

/* srv_com threads (move to the srv_os task table once it exists).
 * Lower number = higher priority. RX must be above cyclic. */
#define SRV_COM_RX_PRIO         2
#define SRV_COM_RX_STACK        2048
#define SRV_COM_CYCLIC_PRIO     3
#define SRV_COM_CYCLIC_STACK    2048

/* One RX acceptance filter */
typedef struct
{
    uint32_t id;
    uint32_t mask;
} srv_com_rx_filter_t;

/* One bus: fitted or not, and its controller */
typedef struct
{
    bool             present;
    drv_canfd_ctrl_t ctrl;
} srv_com_bus_cfg_t;

/* One network */
typedef struct
{
    bool                       enabled;
    srv_bus_t                  default_bus;    /* normal mode; the other bus listen-only */
    drv_canfd_cfg_t            can;            /* bit rates, same on both buses          */
    srv_com_bus_cfg_t          bus[SRV_BUS_COUNT];
    const srv_com_rx_filter_t *rx_filters;
    uint8_t                    rx_filter_count;
} srv_com_net_cfg_t;

/* One TX message (standard 11-bit ID) */
typedef struct
{
    srv_net_t net;
    uint32_t  id;
    uint8_t   len;                  /* valid CAN FD length                      */
    uint16_t  period_ms;            /* 0 = send once, offset_ms after start     */
    uint16_t  offset_ms;            /* first send, after srv_com_start()        */
    void    (*pack)(uint8_t *data, uint8_t len);  /* fills the payload, or NULL */
} srv_com_tx_cfg_t;

/* One RX message: node n sends on CAN ID id_base + n (standard 11-bit ID) */
typedef struct
{
    srv_net_t net;
    uint32_t  id_base;
    uint8_t   node_count;           /* nodes 0..node_count-1 (<= SRV_COM_MAX_NODES) */
} srv_com_rx_cfg_t;

extern const srv_com_net_cfg_t srv_com_net_cfg[SRV_NET_COUNT];
extern const srv_com_tx_cfg_t  srv_com_tx_cfg[SRV_COM_TX_COUNT];
extern const srv_com_rx_cfg_t  srv_com_rx_cfg[SRV_COM_RX_COUNT];

#endif /* SRV_COM_CFG_H */
