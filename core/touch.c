#include "touch.h"

int touch_bind(struct touch_dev *t, const struct hp_layout *L, u16 app_usage)
{
    u16 i;
    u8  k, nf = 0;

    t->L = L; t->rid = 0; t->nf = 0; t->count = -1; t->xmax = t->ymax = 0;
    for (k = 0; k < TOUCH_MAXF; k++)
        t->tip[k] = t->conf[k] = t->id[k] = t->x[k] = t->y[k] = -1;

    for (i = 0; i < L->n; i++) {
        const struct hp_field *f = &L->f[i];

        if (f->app_page != 0x0D || f->app_usage != app_usage) continue;
        t->rid = f->rid;
        if (f->finger == HP_NOFINGER) {
            if (f->upage == 0x0D && f->usage == 0x54) t->count = (int)i;
            continue;
        }
        if (f->finger >= TOUCH_MAXF) continue;
        k = f->finger;
        if (f->upage == 0x0D && f->usage == 0x42) t->tip[k] = (int)i;
        else if (f->upage == 0x0D && f->usage == 0x47) t->conf[k] = (int)i;
        else if (f->upage == 0x0D && f->usage == 0x51) t->id[k] = (int)i;
        else if (f->upage == 0x01 && f->usage == 0x30) { t->x[k] = (int)i; if (f->lmax > t->xmax) t->xmax = f->lmax; }
        else if (f->upage == 0x01 && f->usage == 0x31) { t->y[k] = (int)i; if (f->lmax > t->ymax) t->ymax = f->lmax; }
    }
    for (k = 0; k < TOUCH_MAXF; k++)
        if (t->x[k] >= 0 && t->y[k] >= 0) nf = (u8)(k + 1);
    t->nf = nf;
    return nf ? 0 : -1;
}

int touch_decode(const struct touch_dev *t, const u8 *rpt, u16 len, struct touch_frame *fr)
{
    u8 k, n = 0;

    if (!len || (t->rid && rpt[0] != t->rid)) return 0;
    for (k = 0; k < t->nf; k++) {
        struct contact *c = &fr->c[n];

        if (t->x[k] < 0 || t->y[k] < 0) continue;
        c->x = hp_get(&t->L->f[t->x[k]], rpt, len);
        c->y = hp_get(&t->L->f[t->y[k]], rpt, len);
        c->tip  = t->tip[k]  >= 0 ? (u8)(hp_get(&t->L->f[t->tip[k]], rpt, len) != 0) : 1;
        c->conf = t->conf[k] >= 0 ? (u8)(hp_get(&t->L->f[t->conf[k]], rpt, len) != 0) : 1;
        c->id   = t->id[k]   >= 0 ? (u16)hp_get(&t->L->f[t->id[k]], rpt, len) : k;
        n++;
    }
    fr->n = n;
    fr->count = t->count >= 0 ? (u8)hp_get(&t->L->f[t->count], rpt, len) : n;
    return 1;
}
