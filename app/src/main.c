/*
 * Panel_Controller_Primary: panel controller (master) on ATSAMV71-XULT.
 *
 *   Drivers/drv_canfd        CAN FD controllers
 *   Services/srv_com         network B (payload bus): RX store, periodic TX, send
 *   app/src/app_sm           state machine: INIT -> START -> RUN (or ERROR)
 *   app/src/trm_mgr          TRM table (heartbeat, status, 16 byte health)
 *   app/src/link_mon         link supervision, bus failure, MASTER_STATUS
 *   app/src/nmt_ctl          NMT wake-up of the TRMs
 *   app/src/cfg_push         beam config send, acks, retries
 *   app/src/ui_dash          printing (table and events)
 *   app/src/btn              master button (sw0)
 */

#include "app_sm.h"

int main(void)
{
    app_sm_run();

    return 0;
}
