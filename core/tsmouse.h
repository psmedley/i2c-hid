/* Touch screen -> absolute pointer events: the first confident contact is the "mouse".
 *   touch down        : the pointer moves to the finger, no button yet
 *   lift soon after   : a tap = button 1 press and release at the touch-down position (a quick second tap near the first one lands
 *                       on the same pixel, so it is a double click)
 *   move > TS_SLOP    : a drag = button 1 press at the touch-down position, then the pointer follows the finger, release at the lift
 *   hold TS_HOLD_TICKS: press and hold = button 2 (right button) press and release at the touch-down position, once; nothing more
 *                       until the finger is lifted
 */
#ifndef TSMOUSE_H
#define TSMOUSE_H
#include "touch.h"

struct ptr_event {
    u8  buttons;       /* bit0 = button 1, bit1 = button 2 (right) */
    u8  moved;         /* position changed (or is being set) with this event */
    u16 x, y;          /* absolute device position, 0-based */
};

struct ts_state {
    u8   down;
    u8   mode;         /* TS_TOUCH: undecided, TS_DRAG: button 1 is down and follows the finger, TS_HELD: the right click was sent */
    u8   have_tap;     /* the previous touch was a tap that ended at last_up */
    u16  id;
    u16  tick;         /* set by the caller before ts_feed / ts_idle: free-running, 32 ms units of real time */
    u16  last_up;      /* tick of the last tap's lift */
    u16  t0;           /* tick of the touch-down */
    long lx, ly;       /* last raw position of the tracked finger */
    long fx, fy;       /* raw position of the touch-down */
    long ox, oy;       /* position reported at touch-down (the press and the release of a tap use it) */
};

#define TS_TOUCH 0
#define TS_DRAG  1
#define TS_HELD  2

#define TS_JITTER 6    /* device units (about 0.15 mm on a 13.3" panel) */
/* A finger is never perfectly still. Until it moves more than TS_SLOP units (Manhattan) from where it touched down the pointer
   stays put, so a tap is one click at one pixel. The Miix panel is 10508 units over 1920 pixels (about 5.5 units per pixel). */
#define TS_SLOP        80
/* A new touch within TS_SNAP_TICKS (about 600 ms) and TS_SNAP_DIST units of the previous tap is placed on the previous tap's pixel,
   so two quick taps give a double click even when the finger lands a few millimetres off. */
#define TS_SNAP_TICKS  19
#define TS_SNAP_DIST   250
/* A finger held still for TS_HOLD_TICKS (about 700 ms) is a right click. */
#define TS_HOLD_TICKS  22

void ts_init(struct ts_state *s);

/* Feeds one decoded frame; writes 0..2 events to ev[] and returns how many. xmax/ymax clamp the position. */
int ts_feed(struct ts_state *s, const struct touch_frame *fr, long xmax, long ymax, struct ptr_event ev[2]);

/* Call without a new frame (a timer tick, s->tick up to date): a still finger that reaches the hold time gives the right click even if
   the panel stops sending reports for a motionless finger.  Returns 0 or 2 events. */
int ts_idle(struct ts_state *s, long xmax, long ymax, struct ptr_event ev[2]);
#endif
