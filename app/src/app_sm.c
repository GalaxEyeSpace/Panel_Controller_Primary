/*
 * app_sm: application state machine (see app_sm.h).
 */

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "app_cfg.h"
#include "app_sm.h"
#include "srv_com.h"
#include "trm_mgr.h"
#include "link_mon.h"
#include "cfg_push.h"
#include "ui_dash.h"
#include "btn.h"

#define RUN_TICK_MS 500

static void print_banner(void)
{
    printk("\n");
    printk("================================================\n");
    printk("          BEAMFORMER CONTROL SYSTEM\n");
    printk("================================================\n");
    printk("  BOARD       : SAMV71Q21\n");
    printk("  ROLE        : PANEL CONTROLLER / MASTER\n");
    printk("  TRM NODES   : %u\n", N_TRM);
    printk("================================================\n");
    printk("  CAN-FD CONFIGURATION\n");
    printk("  Nominal     : 500 kbps\n");
    printk("  Data        : 2 Mbps\n");
    printk("  BRS         : ENABLED\n");
    printk("  TRM PERIOD  : %u ms (heartbeat 0x%03X+n; health 0x%03X+n,\n",
           HEALTH_PERIOD_MS, ID_TRM_HB_BASE, ID_TRM_HEALTH_BASE);
    printk("                status 0x%03X+n after the wake-up)\n", ID_TRM_STATUS_BASE);
    printk("  BUS FAILURE : all TRMs silent for %u missed heartbeats (%u ms)\n",
           HB_MISS_LIMIT, HB_TIMEOUT_MS);
    printk("  NMT WAKE-UP : %s (CAN ID 0x%03X)\n",
           IS_ENABLED(CONFIG_AUTO_WAKEUP) ? "automatic" : "OFF", ID_NMT);
    printk("================================================\n\n");
}

/* Master button, or one config send after 3 s when the board has no button */
static void start_button(void)
{
    if (btn_init()) {
        printk("[BUTTON] Master button enabled (sw0).\n");
        printk("[BUTTON] Press to send beam configuration "
               "to all %u TRMs.\n", N_TRM);
    } else {
        printk("[WARNING] No usable sw0 button detected.\n");
        printk("[SYSTEM] Sending configuration once at start-up.\n");

        k_msleep(3000);
        cfg_push_request_all();
    }
}

void app_sm_run(void)
{
    app_state_t state = ST_INIT;
    srv_com_ret_t ret;

    print_banner();

    for (;;) {
        switch (state) {

        case ST_INIT:                           /* bring up the controllers */
            printk("[CAN-FD] Initialising network B...\n");
            ret = srv_com_init();

            if (ret == SRV_COM_OK || ret == SRV_COM_DEGRADED) {
                if (ret == SRV_COM_DEGRADED) {
                    printk("[WARNING] Network B DEGRADED: one bus is not available.\n");
                } else {
                    printk("[CAN-FD] Network B initialised successfully.\n");
                }

                /* Application threads: they only read srv_com, nothing is sent yet */
                ui_dash_init();
                trm_mgr_init();
                cfg_push_init();
                link_mon_init();

                state = ST_START;
            } else {
                printk("[ERROR] srv_com init failed: %d\n", (int)ret);
                state = ST_ERROR;
            }
            break;

        case ST_START:                          /* begin MASTER_STATUS */
            ret = srv_com_start(APP_NET);

            if (ret == SRV_COM_OK) {
                printk("[SYSTEM] Master application is READY.\n\n");
                start_button();
                state = ST_RUN;
            } else {
                printk("[ERROR] srv_com_start failed: %d\n", (int)ret);
                state = ST_ERROR;
            }
            break;

        case ST_RUN:                            /* normal work */
            link_mon_housekeeping();
            k_msleep(RUN_TICK_MS);
            break;

        case ST_ERROR:                          /* config or hardware fault */
            printk("[ERROR] srv_com error, stopped\n");
            return;
        }
    }
}
