/* Host test: parse the REAL Wacom 056A:4840 report descriptor and decode synthetic touch reports built from it. */
#include <stdio.h>
#include <string.h>
#include "../core/touch.h"
#include "wacom_desc.h"

static struct hp_layout L;
static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

int main(void)
{
    struct touch_dev t;
    struct touch_frame fr;
    u8 rpt[40];
    u16 i, maxbits = 0;
    int rc, nmouse = 0;

    rc = hp_parse(wacom_desc, (u16)sizeof wacom_desc, &L);
    CHECK(rc == 0, "descriptor parses");
    printf("      %u input fields\n", L.n);

    rc = touch_bind(&t, &L, 4);
    CHECK(rc == 0, "touch screen layout bound");
    CHECK(t.rid == 0x0C, "touch report ID is 0x0C");
    CHECK(t.nf == 5, "5 finger slots");
    CHECK(t.xmax == 0x2DDC && t.ymax == 0x19CC, "logical extents 11740 x 6604 (29.35 x 16.51 cm)");
    CHECK(t.count >= 0, "contact count field present");

    for (i = 0; i < L.n; i++)
        if (L.f[i].rid == 0x0C && L.f[i].off + L.f[i].size > maxbits) maxbits = (u16)(L.f[i].off + L.f[i].size);
    CHECK(maxbits / 8 == 40, "report 0x0C is 40 bytes (matches max input 0x2A = 40 + 2 length bytes)");

    for (i = 0; i < L.n; i++)
        if (L.f[i].app_page == 0x01 && L.f[i].app_usage == 0x02) nmouse++;
    CHECK(nmouse == 4, "absolute mouse collection: 2 buttons + X + Y");

    /* synthetic report: 1 contact, finger slot 0: tip+confidence, id 3, x=0x1234, y=0x0567 */
    memset(rpt, 0, sizeof rpt);
    rpt[0] = 0x0C; rpt[2] = 1;
    rpt[3] = 0x05; rpt[4] = 3; rpt[5] = 0; rpt[6] = 0x34; rpt[7] = 0x12; rpt[8] = 0x67; rpt[9] = 0x05;
    rc = touch_decode(&t, rpt, sizeof rpt, &fr);
    CHECK(rc == 1 && fr.count == 1 && fr.n == 5, "touch report recognised");
    CHECK(fr.c[0].tip == 1 && fr.c[0].conf == 1 && fr.c[0].id == 3, "contact 0: tip, confident, id 3");
    CHECK(fr.c[0].x == 0x1234 && fr.c[0].y == 0x0567, "contact 0 at (4660, 1383)");
    CHECK(fr.c[1].tip == 0, "slot 1 empty");

    /* second finger in slot 1 (bytes 10..16) */
    rpt[2] = 2; rpt[10] = 0x05; rpt[11] = 4; rpt[13] = 0x00; rpt[14] = 0x20; rpt[15] = 0x00; rpt[16] = 0x10;
    touch_decode(&t, rpt, sizeof rpt, &fr);
    CHECK(fr.c[1].tip == 1 && fr.c[1].id == 4 && fr.c[1].x == 0x2000 && fr.c[1].y == 0x1000, "contact 1 decoded");

    /* a mouse report (ID 1) must not decode as touch */
    memset(rpt, 0, sizeof rpt); rpt[0] = 0x01;
    CHECK(touch_decode(&t, rpt, 6, &fr) == 0, "report ID 1 is not a touch report");

    printf(fails ? "TESTS FAILED\n" : "ALL TESTS PASSED\n");
    return fails != 0;
}
