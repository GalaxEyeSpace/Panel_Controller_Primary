#ifndef UI_DASH_H
#define UI_DASH_H

/*
 * ui_dash: everything that prints. Other modules never print from the
 * receive path; they post an event here and the ui thread prints it.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* Events from the receive path to the ui thread */
enum {
    UI_BTN = 1,         /* a TRM button was pressed (retry requested) */
    UI_BAD_ACK          /* stale or invalid config ack */
};

void ui_dash_init(void);                    /* starts the ui thread */
void ui_post(uint8_t type, uint8_t node, const uint8_t *v, uint8_t n);
uint32_t ui_dash_dropped(void);             /* events lost because the queue was full */

/* The TRM table. heard = bit mask of TRMs that are ONLINE. */
void ui_dash_print(uint32_t heard, bool bus_failed);

/* Text helpers */
const char *ui_state_str(uint8_t s);        /* CAN controller state */
void ui_list_str(uint32_t mask, char *buf, size_t sz);   /* "TRM 1, TRM 3" or "none" */

#endif /* UI_DASH_H */
