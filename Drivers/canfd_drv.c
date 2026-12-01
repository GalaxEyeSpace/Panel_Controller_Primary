#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/can.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <string.h>

#include "drv_canfd.h"

#ifndef CONFIG_CAN_FD_MODE
#error "canfd_drv needs CONFIG_CAN_FD_MODE=y in prj.conf"
#endif

/* ---------------------------------------------------------------------- */
/* Driver configuration                                                   */
/* ---------------------------------------------------------------------- */

#define CANFD_RX_QUEUE_SIZE 32   /* shared by all controllers */
#define CANFD_MAX_FILTERS   8

/*
 * Controller -> device mapping comes from devicetree aliases (BSP overlay):
 *   aliases { canfd-ctrl0 = &can0; canfd-ctrl1 = &can1; };
 * A missing alias leaves that controller unavailable (DRV_CANFD_ERR_NOT_READY).
 */
#define CANFD_DEV_OR_NULL(alias) \
    COND_CODE_1(DT_NODE_EXISTS(DT_ALIAS(alias)), \
                (DEVICE_DT_GET(DT_ALIAS(alias))), (NULL))

/* ---------------------------------------------------------------------- */
/* Internal state (one context per controller)                               */
/* ---------------------------------------------------------------------- */

struct canfd_ctx
{
    const struct device *dev;
    struct k_mutex      *lock;

    bool initialised;
    bool brs_enabled;
    bool manual_recovery;
    bool state_cb_added;

    int filter_count;

    atomic_t tx_ok_count;
    atomic_t tx_failed_count;
    atomic_t tx_pending;
    atomic_t tx_fail_consec;
    atomic_t rx_ok_count;
    atomic_t rx_dropped_count;
    atomic_t bus_off_count;
    atomic_t last_state;

    struct can_state_change_callback state_cb;
};

K_MUTEX_DEFINE(canfd_lock_0);
K_MUTEX_DEFINE(canfd_lock_1);
K_MUTEX_DEFINE(canfd_lock_2);

/* One RX queue for all controllers: frames are tagged with their controller */
K_MSGQ_DEFINE(canfd_rx_queue, sizeof(drv_canfd_msg_t), CANFD_RX_QUEUE_SIZE, 4);

static struct canfd_ctx canfd_ctx[DRV_CANFD_CTRL_COUNT] = {
    [DRV_CANFD_CTRL_0] = {
        .dev      = CANFD_DEV_OR_NULL(canfd_ctrl0),
        .lock     = &canfd_lock_0,
    },
    [DRV_CANFD_CTRL_1] = {
        .dev      = CANFD_DEV_OR_NULL(canfd_ctrl1),
        .lock     = &canfd_lock_1,
    },
    [DRV_CANFD_CTRL_2] = {
        .dev      = CANFD_DEV_OR_NULL(canfd_ctrl2),
        .lock     = &canfd_lock_2,
    },
};

/* ---------------------------------------------------------------------- */
/* Helpers                                                                */
/* ---------------------------------------------------------------------- */

/* Returns NULL for an invalid controller ID */
static struct canfd_ctx *get_ctx(drv_canfd_ctrl_t ctrl)
{
    if ((unsigned int)ctrl >= (unsigned int)DRV_CANFD_CTRL_COUNT) {
        return NULL;
    }

    return &canfd_ctx[ctrl];
}

static bool valid_fd_length(uint8_t len)
{
    return (len <= 8 || len == 12 || len == 16 || len == 20 ||
            len == 24 || len == 32 || len == 48 || len == 64);
}

static k_timeout_t convert_timeout(uint32_t timeout_ms)
{
    if (timeout_ms == DRV_CANFD_FOREVER) {
        return K_FOREVER;
    }

    if (timeout_ms == DRV_CANFD_NO_WAIT) {
        return K_NO_WAIT;
    }

    return K_MSEC(timeout_ms);
}

/* Zephyr error number -> driver error code */
static drv_canfd_err_t map_error(int ret)
{
    if (ret == -ETIMEDOUT || ret == -EAGAIN) {
        return DRV_CANFD_ERR_TIMEOUT;
    }

    if (ret == -ENETUNREACH) {
        return DRV_CANFD_ERR_BUS_OFF;      /* controller is bus-off */
    }

    if (ret == -ENETDOWN) {
        return DRV_CANFD_ERR_NOT_INIT;     /* controller is stopped */
    }

    if (ret == -EINVAL) {
        return DRV_CANFD_ERR_PARAM;
    }

    return DRV_CANFD_ERR_BUS;
}

static drv_canfd_state_t map_state(enum can_state state)
{
    switch (state) {
    case CAN_STATE_ERROR_ACTIVE:
        return DRV_CANFD_STATE_ACTIVE;
    case CAN_STATE_ERROR_WARNING:
        return DRV_CANFD_STATE_WARNING;
    case CAN_STATE_ERROR_PASSIVE:
        return DRV_CANFD_STATE_PASSIVE;
    case CAN_STATE_BUS_OFF:
        return DRV_CANFD_STATE_BUS_OFF;
    default:
        return DRV_CANFD_STATE_STOPPED;
    }
}

/* ---------------------------------------------------------------------- */
/* Callbacks (run in interrupt context: no printk, no blocking)           */
/* ---------------------------------------------------------------------- */

/* user_data is the controller context, set in drv_canfd_add_rx() */
static void canfd_rx_callback(const struct device *dev,
                              struct can_frame *frame,
                              void *user_data)
{
    struct canfd_ctx *ctx = user_data;
    drv_canfd_msg_t msg = {0};

    ARG_UNUSED(dev);

    msg.ctrl    = (drv_canfd_ctrl_t)(ctx - canfd_ctx);
    msg.time_ms = k_uptime_get_32();
    msg.id      = frame->id;
    msg.ext = ((frame->flags & CAN_FRAME_IDE) != 0);
    msg.len = can_dlc_to_bytes(frame->dlc);

    if (msg.len > DRV_CANFD_MAX_DATA) {
        atomic_inc(&ctx->rx_dropped_count);
        return;
    }

    memcpy(msg.data, frame->data, msg.len);

    if (k_msgq_put(&canfd_rx_queue, &msg, K_NO_WAIT) != 0) {
        atomic_inc(&ctx->rx_dropped_count);
        return;
    }

    atomic_inc(&ctx->rx_ok_count);
}

/* Result of a drv_canfd_send_nb() frame. user_data is the controller context. */
static void canfd_tx_callback(const struct device *dev, int error, void *user_data)
{
    struct canfd_ctx *ctx = user_data;

    ARG_UNUSED(dev);

    atomic_dec(&ctx->tx_pending);

    if (error == 0) {
        atomic_inc(&ctx->tx_ok_count);
        atomic_set(&ctx->tx_fail_consec, 0);
    } else {
        atomic_inc(&ctx->tx_failed_count);
        atomic_inc(&ctx->tx_fail_consec);
    }
}

/* Counts every transition into bus-off (DRV_010). The context is found
 * from the embedded callback struct, so one function serves all controllers. */
static void canfd_state_change_callback(const struct device *dev,
                                        struct can_state_change_callback *callback,
                                        enum can_state state,
                                        struct can_bus_err_cnt err_cnt)
{
    struct canfd_ctx *ctx = CONTAINER_OF(callback, struct canfd_ctx, state_cb);

    ARG_UNUSED(dev);
    ARG_UNUSED(err_cnt);

    if (state == CAN_STATE_BUS_OFF &&
        (enum can_state)atomic_get(&ctx->last_state) != CAN_STATE_BUS_OFF) {
        atomic_inc(&ctx->bus_off_count);
    }

    atomic_set(&ctx->last_state, (atomic_val_t)state);
}

/* ---------------------------------------------------------------------- */
/* Public API                                                             */
/* ---------------------------------------------------------------------- */

drv_canfd_err_t drv_canfd_init(drv_canfd_ctrl_t ctrl, const drv_canfd_cfg_t *cfg)
{
    int ret;
    can_mode_t capabilities;
    can_mode_t mode;
    drv_canfd_err_t result = DRV_CANFD_OK;
    struct canfd_ctx *ctx = get_ctx(ctrl);

    if (ctx == NULL || cfg == NULL || cfg->nominal_bps == 0 || cfg->data_bps == 0) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (ctx->dev == NULL) {
        printk("CANFD ctrl %d: no devicetree alias\n", (int)ctrl);
        return DRV_CANFD_ERR_NOT_READY;
    }

    k_mutex_lock(ctx->lock, K_FOREVER);

    if (ctx->initialised) {
        goto out;
    }

    /* Step 1: device ready? */
    if (!device_is_ready(ctx->dev)) {
        printk("CANFD ctrl %d: device not ready\n", (int)ctrl);
        result = DRV_CANFD_ERR_NOT_READY;
        goto out;
    }

    /* Step 2: does the controller support CAN FD? */
    ret = can_get_capabilities(ctx->dev, &capabilities);
    if (ret != 0) {
        printk("CANFD ctrl %d: capability check failed: %d\n", (int)ctrl, ret);
        result = DRV_CANFD_ERR_INTERNAL;
        goto out;
    }

    if ((capabilities & CAN_MODE_FD) == 0) {
        printk("CANFD ctrl %d: no CAN FD support\n", (int)ctrl);
        result = DRV_CANFD_ERR_NO_FD;
        goto out;
    }

    /* Step 3: nominal bitrate */
    ret = can_set_bitrate(ctx->dev, cfg->nominal_bps);
    if (ret != 0) {
        printk("CANFD ctrl %d: nominal bitrate failed: %d\n", (int)ctrl, ret);
        result = DRV_CANFD_ERR_PARAM;
        goto out;
    }

    /* Step 4: data bitrate */
    ret = can_set_bitrate_data(ctx->dev, cfg->data_bps);
    if (ret != 0) {
        printk("CANFD ctrl %d: data bitrate failed: %d\n", (int)ctrl, ret);
        result = DRV_CANFD_ERR_PARAM;
        goto out;
    }

    /* Step 5: mode (FD, plus loopback and manual recovery if available) */
    mode = CAN_MODE_FD;

    if (cfg->loopback) {
        mode |= CAN_MODE_LOOPBACK;
    }

    if (cfg->listen_only) {
        if ((capabilities & CAN_MODE_LISTENONLY) == 0) {
            printk("CANFD ctrl %d: no listen-only support\n", (int)ctrl);
            result = DRV_CANFD_ERR_INTERNAL;
            goto out;
        }
        mode |= CAN_MODE_LISTENONLY;
    }

    ctx->manual_recovery = false;
#ifdef CONFIG_CAN_MANUAL_RECOVERY_MODE
    if ((capabilities & CAN_MODE_MANUAL_RECOVERY) != 0) {
        mode |= CAN_MODE_MANUAL_RECOVERY;
        ctx->manual_recovery = true;
    }
#endif

    ret = can_set_mode(ctx->dev, mode);
    if (ret != 0) {
        printk("CANFD ctrl %d: mode configuration failed: %d\n", (int)ctrl, ret);
        result = DRV_CANFD_ERR_INTERNAL;
        goto out;
    }

    ctx->brs_enabled = cfg->brs;

    /* Step 6: reset counters, then register the state callback
     * (the shared RX queue is not purged: other controllers may already run) */
    atomic_set(&ctx->tx_ok_count, 0);
    atomic_set(&ctx->tx_failed_count, 0);
    atomic_set(&ctx->tx_pending, 0);
    atomic_set(&ctx->tx_fail_consec, 0);
    atomic_set(&ctx->rx_ok_count, 0);
    atomic_set(&ctx->rx_dropped_count, 0);
    atomic_set(&ctx->bus_off_count, 0);
    atomic_set(&ctx->last_state, (atomic_val_t)CAN_STATE_STOPPED);

    ctx->filter_count = 0;

    /* Register only once, so a retry after a failed init does not add it twice */
    if (!ctx->state_cb_added) {
        can_init_state_change_callback(&ctx->state_cb, canfd_state_change_callback);
        ret = can_add_state_change_callback(ctx->dev, &ctx->state_cb);
        if (ret != 0) {
            printk("CANFD ctrl %d: state callback failed: %d\n", (int)ctrl, ret);
            result = DRV_CANFD_ERR_INTERNAL;
            goto out;
        }
        ctx->state_cb_added = true;
    }

    /* Step 7: start the controller */
    ret = can_start(ctx->dev);
    if (ret != 0) {
        printk("CANFD ctrl %d: start failed: %d\n", (int)ctrl, ret);
        result = DRV_CANFD_ERR_INTERNAL;
        goto out;
    }

    atomic_set(&ctx->last_state, (atomic_val_t)CAN_STATE_ERROR_ACTIVE);
    ctx->initialised = true;
    printk("CANFD ctrl %d: CAN-FD initialised\n", (int)ctrl);

out:
    k_mutex_unlock(ctx->lock);
    return result;
}

/* Check the arguments and fill a Zephyr frame (shared by both send functions) */
static drv_canfd_err_t build_frame(struct canfd_ctx *ctx, uint32_t id, bool ext,
                                   const uint8_t *data, uint8_t len,
                                   struct can_frame *frame)
{
    if (ctx == NULL) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (!ctx->initialised) {
        return DRV_CANFD_ERR_NOT_INIT;
    }

    if ((data == NULL && len != 0) || !valid_fd_length(len)) {
        return DRV_CANFD_ERR_PARAM;
    }

    if ((!ext && id > CAN_STD_ID_MASK) ||
        (ext && id > CAN_EXT_ID_MASK)) {
        return DRV_CANFD_ERR_PARAM;
    }

    memset(frame, 0, sizeof(*frame));
    frame->id    = id;
    frame->dlc   = can_bytes_to_dlc(len);
    frame->flags = CAN_FRAME_FDF;

    if (ext) {
        frame->flags |= CAN_FRAME_IDE;
    }

    if (ctx->brs_enabled) {
        frame->flags |= CAN_FRAME_BRS;
    }

    if (len > 0) {
        memcpy(frame->data, data, len);
    }

    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_send(drv_canfd_ctrl_t ctrl,
                               uint32_t id,
                               bool ext,
                               const uint8_t *data,
                               uint8_t len,
                               uint32_t timeout_ms)
{
    int ret;
    struct can_frame frame;
    struct canfd_ctx *ctx = get_ctx(ctrl);
    drv_canfd_err_t err = build_frame(ctx, id, ext, data, len, &frame);

    if (err != DRV_CANFD_OK) {
        return err;
    }

    /*
     * Callback NULL: blocks until the frame is sent. timeout_ms only limits the
     * wait for a free TX buffer. Use drv_canfd_send_nb() in cyclic code.
     */
    ret = can_send(ctx->dev, &frame, convert_timeout(timeout_ms), NULL, NULL);
    if (ret != 0) {
        atomic_inc(&ctx->tx_failed_count);
        return map_error(ret);
    }

    atomic_inc(&ctx->tx_ok_count);
    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_send_nb(drv_canfd_ctrl_t ctrl,
                                  uint32_t id,
                                  bool ext,
                                  const uint8_t *data,
                                  uint8_t len)
{
    int ret;
    struct can_frame frame;
    struct canfd_ctx *ctx = get_ctx(ctrl);
    drv_canfd_err_t err = build_frame(ctx, id, ext, data, len, &frame);

    if (err != DRV_CANFD_OK) {
        return err;
    }

    /* Count as pending before the call: the callback may run before can_send returns */
    atomic_inc(&ctx->tx_pending);

    /* With a callback and K_NO_WAIT, can_send() copies the frame and returns at once */
    ret = can_send(ctx->dev, &frame, K_NO_WAIT, canfd_tx_callback, ctx);
    if (ret != 0) {
        atomic_dec(&ctx->tx_pending);

        if (ret == -EAGAIN) {
            return DRV_CANFD_ERR_BUSY;     /* no free TX buffer */
        }

        atomic_inc(&ctx->tx_failed_count);
        atomic_inc(&ctx->tx_fail_consec);
        return map_error(ret);
    }

    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_add_rx(drv_canfd_ctrl_t ctrl, uint32_t id, uint32_t mask, bool ext)
{
    int ret;
    struct can_filter filter = {0};
    struct canfd_ctx *ctx = get_ctx(ctrl);

    if (ctx == NULL) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (!ctx->initialised) {
        return DRV_CANFD_ERR_NOT_INIT;
    }

    if ((!ext && (id > CAN_STD_ID_MASK || mask > CAN_STD_ID_MASK)) ||
        (ext && (id > CAN_EXT_ID_MASK || mask > CAN_EXT_ID_MASK))) {
        return DRV_CANFD_ERR_PARAM;
    }

    k_mutex_lock(ctx->lock, K_FOREVER);

    if (ctx->filter_count >= CANFD_MAX_FILTERS) {
        k_mutex_unlock(ctx->lock);
        return DRV_CANFD_ERR_FILTER;
    }

    filter.id    = id;
    filter.mask  = mask;
    filter.flags = ext ? CAN_FILTER_IDE : 0U;

    /* Pass the context, so the RX callback can tag the frame with its controller */
    ret = can_add_rx_filter(ctx->dev, canfd_rx_callback, ctx, &filter);
    if (ret < 0) {
        k_mutex_unlock(ctx->lock);
        printk("CANFD ctrl %d: RX filter failed: %d\n", (int)ctrl, ret);
        return DRV_CANFD_ERR_FILTER;
    }

    ctx->filter_count++;
    k_mutex_unlock(ctx->lock);

    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_receive_any(drv_canfd_msg_t *msg, uint32_t timeout_ms)
{
    if (msg == NULL) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (k_msgq_get(&canfd_rx_queue, msg, convert_timeout(timeout_ms)) != 0) {
        return DRV_CANFD_ERR_TIMEOUT;
    }

    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_get_status(drv_canfd_ctrl_t ctrl, drv_canfd_status_t *st)
{
    int ret;
    enum can_state state;
    struct can_bus_err_cnt err_cnt;
    struct canfd_ctx *ctx = get_ctx(ctrl);

    if (ctx == NULL || st == NULL) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (!ctx->initialised) {
        return DRV_CANFD_ERR_NOT_INIT;
    }

    ret = can_get_state(ctx->dev, &state, &err_cnt);
    if (ret != 0) {
        return DRV_CANFD_ERR_INTERNAL;
    }

    st->state = map_state(state);

    st->tec = err_cnt.tx_err_cnt;
    st->rec = err_cnt.rx_err_cnt;

    st->tx_ok          = (uint32_t)atomic_get(&ctx->tx_ok_count);
    st->tx_failed      = (uint32_t)atomic_get(&ctx->tx_failed_count);
    st->tx_pending     = (uint32_t)atomic_get(&ctx->tx_pending);
    st->tx_fail_consec = (uint32_t)atomic_get(&ctx->tx_fail_consec);
    st->rx_ok          = (uint32_t)atomic_get(&ctx->rx_ok_count);
    st->rx_dropped     = (uint32_t)atomic_get(&ctx->rx_dropped_count);
    st->bus_off_events = (uint32_t)atomic_get(&ctx->bus_off_count);

    return DRV_CANFD_OK;
}

drv_canfd_err_t drv_canfd_recover(drv_canfd_ctrl_t ctrl, uint32_t timeout_ms)
{
    int ret;
    enum can_state state;
    int64_t end;
    struct canfd_ctx *ctx = get_ctx(ctrl);

    if (ctx == NULL) {
        return DRV_CANFD_ERR_PARAM;
    }

    if (!ctx->initialised) {
        return DRV_CANFD_ERR_NOT_INIT;
    }

    ret = can_get_state(ctx->dev, &state, NULL);
    if (ret != 0) {
        return DRV_CANFD_ERR_INTERNAL;
    }

    if (state != CAN_STATE_BUS_OFF) {
        return DRV_CANFD_OK;
    }

#ifdef CONFIG_CAN_MANUAL_RECOVERY_MODE
    if (ctx->manual_recovery) {
        ret = can_recover(ctx->dev, convert_timeout(timeout_ms));
        if (ret != 0) {
            return map_error(ret);
        }

        return DRV_CANFD_OK;
    }
#endif

    /* Automatic recovery: the controller recovers by itself, so wait for it */
    end = k_uptime_get() + (int64_t)timeout_ms;

    while (1) {
        ret = can_get_state(ctx->dev, &state, NULL);
        if (ret != 0) {
            return DRV_CANFD_ERR_INTERNAL;
        }

        if (state != CAN_STATE_BUS_OFF) {
            return DRV_CANFD_OK;
        }

        if (timeout_ms != DRV_CANFD_FOREVER && k_uptime_get() >= end) {
            return DRV_CANFD_ERR_TIMEOUT;
        }

        k_msleep(10);
    }
}
