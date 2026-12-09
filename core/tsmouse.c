#include "tsmouse.h"

void ts_init(struct ts_state *s) { s->down = 0; s->id = 0; s->lx = s->ly = 0; }

static u16 clampu(long v, long mx)
{
    if (v < 0) v = 0;
    if (v > mx) v = mx;
    return (u16)v;
}

static long labs_(long v) { return v < 0 ? -v : v; }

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
        if (!c) return 0;
        s->down = 1; s->id = c->id; s->lx = c->x; s->ly = c->y;
        ev[0].buttons = 0; ev[0].moved = 1; ev[0].x = clampu(c->x, xmax); ev[0].y = clampu(c->y, ymax);
        ev[1] = ev[0];
        ev[1].buttons = 1; ev[1].moved = 0;                /* press at the new position */
        return 2;
    }
    if (!c) {                                              /* the tracked contact lifted */
        s->down = 0;
        ev[0].buttons = 0; ev[0].moved = 0; ev[0].x = clampu(s->lx, xmax); ev[0].y = clampu(s->ly, ymax);
        return 1;
    }
    if (labs_(c->x - s->lx) + labs_(c->y - s->ly) < TS_JITTER) return 0;
    s->lx = c->x; s->ly = c->y;
    ev[0].buttons = 1; ev[0].moved = 1; ev[0].x = clampu(c->x, xmax); ev[0].y = clampu(c->y, ymax);
    return 1;
}
