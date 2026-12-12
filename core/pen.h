/* SPDX-License-Identifier: GPL-2.0-only */
/* Pen (stylus) reports on top of the HID field table, and their translation to absolute pointer events. */
#ifndef PEN_H
#define PEN_H
#include "hidparse.h"
#include "tsmouse.h"

struct pen_dev {
    const struct hp_layout *L;
    u8   rid;
    int  inrange, tip, barrel, eraser, invert, barrel2, press, x, y;   /* field indexes or -1 */
    long xmax, ymax, pmax;
};

struct pen_rep {
    u8   inrange, tip, barrel, eraser, invert, barrel2;
    long x, y, press;
};

/* Binds the nth (0, 1, ...) Digitizer Pen application collection, counted by report ID. Returns 0 if one with X and Y was found. */
int pen_bind(struct pen_dev *p, const struct hp_layout *L, u8 nth);

/* Returns 1 and fills r if rpt (with the report-ID byte) is a report of this pen collection, else 0. */
int pen_decode(const struct pen_dev *p, const u8 *rpt, u16 len, struct pen_rep *r);

/* Pen to pointer: hovering moves the pointer; the tip touching = button 1; the tip touching with the barrel button held = button 2
   (right); leaving the range releases whatever is down. */
struct pen_state {
    u8   inrange, btn;      /* btn: 0 none, 1 button 1, 2 button 2 */
    long lx, ly;
};
#define PEN_JITTER 16       /* device units, about 1 pixel on the Miix panel (26277 units over 1920 pixels) */

void pen_state_init(struct pen_state *s);
int  pen_feed(struct pen_state *s, const struct pen_rep *r, long xmax, long ymax, struct ptr_event ev[2]);
#endif
