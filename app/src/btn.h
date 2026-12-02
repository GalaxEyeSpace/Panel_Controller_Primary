#ifndef BTN_H
#define BTN_H

#include <stdbool.h>

/* Master button (sw0): one press sends the beam config to all TRMs.
 * Returns false if the board has no usable sw0. */
bool btn_init(void);

#endif /* BTN_H */
