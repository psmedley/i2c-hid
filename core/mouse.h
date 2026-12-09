/* Relative HID mouse report decoding (buttons, X, Y, wheel) on top of the HID field table. */
#ifndef MOUSE_H
#define MOUSE_H
#include "hidparse.h"

struct mouse_dev {
    const struct hp_layout *L;
    u8   rid;
    int  btn[3];       /* field indexes for buttons 1..3, or -1 */
    int  x, y, wheel, pan;
};

struct mouse_ev {
    u8   buttons;      /* bit0 left, bit1 right, bit2 middle */
    long dx, dy, wheel, pan;
};

/* Binds the first Generic Desktop Mouse (0x01/0x02) application collection that has relative X and Y.
 * Returns 0 on success. */
int mouse_bind(struct mouse_dev *m, const struct hp_layout *L);

/* Returns 1 and fills ev when rpt (with report-ID byte) is the mouse report, else 0. */
int mouse_decode(const struct mouse_dev *m, const u8 *rpt, u16 len, struct mouse_ev *ev);
#endif
