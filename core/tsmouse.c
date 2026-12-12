#include "tsmouse.h"

void ts_init(struct ts_state *s)
{
    s->down = 0; s->mode = TS_TOUCH; s->have_tap = 0; s->id = 0; s->tick = 0; s->last_up = 0; s->t0 = 0;
    s->lx = s->ly = s->fx = s->fy = s->ox = s->oy = 0;
}

static u16 clampu(long v, long mx)
{
    if (v < 0) v = 0;
    if (v > mx) v = mx;
    return (u16)v;
}

static long labs_(long v) { return v < 0 ? -v : v; }

static void put(struct ptr_event *e, u8 buttons, u8 moved, long x, long y, long xmax, long ymax)
{
    e->buttons = buttons; e->moved = moved; e->x = clampu(x, xmax); e->y = clampu(y, ymax);
}

int ts_feed(struct ts_state *s, const struct touch_frame *fr, long xmax, long ymax, struct ptr_event ev[2])
{
    const struct contact *c = 0;
    u8 i;

    for (i = 0; i < fr->n; i++) {
        const struct contact *k = &fr->c[i];
        if (!k->tip || !k->conf) continue;                 /* not touching, or flagged as a palm */
        if (s->down) { if (k->id == s->id) { c = k; break; } }
        else { c = k; break; }
    }

    if (!s->down) {
        long px, py;
        if (!c) return 0;
        px = c->x; py = c->y;
        /* a quick second tap next to the previous one lands on the previous pixel (double click) */
        if (s->have_tap && (u16)(s->tick - s->last_up) <= TS_SNAP_TICKS &&
            labs_(c->x - s->fx) + labs_(c->y - s->fy) <= TS_SNAP_DIST) {
            px = s->ox; py = s->oy;
        }
        s->down = 1; s->mode = TS_TOUCH; s->have_tap = 0; s->t0 = s->tick;
        s->id = c->id; s->lx = c->x; s->ly = c->y; s->fx = c->x; s->fy = c->y; s->ox = px; s->oy = py;
        put(&ev[0], 0, 1, px, py, xmax, ymax);             /* the pointer goes to the finger; no button yet */
        return 1;
    }
    if (!c) {                                              /* the tracked contact lifted */
        s->down = 0;
        if (s->mode == TS_TOUCH) {                         /* a tap: press and release at the touch-down position */
            put(&ev[0], 1, 0, s->ox, s->oy, xmax, ymax);
            put(&ev[1], 0, 0, s->ox, s->oy, xmax, ymax);
            s->have_tap = 1; s->last_up = s->tick;
            return 2;
        }
        if (s->mode == TS_DRAG) {                          /* end of a drag: release where the finger was */
            put(&ev[0], 0, 0, s->lx, s->ly, xmax, ymax);
            return 1;
        }
        return 0;                                          /* after the right click: nothing */
    }
    if (s->mode == TS_HELD) return 0;
    if (s->mode == TS_TOUCH) {
        if (labs_(c->x - s->fx) + labs_(c->y - s->fy) < TS_SLOP) {
            s->lx = c->x; s->ly = c->y;
            return ts_idle(s, xmax, ymax, ev);             /* still inside the slop: maybe the hold time is up */
        }
        s->mode = TS_DRAG;                                 /* moved far enough: press at the touch-down position, then follow */
        s->lx = c->x; s->ly = c->y;
        put(&ev[0], 1, 0, s->ox, s->oy, xmax, ymax);
        put(&ev[1], 1, 1, c->x, c->y, xmax, ymax);
        return 2;
    }
    if (labs_(c->x - s->lx) + labs_(c->y - s->ly) < TS_JITTER) return 0;
    s->lx = c->x; s->ly = c->y;
    put(&ev[0], 1, 1, c->x, c->y, xmax, ymax);
    return 1;
}

int ts_idle(struct ts_state *s, long xmax, long ymax, struct ptr_event ev[2])
{
    if (!s->down || s->mode != TS_TOUCH) return 0;
    if ((u16)(s->tick - s->t0) < TS_HOLD_TICKS) return 0;
    s->mode = TS_HELD;                                     /* press and hold: the right button, press and release */
    put(&ev[0], 2, 0, s->ox, s->oy, xmax, ymax);
    put(&ev[1], 0, 0, s->ox, s->oy, xmax, ymax);
    return 2;
}
