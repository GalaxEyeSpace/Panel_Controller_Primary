
#ifndef PROTO_H
#define PROTO_H

/*
 * Shared CAN-FD protocol for:
 *   - Panel Controller (SAMV71 master)
 *   - TRM controllers (MCXN236 slaves)
 *
 * Standard 11-bit CAN identifiers. Lower CAN ID = higher arbitration priority.
 *
 *  CAN ID          Name            Direction        Period      Payload
 *  -----------------------------------------------------------------------
 *  0x000           NMT             Master -> TRM    on event    2 bytes
 *  0x100 + node    CFG_ACK         TRM -> Master    on event    4 bytes
 *  0x120 + node    BTN_EVENT       TRM -> Master    on event    2 bytes
 *  0x140           MASTER_STATUS   Master -> All    500 ms      3 bytes
 *  0x180 + node    TRM_HEALTH      TRM -> Master    500 ms     16 bytes
 *  0x200           CFG             Master -> All    on button  12 bytes
 *  0x280 + node    TRM_STATUS      TRM -> Master    500 ms      8 bytes
 *  0x700 + node    TRM_HEARTBEAT   TRM -> Master    500 ms      1 byte
 *
 * Health, status and heartbeat IDs and the 500 ms period are as specified
 * by the team. The 500 ms period is CONFIG_HEALTH_PERIOD_MS.
 *
 * Start-up sequence (CANopen style NMT wake-up):
 *   1. TRM boots into PRE-OPERATIONAL and sends only its heartbeat, every
 *      500 ms.
 *   2. The panel controller sees the heartbeat (NMT state 0x7F) and sends
 *      the NMT command START (0x000, [0x01, node]); node 0 = all TRMs.
 *   3. The TRM goes OPERATIONAL (0x05) and from then on publishes health
 *      and status every 500 ms, besides the heartbeat.
 *   The panel sends START once per TRM and PRE-OP episode
 *   (CONFIG_WAKE_MAX_TRIES=1). A TRM that restarts or returns after a loss
 *   starts a new episode and gets one new START.
 *
 * NMT (0x000), 2 bytes
 *   [0] command: 0x01 START (wake up), 0x02 STOP, 0x80 PRE-OPERATIONAL
 *   [1] target node id, 0 = all nodes
 *
 * Node IDs: 1..CONFIG_TRM_COUNT (maximum 8). Every sender uses its own ID.
 *
 * TRM_HEALTH (0x180 + node), 16 bytes (DLC 10)
 *   [0] node id
 *   [1] CAN state (0 active, 1 warning, 2 passive, 3 bus-off)
 *   [2] transmit error counter (TEC)
 *   [3] receive error counter (REC)
 *   [4] tx_failed count      (saturates at 255)
 *   [5] rx_dropped count     (saturates at 255)
 *   [6] bus-off events       (saturates at 255)
 *   [7] health flags         (HF_* bits below)
 *   [8..11] health frame counter, 32 bit little endian (counts frames sent
 *           by this TRM; the master uses it to detect lost frames)
 *   [12..14] reserved (0)
 *   [15] CRC-8 over bytes 0..14 (proto_crc8), end-to-end check of the
 *        16 byte payload
 *
 * TRM_STATUS (0x280 + node), 8 bytes
 *   [0] node id
 *   [1] TRM state (TRM_STATE_* below)
 *   [2] sequence number of the stored beam config (0 = none yet)
 *   [3] CRC-8 of the stored beam config
 *   [4] uptime in seconds, low byte
 *   [5] uptime in seconds, high byte
 *   [6] retry requests sent (saturates at 255)
 *   [7] reserved (0)
 *
 * TRM_HEARTBEAT (0x700 + node), 1 byte (as in CANopen)
 *   [0] NMT state (NMT_STATE_* below): 0x7F PRE-OP, 0x05 OPERATIONAL,
 *       0x04 STOPPED
 *   The node id is in the CAN ID. TRM state and uptime are in TRM_STATUS.
 *   The master counts missed heartbeats from the time gap between frames.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

/* ---------------- CAN identifiers ---------------- */

#define ID_NMT              0x000U
#define ID_CFG_ACK_BASE     0x100U
#define ID_BTN_BASE         0x120U
#define ID_MASTER_STATUS    0x140U
#define ID_TRM_HEALTH_BASE  0x180U
#define ID_CFG              0x200U
#define ID_TRM_STATUS_BASE  0x280U
#define ID_TRM_HB_BASE      0x700U

/* ---------------- Payload lengths ---------------- */

#define CFG_DATA_LEN        8U
#define CFG_FRAME_LEN       12U

#define NMT_LEN             2U
#define ACK_LEN             4U
#define STATUS_LEN          3U      /* MASTER_STATUS */
#define BTN_LEN             2U

#define TRM_HEALTH_LEN      16U
#define TRM_STATUS_LEN      8U
#define TRM_HB_LEN          1U

#define MAX_TRM             8U

/* Node bitmask: Node 1 = bit 0, Node 2 = bit 1, etc. */
#define NODE_BIT(n)         (1U << ((n) - 1U))

/* ---------------- NMT commands and states ---------------- */

#define NMT_CMD_START       0x01U   /* wake up: go OPERATIONAL */
#define NMT_CMD_STOP        0x02U   /* stop health and status */
#define NMT_CMD_PREOP       0x80U   /* back to PRE-OPERATIONAL */
#define NMT_NODE_ALL        0U      /* node id 0 addresses every TRM */

#define NMT_STATE_STOPPED   0x04U
#define NMT_STATE_OPERATIONAL 0x05U
#define NMT_STATE_PREOP     0x7FU   /* heartbeat only, waiting for wake-up */

/* ---------------- Button events ---------------- */

#define BTN_EVT_RETRY       1U

/* ---------------- TRM state (status byte 1) ---------------- */

#define TRM_STATE_BOOT        0U
#define TRM_STATE_WAIT_CFG    1U   /* running, no beam config yet */
#define TRM_STATE_CONFIGURED  2U   /* beam config received and stored */

/* ---------------- Health flags ---------------- */

#define HF_CFG_VALID      (1U << 0)  /* a beam config is stored */
#define HF_BUTTON_OK      (1U << 1)  /* retry button initialised */
#define HF_TX_ERROR       (1U << 2)  /* last periodic send failed */
#define HF_MASTER_SEEN    (1U << 3)  /* MASTER_STATUS received recently */

/* ---------------- Small helpers ---------------- */

static inline uint8_t proto_sat8(uint32_t v)
{
    return (v > 255U) ? 255U : (uint8_t)v;
}

static inline void proto_put_u16le(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)(v >> 8);
}

static inline void proto_put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)(v >> 24);
}

static inline uint16_t proto_get_u16le(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t proto_get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---------------- CRC-8 ---------------- */

/*
 * CRC-8: polynomial 0x07, initial value 0x00.
 * Used as an additional end-to-end data integrity check.
 */
static inline uint8_t proto_crc8(const uint8_t *d, size_t n)
{
    uint8_t crc = 0U;

    while (n--) {
        crc ^= *d++;

        for (int i = 0; i < 8; i++) {
            if (crc & 0x80U) {
                crc = (uint8_t)((crc << 1) ^ 0x07U);
            } else {
                crc = (uint8_t)(crc << 1);
            }
        }
    }

    return crc;
}

/* ---------------- Configuration frame ---------------- */

/*
 * Byte 0      Sequence number
 * Byte 1      Target TRM bitmask
 * Byte 2-9    Configuration data
 * Byte 10     CRC-8 over bytes 0..9
 * Byte 11     Reserved
 */
static inline void proto_pack_cfg(
    uint8_t f[CFG_FRAME_LEN],
    uint8_t seq,
    uint8_t target_mask,
    const uint8_t cfg[CFG_DATA_LEN])
{
    f[0] = seq;
    f[1] = target_mask;

    memcpy(&f[2], cfg, CFG_DATA_LEN);

    f[10] = proto_crc8(f, 10);
    f[11] = 0U;
}

/* Validate length and CRC. Returns true when the frame is valid. */
static inline bool proto_unpack_cfg(
    const uint8_t *f,
    uint8_t len,
    uint8_t *seq,
    uint8_t *target_mask,
    uint8_t cfg[CFG_DATA_LEN])
{
    if (len != CFG_FRAME_LEN) {
        return false;
    }

    if (proto_crc8(f, 10) != f[10]) {
        return false;
    }

    *seq = f[0];
    *target_mask = f[1];

    memcpy(cfg, &f[2], CFG_DATA_LEN);

    return true;
}

#endif /* PROTO_H */
