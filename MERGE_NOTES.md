# Merge notes: 5-TRM panel code in the layered structure

Layers: `Drivers` -> `Services/srv_com` -> `app/src`. `Common/proto.h` is shared
with the TRM firmware (IDs, 16 byte health, CRC-8).

## Where the old code went

| Old (app_panel.c etc.) | New file |
|---|---|
| canfd_init, add_rx, rx thread, send_frame, bus-off recovery | Services/srv_com (shadow's code) + srv_com_cfg.c tables |
| handle_health/status/heartbeat/btn, trm_data, fresh, heard | app/src/trm_mgr.c/.h |
| cycle thread: ONLINE changes, CAN-A failure, dashboard call | app/src/link_mon.c/.h |
| NMT wake-up block | app/src/nmt_ctl.c/.h |
| send_config, ack handling, cfg thread, retries | app/src/cfg_push.c/.h |
| print_trm_status, ui thread, state_str, list_str | app/src/ui_dash.c/.h |
| master button | app/src/btn.c/.h |
| main (init + banner + housekeeping) | app/src/app_sm.c (state machine INIT/START/RUN/ERROR), main.c only calls it |
| proto.h | Common/proto.h (unchanged except one comment) |
| Kconfig options | Kconfig (panel options only) |

Not moved: app_trm.c (TRM firmware, separate project), app_master/app_slave/
test_loopback (driver tests, old single-controller driver).

## Changes in shadow's code (all marked `ABHISHEK` or listed here)

Drivers: **none**. `Drivers/drv_canfd.h` is a one-line wrapper because the
header file is named canfd_drv.h but the code includes "drv_canfd.h".

Services/srv_com:
1. `srv_com_types.h`: `SRV_COM_ERR_TX` (end of enum), `count` in `srv_com_rx_rec_t`
   (new-frame marker), `srv_com_bus_status_t`.
2. `srv_com.c`: `rec.count++` in store_frame; new `srv_com_send()` (on-demand TX
   on the active bus, thread safe), `srv_com_set_tx_data()` (payload of a periodic
   message, used when the table has no pack callback), `srv_com_get_bus_status()`,
   `srv_com_recover()`.
3. `srv_com.h`: the four prototypes.
4. `srv_com_msg.h`: TX = MASTER_STATUS only (PC heartbeat 0x100 and wake-up 0x050
   placeholders removed); RX = heartbeat, status, health, cfg ack, button.
5. `srv_com_cfg.c`: IDs from proto.h (health 0x180, status 0x280, ack 0x100,
   button 0x120, heartbeat 0x700), 5 RX filters (mask 0x7F0), node_count 9
   (node 1..8, index 0 unused), MASTER_STATUS 0x140 every 500 ms with
   no pack callback: the app gives the payload with `srv_com_set_tx_data()`
   (Services never call the application).

## Open points for shadow

- Health 0x180 / status 0x280 is the tested protocol; the base table had them swapped.
- Node masks are one byte (max 8 TRM). 28 TRMs need 4-byte masks (protocol change).
- srv_com keeps only the latest frame; the app polls every 5 ms and detects new
  frames with `rec.count`. A "new frame" event would remove the polling.
- Overlay: aliases canfd-ctrl0 (MCAN0) and canfd-ctrl1 (MCAN1). PB2/PB3 free on
  the XULT is not verified.
