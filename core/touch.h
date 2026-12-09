/* Digitizer (touch screen / touch pad) report decoding on top of the HID field table. */
#ifndef TOUCH_H
#define TOUCH_H
#include "hidparse.h"

#define TOUCH_MAXF 10

struct contact {
    u8   tip;          /* finger touching */
    u8   conf;         /* 1 unless the device flags the contact as a palm / low confidence */
    u16  id;
    long x, y;
};

struct touch_frame {
    u8   n;            /* contact slots present in this report */
    u8   count;        /* contact count reported by the device (may exceed n for split reports) */
    struct contact c[TOUCH_MAXF];
};

struct touch_dev {
    const struct hp_layout *L;
    u8   rid;
    u8   nf;
    int  tip[TOUCH_MAXF], conf[TOUCH_MAXF], id[TOUCH_MAXF], x[TOUCH_MAXF], y[TOUCH_MAXF];
    int  count;        /* field index or -1 */
    long xmax, ymax;
};

/* app_usage: 4 = touch screen, 5 = touch pad. Returns 0 if a usable finger layout was found. */
int touch_bind(struct touch_dev *t, const struct hp_layout *L, u16 app_usage);

/* Returns 1 and fills fr if rpt (with report-ID byte) is a touch report for this device, else 0. */
int touch_decode(const struct touch_dev *t, const u8 *rpt, u16 len, struct touch_frame *fr);
#endif
