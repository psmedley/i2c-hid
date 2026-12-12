#include <stdio.h>
#include <string.h>
#include "../core/tsmouse.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

static void set(struct touch_frame *f, int slot, int tip, int conf, int id, long x, long y)
{
    f->c[slot].tip = (u8)tip; f->c[slot].conf = (u8)conf; f->c[slot].id = (u16)id; f->c[slot].x = x; f->c[slot].y = y;
    if (slot + 1 > f->n) f->n = (u8)(slot + 1);
}

#define XM 11740
#define YM 6604

static int feed(struct ts_state *s, struct touch_frame *f, struct ptr_event *ev, unsigned tick)
{
    s->tick = (u16)tick;
    return ts_feed(s, f, XM, YM, ev);
}

int main(void)
{
    struct ts_state s; struct touch_frame f; struct ptr_event ev[2]; int n;
    ts_init(&s);

    memset(&f, 0, sizeof f);
    CHECK(feed(&s, &f, ev, 0) == 0, "no contact: nothing");

    /* a tap: the pointer moves on touch-down, press and release come at the lift, both at the touch-down position */
    set(&f, 0, 1, 1, 7, 1000, 2000);
    n = feed(&s, &f, ev, 100);
    CHECK(n == 1 && ev[0].moved && ev[0].buttons == 0 && ev[0].x == 1000 && ev[0].y == 2000, "touch down: only the pointer moves, no button");
    set(&f, 0, 1, 1, 7, 1030, 2020);
    CHECK(feed(&s, &f, ev, 101) == 0, "wobble inside the slop: nothing");
    set(&f, 0, 0, 1, 7, 1030, 2020);
    n = feed(&s, &f, ev, 102);
    CHECK(n == 2 && ev[0].buttons == 1 && !ev[0].moved && ev[0].x == 1000 && ev[0].y == 2000, "lift: button 1 press at the touch-down position");
    CHECK(ev[1].buttons == 0 && !ev[1].moved && ev[1].x == 1000 && ev[1].y == 2000, "... and its release at the same pixel");

    /* second tap soon after, a little off: snapped to the first pixel (double click) */
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 8, 1150, 2100);
    n = feed(&s, &f, ev, 105);
    CHECK(n == 1 && ev[0].x == 1000 && ev[0].y == 2000 && ev[0].buttons == 0, "second tap near the first lands on the first pixel");
    set(&f, 0, 0, 1, 8, 1150, 2100);
    n = feed(&s, &f, ev, 106);
    CHECK(n == 2 && ev[0].buttons == 1 && ev[0].x == 1000 && ev[1].buttons == 0 && ev[1].y == 2000, "second tap: press and release on the same pixel");

    /* a tap far away, or too late, is not snapped */
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 9, 6000, 3000);
    n = feed(&s, &f, ev, 110);
    CHECK(n == 1 && ev[0].x == 6000, "a tap far from the last one is not snapped");
    set(&f, 0, 0, 1, 9, 6000, 3000);
    feed(&s, &f, ev, 111);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 10, 6100, 3050);
    n = feed(&s, &f, ev, 111 + 40);
    CHECK(n == 1 && ev[0].x == 6100 && ev[0].y == 3050, "a tap after the double-click time is not snapped");
    set(&f, 0, 0, 1, 10, 6100, 3050);
    feed(&s, &f, ev, 111 + 41);

    /* a drag: moving past the slop presses at the touch-down position, then follows; the lift releases there */
    ts_init(&s);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 1, 3000, 3000);
    n = feed(&s, &f, ev, 200);
    CHECK(n == 1 && ev[0].buttons == 0, "drag: touch-down only moves the pointer");
    set(&f, 0, 1, 1, 1, 3003, 3002);
    CHECK(feed(&s, &f, ev, 201) == 0, "drag: jitter is ignored");
    set(&f, 0, 1, 1, 1, 3300, 3100);
    n = feed(&s, &f, ev, 202);
    CHECK(n == 2 && ev[0].buttons == 1 && !ev[0].moved && ev[0].x == 3000 && ev[0].y == 3000, "drag: leaving the slop presses button 1 at the touch-down position ...");
    CHECK(ev[1].buttons == 1 && ev[1].moved && ev[1].x == 3300 && ev[1].y == 3100, "... and moves to the finger with the button down");
    set(&f, 0, 1, 1, 1, 3400, 3300);
    n = feed(&s, &f, ev, 203);
    CHECK(n == 1 && ev[0].buttons == 1 && ev[0].moved && ev[0].x == 3400, "drag: further motion with button 1 down");
    set(&f, 1, 1, 1, 9, 5000, 5000);
    CHECK(feed(&s, &f, ev, 204) == 0, "a second finger is ignored");
    set(&f, 0, 0, 1, 1, 3400, 3300);
    n = feed(&s, &f, ev, 205);
    CHECK(n == 1 && ev[0].buttons == 0 && !ev[0].moved && ev[0].x == 3400 && ev[0].y == 3300, "drag: the lift releases where the finger was");

    /* right click: hold still for TS_HOLD_TICKS */
    ts_init(&s);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 2, 4000, 4000);
    n = feed(&s, &f, ev, 300);
    CHECK(n == 1 && ev[0].buttons == 0, "hold: touch-down moves the pointer");
    set(&f, 0, 1, 1, 2, 4010, 4005);
    CHECK(feed(&s, &f, ev, 300 + TS_HOLD_TICKS - 1) == 0, "hold: not yet");
    n = feed(&s, &f, ev, 300 + TS_HOLD_TICKS);
    CHECK(n == 2 && ev[0].buttons == 2 && !ev[0].moved && ev[0].x == 4000 && ev[0].y == 4000, "hold: after the hold time button 2 is pressed at the touch-down position ...");
    CHECK(ev[1].buttons == 0 && !ev[1].moved && ev[1].x == 4000, "... and released");
    CHECK(feed(&s, &f, ev, 300 + TS_HOLD_TICKS + 3) == 0, "hold: nothing more while the finger stays");
    set(&f, 0, 1, 1, 2, 4500, 4500);
    CHECK(feed(&s, &f, ev, 300 + TS_HOLD_TICKS + 4) == 0, "hold: moving afterwards does nothing");
    set(&f, 0, 0, 1, 2, 4500, 4500);
    CHECK(feed(&s, &f, ev, 300 + TS_HOLD_TICKS + 5) == 0, "hold: the lift does nothing (no left click)");

    /* the panel sends no reports for a motionless finger: ts_idle reaches the hold time by itself */
    ts_init(&s);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 3, 2000, 2000);
    feed(&s, &f, ev, 400);
    s.tick = (u16)(400 + TS_HOLD_TICKS - 1);
    CHECK(ts_idle(&s, XM, YM, ev) == 0, "idle: before the hold time nothing");
    s.tick = (u16)(400 + TS_HOLD_TICKS);
    n = ts_idle(&s, XM, YM, ev);
    CHECK(n == 2 && ev[0].buttons == 2 && ev[1].buttons == 0, "idle: the hold time gives the right click without a new report");
    CHECK(ts_idle(&s, XM, YM, ev) == 0, "idle: only once");
    set(&f, 0, 0, 1, 3, 2000, 2000);
    CHECK(feed(&s, &f, ev, 400 + TS_HOLD_TICKS + 1) == 0, "idle: lift after the right click does nothing");

    /* a drag is never turned into a right click; right after a drag there is no snapping */
    ts_init(&s);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 4, 3000, 3000);
    feed(&s, &f, ev, 500);
    set(&f, 0, 1, 1, 4, 3500, 3000);
    feed(&s, &f, ev, 501);
    s.tick = (u16)(500 + TS_HOLD_TICKS + 5);
    CHECK(ts_idle(&s, XM, YM, ev) == 0, "a drag never becomes a right click");
    set(&f, 0, 0, 1, 4, 3500, 3000);
    feed(&s, &f, ev, 500 + TS_HOLD_TICKS + 6);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 5, 3520, 3010);
    n = feed(&s, &f, ev, 500 + TS_HOLD_TICKS + 7);
    CHECK(n == 1 && ev[0].x == 3520, "no snapping right after a drag");

    /* palm and clamping */
    ts_init(&s);
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 0, 3, 500, 500);
    CHECK(feed(&s, &f, ev, 600) == 0, "palm (low confidence) is ignored");
    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 4, 99999, -5);
    n = feed(&s, &f, ev, 601);
    CHECK(n == 1 && ev[0].x == XM && ev[0].y == 0, "positions are clamped to the panel");

    printf(fails ? "TESTS FAILED\n" : "ALL TESTS PASSED\n");
    return fails != 0;
}
