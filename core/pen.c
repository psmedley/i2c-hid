/* SPDX-License-Identifier: GPL-2.0-only */
#include "pen.h"

static long labs2(long v) { return v < 0 ? -v : v; }

int pen_bind(struct pen_dev *p, const struct hp_layout *L, u8 nth)
{
    u16 i, k;
    u8  seen[8], nseen = 0, want = 0, have = 0;

    p->L = L; p->rid = 0; p->xmax = p->ymax = p->pmax = 0;
    p->inrange = p->tip = p->barrel = p->eraser = p->invert = p->barrel2 = p->press = p->x = p->y = -1;

    for (i = 0; i < L->n; i++) {                    /* the report IDs of the pen collections, in descriptor order */
        const struct hp_field *f = &L->f[i];
        u8 dup = 0;

        if (f->app_page != 0x0D || f->app_usage != 0x02) continue;
        for (k = 0; k < nseen; k++) if (seen[k] == f->rid) dup = 1;
        if (!dup && nseen < 8) seen[nseen++] = f->rid;
    }
    if (nth >= nseen) return -1;
    want = seen[nth];

    for (i = 0; i < L->n; i++) {
        const struct hp_field *f = &L->f[i];

        if (f->app_page != 0x0D || f->app_usage != 0x02 || f->rid != want) continue;
        if (f->upage == 0x0D) {
            switch (f->usage) {
            case 0x32: p->inrange = (int)i; break;
            case 0x42: p->tip = (int)i; break;
            case 0x44: p->barrel = (int)i; break;
            case 0x45: p->eraser = (int)i; break;
            case 0x3C: p->invert = (int)i; break;
            case 0x5A: p->barrel2 = (int)i; break;
            case 0x30: p->press = (int)i; p->pmax = f->lmax; break;
            }
        } else if (f->upage == 0x01) {
            if (f->usage == 0x30) { p->x = (int)i; if (f->lmax > p->xmax) p->xmax = f->lmax; }
            if (f->usage == 0x31) { p->y = (int)i; if (f->lmax > p->ymax) p->ymax = f->lmax; }
        }
    }
    have = (u8)(p->x >= 0 && p->y >= 0);
    p->rid = want;
    return have ? 0 : -1;
}

int pen_decode(const struct pen_dev *p, const u8 *rpt, u16 len, struct pen_rep *r)
{
    if (!len || p->x < 0 || p->y < 0 || rpt[0] != p->rid) return 0;
    r->x = hp_get(&p->L->f[p->x], rpt, len);
    r->y = hp_get(&p->L->f[p->y], rpt, len);
    r->inrange = p->inrange >= 0 ? (u8)(hp_get(&p->L->f[p->inrange], rpt, len) != 0) : 1;
    r->tip     = p->tip     >= 0 ? (u8)(hp_get(&p->L->f[p->tip], rpt, len) != 0) : 0;
    r->barrel  = p->barrel  >= 0 ? (u8)(hp_get(&p->L->f[p->barrel], rpt, len) != 0) : 0;
    r->eraser  = p->eraser  >= 0 ? (u8)(hp_get(&p->L->f[p->eraser], rpt, len) != 0) : 0;
    r->invert  = p->invert  >= 0 ? (u8)(hp_get(&p->L->f[p->invert], rpt, len) != 0) : 0;
    r->barrel2 = p->barrel2 >= 0 ? (u8)(hp_get(&p->L->f[p->barrel2], rpt, len) != 0) : 0;
    r->press   = p->press   >= 0 ? hp_get(&p->L->f[p->press], rpt, len) : 0;
    return 1;
}

void pen_state_init(struct pen_state *s) { s->inrange = 0; s->btn = 0; s->lx = s->ly = 0; }

static void put(struct ptr_event *e, u8 buttons, u8 moved, long x, long y, long xmax, long ymax)
{
    if (x < 0) x = 0;
    if (x > xmax) x = xmax;
    if (y < 0) y = 0;
    if (y > ymax) y = ymax;
    e->buttons = buttons; e->moved = moved; e->x = (u16)x; e->y = (u16)y;
}

int pen_feed(struct pen_state *s, const struct pen_rep *r, long xmax, long ymax, struct ptr_event ev[2])
{
    u8  want;
    int n = 0;

    if (!r->inrange) {                              /* the pen left the range: let go of whatever was down */
        if (s->btn) put(&ev[n++], 0, 0, s->lx, s->ly, xmax, ymax);
        s->btn = 0; s->inrange = 0;
        return n;
    }
    want = 0;
    if (r->tip) want = (u8)(r->barrel ? 2 : 1);     /* barrel button + tip = right button */
    if (want != s->btn) {
        if (s->btn) put(&ev[n++], 0, 0, s->lx, s->ly, xmax, ymax);      /* release at the last position */
        s->btn = want; s->inrange = 1; s->lx = r->x; s->ly = r->y;
        if (want) put(&ev[n++], want, 0, r->x, r->y, xmax, ymax);       /* press where the tip touched */
        else if (!n) put(&ev[n++], 0, 1, r->x, r->y, xmax, ymax);
        return n;
    }
    if (s->inrange && labs2(r->x - s->lx) + labs2(r->y - s->ly) < PEN_JITTER) return 0;
    s->lx = r->x; s->ly = r->y; s->inrange = 1;
    put(&ev[0], s->btn, 1, r->x, r->y, xmax, ymax);  /* hover (no button) or drag (button 1 / 2 down) */
    return 1;
}
