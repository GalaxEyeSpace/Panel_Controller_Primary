#ifndef SRV_NMT_H
#define SRV_NMT_H

#include <stdint.h>
#include <stdbool.h>

/* 32-bit failure mask: bit 0 = TRM1, bit 1 = TRM2, ... bit 31 = TRM32.
 * A bit is 1 when that TRM is failed, 0 when it is healthy. */
uint32_t srv_nmt_get_failed_mask(void);

/* true while 50 percent or more of the TRMs are failed (bus failure) */
bool srv_nmt_bus_failed(void);

#endif /* SRV_NMT_H */
