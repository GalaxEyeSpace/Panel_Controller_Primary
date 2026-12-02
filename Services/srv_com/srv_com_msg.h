#ifndef SRV_COM_MSG_H
#define SRV_COM_MSG_H

/* Message handles. CAN IDs, lengths and periods are in srv_com_cfg.c. */

/* Sent by the Panel Controller (periodic, scheduled by srv_com).
 * On-demand frames (NMT wake-up, beam config) use srv_com_send(). */
typedef enum
{
    SRV_COM_TX_MASTER_STATUS = 0,   /* periodic, 500 ms, 3 bytes, payload via srv_com_set_tx_data() */
    SRV_COM_TX_COUNT
} srv_com_tx_msg_t;

/* Received from the TRMs (one value per TRM, latest frame only) */
typedef enum
{
    SRV_COM_RX_TRM_HEARTBEAT = 0,
    SRV_COM_RX_TRM_STATUS,
    SRV_COM_RX_TRM_HEALTH,          /* 16 bytes, CRC-8 in byte 15 */
    SRV_COM_RX_TRM_CFG_ACK,
    SRV_COM_RX_TRM_BTN,
    SRV_COM_RX_COUNT
} srv_com_rx_msg_t;

#endif /* SRV_COM_MSG_H */
