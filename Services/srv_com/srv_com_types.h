#ifndef SRV_COM_TYPES_H
#define SRV_COM_TYPES_H

#include <stdint.h>
#include <stdbool.h>

#define SRV_COM_MAX_DATA 64U

/* Networks of the Panel Controller */
typedef enum
{
    SRV_NET_A = 0,          /* satellite network: C&DH, DAB units      */
    SRV_NET_B,              /* payload network: Panel Controller, TRMs */
    SRV_NET_COUNT
} srv_net_t;

/* Buses of one network */
typedef enum
{
    SRV_BUS_PRIMARY = 0,
    SRV_BUS_REDUNDANT,
    SRV_BUS_COUNT           /* also used as "no bus" */
} srv_bus_t;

/* Return codes */
typedef enum
{
    SRV_COM_OK = 0,
    SRV_COM_DEGRADED,       /* network usable, but not all buses available */
    SRV_COM_FAILED,         /* network not usable                          */
    SRV_COM_ERR_PARAM,
    SRV_COM_ERR_CFG,        /* configuration table invalid, nothing initialised */
    SRV_COM_ERR_NOT_INIT,
    SRV_COM_ERR_STATE,      /* e.g. network disabled or failed             */
    SRV_COM_ERR_NO_DATA,    /* nothing received yet                        */
    SRV_COM_ERR_TX          /* ABHISHEK: frame could not be handed to the controller */
} srv_com_ret_t;

/* Latest received value of a message from one node */
typedef struct
{
    uint32_t rx_time_ms;    /* when it was received (uptime) */
    uint32_t count;         /* ABHISHEK: frames stored so far; a change = new frame */
    uint8_t  len;
    uint8_t  data[SRV_COM_MAX_DATA];
} srv_com_rx_rec_t;

/* ABHISHEK: status of one bus (copy of the driver status, plain C types).
 * state: 0 active, 1 warning, 2 passive, 3 bus-off, 4 stopped */
typedef struct
{
    uint8_t  state;
    uint8_t  tec;
    uint8_t  rec;
    uint32_t tx_ok;
    uint32_t tx_failed;
    uint32_t rx_ok;
    uint32_t rx_dropped;
    uint32_t bus_off_events;
} srv_com_bus_status_t;

#endif /* SRV_COM_TYPES_H */
