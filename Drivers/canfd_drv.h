#ifndef DRV_CANFD_H
#define DRV_CANFD_H

/*
 * drv_canfd: CAN FD driver layer (sits on top of the Zephyr CAN API).
 *
 * The driver knows only PHYSICAL controllers (DRV_CANFD_CTRL_0, _1, ...).
 * Which controller is which network / bus (nominal, redundant) is decided
 * in the services layer (srv_com configuration), never here.
 *
 * No Zephyr headers here (DRV_012): upper layers only see plain C types,
 * so the layer underneath can be changed without touching them.
 *
 * Calling rules:
 *  - Functions may block. Do not call them from an interrupt.
 *  - drv_canfd_init() must be called first for each controller. A second call
 *    on the same controller returns DRV_CANFD_OK and changes nothing.
 *  - Controllers are independent: own counters, own lock.
 *  - All controllers share ONE RX queue. Each frame carries the controller it
 *    came from and its reception time. Read it with drv_canfd_receive_any().
 *  - drv_canfd_send_nb() never blocks; the TX result is counted in the status.
 */

#include <stdint.h>
#include <stdbool.h>

#define DRV_CANFD_MAX_DATA 64

/* Timeout values in milliseconds. Mapped to Zephyr timeouts in drv_canfd.c */
#define DRV_CANFD_NO_WAIT  0U
#define DRV_CANFD_FOREVER  0xFFFFFFFFU

/*
 * Physical controllers. Mapped to devicetree aliases canfd-ctrl0, canfd-ctrl1,
 * canfd-ctrl2 in drv_canfd.c. A controller without an alias is reported as
 * DRV_CANFD_ERR_NOT_READY (e.g. CTRL_2 = SPI bridge, not fitted yet).
 */
typedef enum
{
    DRV_CANFD_CTRL_0 = 0,
    DRV_CANFD_CTRL_1,
    DRV_CANFD_CTRL_2,
    DRV_CANFD_CTRL_COUNT,
    DRV_CANFD_CTRL_NONE = 0xFF      /* "no controller", e.g. network silent */
} drv_canfd_ctrl_t;

/* Driver error codes (own enum, no Zephyr or errno dependency) */
typedef enum
{
    DRV_CANFD_OK = 0,
    DRV_CANFD_ERR_PARAM,      /* null pointer, bad length, bad ID, bad controller */
    DRV_CANFD_ERR_NOT_INIT,   /* drv_canfd_init() not called, or controller stopped */
    DRV_CANFD_ERR_NOT_READY,  /* device not ready, or controller not in devicetree */
    DRV_CANFD_ERR_NO_FD,      /* controller has no CAN FD support */
    DRV_CANFD_ERR_TIMEOUT,
    DRV_CANFD_ERR_BUS,        /* send failed on the bus */
    DRV_CANFD_ERR_BUS_OFF,
    DRV_CANFD_ERR_FILTER,     /* no free filter slot, or filter rejected */
    DRV_CANFD_ERR_BUSY,       /* no free TX buffer (drv_canfd_send_nb)  */
    DRV_CANFD_ERR_INTERNAL
} drv_canfd_err_t;

/* CAN controller states */
typedef enum
{
    DRV_CANFD_STATE_ACTIVE,
    DRV_CANFD_STATE_WARNING,
    DRV_CANFD_STATE_PASSIVE,
    DRV_CANFD_STATE_BUS_OFF,
    DRV_CANFD_STATE_STOPPED
} drv_canfd_state_t;

/* One received frame */
typedef struct
{
    drv_canfd_ctrl_t ctrl;              /* controller it was received on */
    uint32_t time_ms;                   /* reception time (uptime, ms)   */
    uint32_t id;
    bool     ext;                        /* true = 29-bit ID, false = 11-bit */
    uint8_t  len;                        /* bytes, not the DLC code */
    uint8_t  data[DRV_CANFD_MAX_DATA];
} drv_canfd_msg_t;

/* Configuration (per controller). Controllers on one network must use the
 * same bitrates and brs setting. */
typedef struct
{
    uint32_t nominal_bps;
    uint32_t data_bps;
    bool     brs;          /* true = send frames with bit rate switching */
    bool     listen_only;  /* true = start in listen-only (no TX, no ACK, no error frames) */
    bool     loopback;     /* true = internal loopback (DRV_013, test only) */
} drv_canfd_cfg_t;

/* Status and diagnostics (per controller) */
typedef struct
{
    drv_canfd_state_t state;

    uint8_t  tec;          /* controller transmit error counter */
    uint8_t  rec;          /* controller receive error counter */

    uint32_t tx_ok;
    uint32_t tx_failed;
    uint32_t tx_pending;    /* frames handed to the controller, not yet done */
    uint32_t tx_fail_consec;/* consecutive failed transmissions              */

    uint32_t rx_ok;
    uint32_t rx_dropped;   /* internal queue was full */

    uint32_t bus_off_events;
} drv_canfd_status_t;

drv_canfd_err_t drv_canfd_init(drv_canfd_ctrl_t ctrl, const drv_canfd_cfg_t *cfg);

/*
 * Every frame is sent as CAN FD (BRS only if cfg.brs is true).
 * Valid lengths: 0-8, 12, 16, 20, 24, 32, 48, 64.
 * Any other length (e.g. 10) returns DRV_CANFD_ERR_PARAM.
 * data may be NULL only when len is 0.
 * id must fit the chosen type: <= 0x7FF (standard), <= 0x1FFFFFFF (extended).
 */
drv_canfd_err_t drv_canfd_send(drv_canfd_ctrl_t ctrl, uint32_t id, bool ext,
                               const uint8_t *data, uint8_t len,
                               uint32_t timeout_ms);

/*
 * Non-blocking send: hands the frame to the controller and returns at once.
 * DRV_CANFD_OK   = frame accepted (result counted later in tx_ok / tx_failed)
 * DRV_CANFD_ERR_BUSY = no free TX buffer, frame not sent
 * Same frame rules as drv_canfd_send().
 */
drv_canfd_err_t drv_canfd_send_nb(drv_canfd_ctrl_t ctrl, uint32_t id, bool ext,
                                  const uint8_t *data, uint8_t len);

/*
 * Mask rule: a bit set to 1 in mask must match the same bit of id.
 * Example: id 0x123, mask 0x7FF accepts only ID 0x123 (standard).
 * id 0, mask 0 accepts all frames of that ID type.
 * Received frames go into the shared RX queue (read with drv_canfd_receive_any).
 */
drv_canfd_err_t drv_canfd_add_rx(drv_canfd_ctrl_t ctrl, uint32_t id,
                                 uint32_t mask, bool ext);

/*
 * Next received frame from any controller, oldest first.
 * Returns DRV_CANFD_ERR_TIMEOUT when no frame arrives in time.
 */
drv_canfd_err_t drv_canfd_receive_any(drv_canfd_msg_t *msg, uint32_t timeout_ms);

drv_canfd_err_t drv_canfd_get_status(drv_canfd_ctrl_t ctrl, drv_canfd_status_t *st);

/*
 * Waits until the controller leaves bus-off or the timeout expires.
 * With manual recovery mode it starts the recovery itself.
 * Returns DRV_CANFD_OK at once if the controller is not bus-off.
 */
drv_canfd_err_t drv_canfd_recover(drv_canfd_ctrl_t ctrl, uint32_t timeout_ms);

#endif /* DRV_CANFD_H */
