#ifndef SRV_COM_MSG_H
#define SRV_COM_MSG_H

/* Message handles. CAN IDs, lengths and periods are in srv_com_cfg.c. */

/* Sent by the Panel Controller */
typedef enum
{
    SRV_COM_TX_PC_HEARTBEAT = 0,    /* periodic                    */
    SRV_COM_TX_TRM_WAKEUP,          /* once, after srv_com_start() */
    SRV_COM_TX_COUNT
} srv_com_tx_msg_t;

/* Received from the TRMs (one value per TRM) */
typedef enum
{
    SRV_COM_RX_TRM_HEARTBEAT = 0,
    SRV_COM_RX_TRM_STATUS,
    SRV_COM_RX_TRM_HEALTH,
    SRV_COM_RX_COUNT
} srv_com_rx_msg_t;

#endif /* SRV_COM_MSG_H */
