#ifndef SRV_COM_H
#define SRV_COM_H

/*
 * srv_com: network communication service of the Panel Controller (base version).
 *
 * Usage: call srv_com_init() once, then srv_com_start(net).
 * srv_com runs its own two threads, started by srv_com_init():
 *   com_rx      receives frames and stores them
 *   com_cyclic  every 10 ms, sends the messages that are due
 */

#include "srv_com_types.h"
#include "srv_com_msg.h"

/* Check the configuration, then initialise the controllers: default bus
 * normal, other bus listen-only. Nothing is sent.
 * Returns SRV_COM_OK, _DEGRADED, _FAILED, or _ERR_CFG (nothing initialised).
 * Starts the srv_com threads (not on _ERR_CFG).
 * A second call returns the first result and changes nothing. */
srv_com_ret_t srv_com_init(void);

/* Start sending on a network: periodic messages and the one-shot wake-up.
 * A second call changes nothing. */
srv_com_ret_t srv_com_start(srv_net_t net);

/* Latest value of a message from one node. SRV_COM_ERR_NO_DATA if never received. */
srv_com_ret_t srv_com_get_rx(srv_com_rx_msg_t msg, uint8_t node, srv_com_rx_rec_t *rec);

#endif /* SRV_COM_H */
