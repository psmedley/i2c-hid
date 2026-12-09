/* Host test: REAL Alps 044E:120A descriptor, relative mouse decoding with reports seen on the hardware. */
#include <stdio.h>
#include "../core/mouse.h"
#include "../core/touch.h"
#include "alps_desc.h"

static struct hp_layout L;
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

int main(void)
{
    struct mouse_dev m;
    struct mouse_ev ev;
    u8 r1[6] = {0x01, 0x00, 0x0C, 0x06, 0x00, 0x00};
    u8 r2[6] = {0x01, 0x00, 0xFF, 0xF7, 0x00, 0x00};
    u8 r3[6] = {0x01, 0x05, 0x00, 0x00, 0xFF, 0x00};
    u8 r4[6] = {0x08, 0x00, 0x00, 0x00, 0x00, 0x00};

    CHECK(hp_parse(alps_desc, (u16)sizeof alps_desc, &L) == 0, "Alps descriptor parses");
    CHECK(mouse_bind(&m, &L) == 0, "mouse layout bound");
    CHECK(m.rid == 1, "mouse report ID 1");
    CHECK(m.btn[0] >= 0 && m.btn[1] >= 0 && m.btn[2] >= 0, "three buttons");
    CHECK(m.wheel >= 0, "wheel present");
    CHECK(mouse_decode(&m, r1, 6, &ev) && ev.dx == 12 && ev.dy == 6 && ev.buttons == 0, "dx=12 dy=6");
    CHECK(mouse_decode(&m, r2, 6, &ev) && ev.dx == -1 && ev.dy == -9, "dx=-1 dy=-9 (sign extension)");
    CHECK(mouse_decode(&m, r3, 6, &ev) && ev.buttons == 5 && ev.wheel == -1, "left+middle, wheel -1");
    CHECK(mouse_decode(&m, r4, 6, &ev) == 0, "report ID 8 is not the mouse report");
    printf(fails ? "TESTS FAILED\n" : "ALL TESTS PASSED\n");
    return fails != 0;
}
