#ifndef APP_SM_H
#define APP_SM_H

/*
 * app_sm: application state machine (application layer).
 *
 *   ST_INIT   srv_com_init() once. OK or DEGRADED -> ST_START, else ST_ERROR.
 *             Also creates the application threads (they only read srv_com).
 *   ST_START  srv_com_start() once. From here srv_com sends and receives.
 *   ST_RUN    normal work: master button, bus housekeeping (bus-off recovery,
 *             status lines). The TRM table, wake-up and config run in their
 *             own threads.
 *   ST_ERROR  stops and reports. Nothing was started, so nothing is sent.
 */

typedef enum
{
    ST_INIT = 0,
    ST_START,
    ST_RUN,
    ST_ERROR
} app_state_t;

/* Runs the state machine. Returns only from ST_ERROR. */
void app_sm_run(void);

#endif /* APP_SM_H */
