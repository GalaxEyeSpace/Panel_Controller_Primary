#ifndef NMT_CTL_H
#define NMT_CTL_H

/*
 * nmt_ctl: NMT wake-up of the TRMs (CAN ID 0x000, [0x01 START, node],
 * node 0 = all). A TRM boots PRE-OPERATIONAL and sends only its heartbeat;
 * the panel sends START once per TRM and PRE-OP episode. A TRM that restarts
 * (or returns after a loss) starts a new episode and gets one new START.
 */

#include <stdint.h>

/* Call once per cycle. heard = mask of ONLINE TRMs, now = uptime in ms. */
void nmt_ctl_step(uint32_t heard, uint32_t now);

#endif /* NMT_CTL_H */
