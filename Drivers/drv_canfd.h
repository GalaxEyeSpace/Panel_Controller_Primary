#ifndef DRV_CANFD_WRAPPER_H
#define DRV_CANFD_WRAPPER_H

/* The driver header in the repo is named canfd_drv.h, but srv_com and the
 * driver source include "drv_canfd.h". This wrapper makes both names work
 * without touching the driver. Delete this file if the driver header is
 * renamed to drv_canfd.h. */
#include "canfd_drv.h"

#endif /* DRV_CANFD_WRAPPER_H */
