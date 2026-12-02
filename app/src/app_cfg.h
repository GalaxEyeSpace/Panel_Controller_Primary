#ifndef APP_CFG_H
#define APP_CFG_H

/* Application constants derived from Kconfig (see ../../Kconfig). */

#include <zephyr/kernel.h>

#include "proto.h"
#include "srv_com.h"

/* The panel talks on network B (payload network: Panel Controller + TRMs) */
#define APP_NET             SRV_NET_B

#define N_TRM               CONFIG_TRM_COUNT
#define ALL_MASK            ((1U << N_TRM) - 1U)
#define HEALTH_PERIOD_MS    CONFIG_HEALTH_PERIOD_MS
#define HB_MISS_LIMIT       CONFIG_HB_MISS_LIMIT
#define HB_TIMEOUT_MS       (HB_MISS_LIMIT * HEALTH_PERIOD_MS)

BUILD_ASSERT(CONFIG_TRM_COUNT >= 1 && CONFIG_TRM_COUNT <= 8,
             "TRM_COUNT must be between 1 and 8");

/* "seen" bits of struct trm_data */
#define SEEN_HEALTH         0x01U
#define SEEN_STATUS         0x02U
#define SEEN_HB             0x04U

#endif /* APP_CFG_H */
