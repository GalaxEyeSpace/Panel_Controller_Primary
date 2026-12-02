#ifndef LINK_MON_H
#define LINK_MON_H

/*
 * link_mon: link supervision of the panel.
 *
 *  - cycle thread (every HEALTH_PERIOD_MS): which TRMs are ONLINE, report
 *    every change, CAN-A bus failure, then the NMT wake-up, the config
 *    check and the dashboard.
 *  - MASTER_STATUS payload ([0] cycle, [1] heard mask, [2] cfg seq): given to
 *    srv_com every cycle, srv_com sends it every period.
 *  - housekeeping: bus-off recovery and the periodic bus status line.
 */

#include <stdint.h>
#include <stdbool.h>

void link_mon_init(void);               /* starts the cycle thread */
void link_mon_housekeeping(void);       /* call every 500 ms from main */
bool link_mon_bus_failed(void);         /* CAN-A failure: every earlier TRM is silent */

#endif /* LINK_MON_H */
