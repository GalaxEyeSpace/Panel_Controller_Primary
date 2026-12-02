#ifndef TRM_MGR_H
#define TRM_MGR_H

/*
 * trm_mgr: the TRM table of the panel.
 *
 * A poll thread reads the latest frames from srv_com (heartbeat, status,
 * 16 byte health, config ack, button), checks length, node id and CRC, and
 * keeps the data and counters of every TRM. It never prints.
 */

#include <stdint.h>
#include <stdbool.h>

#include "proto.h"

/* Latest periodic data per TRM */
struct trm_data {
    uint8_t  health[TRM_HEALTH_LEN];
    uint8_t  status[TRM_STATUS_LEN];
    uint8_t  hb[TRM_HB_LEN];
    uint32_t t_health;      /* uptime ms of the last frame */
    uint32_t t_status;
    uint32_t t_hb;
    uint32_t n_health;      /* frames received */
    uint32_t n_status;
    uint32_t n_hb;
    uint32_t hb_missed;     /* heartbeat periods missed (from time gaps) */
    uint32_t hb_gaps;       /* number of gaps over 1.5 periods (restart marker) */
    uint32_t h_cnt_last;    /* health frame counter of the last good frame */
    uint32_t h_crc_bad;     /* 16 byte health frames dropped: CRC mismatch */
    uint32_t h_lost;        /* health frames missing (counter gaps) */
    uint8_t  seen;          /* SEEN_HEALTH | SEEN_STATUS | SEEN_HB */
};

void trm_mgr_init(void);                                    /* starts the poll thread */
void trm_mgr_snapshot(unsigned int n, struct trm_data *out);
bool trm_mgr_fresh(uint8_t seen_bit, const struct trm_data *d, uint32_t t, uint32_t now);

/* Bit mask of TRMs whose heartbeat is fresh (ONLINE) */
uint32_t trm_mgr_heard(uint32_t now);

/* Does each TRM hold the config sequence it acknowledged? Warns on mismatch.
 * heard = mask of ONLINE TRMs. */
void trm_mgr_check_config(uint32_t heard);

#endif /* TRM_MGR_H */
