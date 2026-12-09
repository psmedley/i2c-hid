/* Touch screen -> absolute pointer events: first confident contact is the "mouse", touching = button 1 down. */
#ifndef TSMOUSE_H
#define TSMOUSE_H
#include "touch.h"

struct ptr_event {
    u8  buttons;       /* bit0 = button 1 */
    u8  moved;         /* position changed (or is being set) with this event */
    u16 x, y;          /* absolute device position, 0-based */
};

struct ts_state {
    u8   down;
    u16  id;
    long lx, ly;
};

#define TS_JITTER 6    /* device units (about 0.15 mm on a 13.3" panel) */

void ts_init(struct ts_state *s);

/* Feeds one decoded frame; writes 0..2 events to ev[] and returns how many. xmax/ymax clamp the position. */
int ts_feed(struct ts_state *s, const struct touch_frame *fr, long xmax, long ymax, struct ptr_event ev[2]);
#endif
