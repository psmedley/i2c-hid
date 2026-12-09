#include <stdio.h>
#include <string.h>
#include "../core/tsmouse.h"

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

static void frame(struct touch_frame *f, int nc, ...)   /* helper not used: filled by hand below */
{ (void)f; (void)nc; }

static void set(struct touch_frame *f, int slot, int tip, int conf, int id, long x, long y)
{
    f->c[slot].tip = (u8)tip; f->c[slot].conf = (u8)conf; f->c[slot].id = (u16)id; f->c[slot].x = x; f->c[slot].y = y;
    if (slot + 1 > f->n) f->n = (u8)(slot + 1);
}

int main(void)
{
    struct ts_state s; struct touch_frame f; struct ptr_event ev[2]; int n;
    (void)frame;
    ts_init(&s);

    memset(&f, 0, sizeof f);
    n = ts_feed(&s, &f, 11740, 6604, ev);
    CHECK(n == 0, "no contact: nothing");

    set(&f, 0, 1, 1, 7, 1000, 2000);
    n = ts_feed(&s, &f, 11740, 6604, ev);
    CHECK(n == 2 && ev[0].moved && ev[0].buttons == 0 && ev[0].x == 1000 && ev[0].y == 2000, "touch down: move first ...");
    CHECK(ev[1].buttons == 1 && !ev[1].moved && ev[1].x == 1000, "... then button 1 press at the same spot");

    set(&f, 0, 1, 1, 7, 1003, 2002);
    CHECK(ts_feed(&s, &f, 11740, 6604, ev) == 0, "jitter below threshold is ignored");

    set(&f, 0, 1, 1, 7, 1100, 2100);
    n = ts_feed(&s, &f, 11740, 6604, ev);
    CHECK(n == 1 && ev[0].buttons == 1 && ev[0].moved && ev[0].x == 1100 && ev[0].y == 2100, "drag: motion with button down");

    set(&f, 1, 1, 1, 9, 5000, 5000);
    CHECK(ts_feed(&s, &f, 11740, 6604, ev) == 0, "a second finger is ignored");

    set(&f, 0, 0, 1, 7, 1100, 2100);
    n = ts_feed(&s, &f, 11740, 6604, ev);
    CHECK(n == 1 && ev[0].buttons == 0 && !ev[0].moved && ev[0].x == 1100, "lift: button released at last position");

    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 0, 3, 500, 500);
    CHECK(ts_feed(&s, &f, 11740, 6604, ev) == 0, "palm (low confidence) is ignored");

    memset(&f, 0, sizeof f);
    set(&f, 0, 1, 1, 4, 99999, -5);
    n = ts_feed(&s, &f, 11740, 6604, ev);
    CHECK(n == 2 && ev[0].x == 11740 && ev[0].y == 0, "positions are clamped to the panel");

    printf(fails ? "TESTS FAILED\n" : "ALL TESTS PASSED\n");
    return fails != 0;
}
