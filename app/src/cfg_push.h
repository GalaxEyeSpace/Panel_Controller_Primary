#ifndef CFG_PUSH_H
#define CFG_PUSH_H

/*
 * cfg_push: sends the beam configuration (CAN ID 0x200, 12 bytes) to the
 * TRMs, collects their acks (0x100 + node), retries only the TRMs that did
 * not answer, and handles retry requests from the TRM buttons.
 */

#include <stdint.h>
#include <stdbool.h>

void cfg_push_init(void);                       /* starts the cfg thread */

void cfg_push_request_all(void);                /* master button: send to all TRMs */
bool cfg_push_busy(void);                       /* a config send is running */

/* Called by trm_mgr when a frame arrives */
void cfg_push_on_ack(unsigned int node, const uint8_t *data, uint8_t len, uint32_t rx_ms);
void cfg_push_on_button(unsigned int node);     /* TRM button: retry for that TRM */

uint8_t cfg_push_cur_seq(void);                 /* sequence of the latest config send */
uint32_t cfg_push_acked_seq(unsigned int node); /* sequence the TRM acknowledged, 0 = none */

#endif /* CFG_PUSH_H */
