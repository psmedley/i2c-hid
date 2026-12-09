#include "mouse.h"

int mouse_bind(struct mouse_dev *m, const struct hp_layout *L)
{
    u16 i;
    int found = 0;
    m->L = L; m->rid = 0;
    m->btn[0] = m->btn[1] = m->btn[2] = -1;
    m->x = m->y = m->wheel = m->pan = -1;
    for (i = 0; i < L->n; i++) {
        const struct hp_field *f = &L->f[i];
        if (f->app_page != 0x01 || f->app_usage != 0x02) continue;
        if (found && f->rid != m->rid) continue;
        if (f->upage == 0x01 && f->usage == 0x30 && m->x < 0) { m->x = (int)i; m->rid = f->rid; found = 1; }
    }
    if (!found) return -1;
    for (i = 0; i < L->n; i++) {
        const struct hp_field *f = &L->f[i];
        if (f->app_page != 0x01 || f->app_usage != 0x02 || f->rid != m->rid) continue;
        if (f->upage == 0x09 && f->usage >= 1 && f->usage <= 3) m->btn[f->usage - 1] = (int)i;
        else if (f->upage == 0x01 && f->usage == 0x31) m->y = (int)i;
        else if (f->upage == 0x01 && f->usage == 0x38) m->wheel = (int)i;
        else if (f->upage == 0x0C && f->usage == 0x238) m->pan = (int)i;
    }
    return m->y < 0 ? -1 : 0;
}

int mouse_decode(const struct mouse_dev *m, const u8 *rpt, u16 len, struct mouse_ev *ev)
{
    int b;
    if (len < 1 || (m->rid && rpt[0] != m->rid)) return 0;
    ev->buttons = 0;
    for (b = 0; b < 3; b++)
        if (m->btn[b] >= 0 && hp_get(&m->L->f[m->btn[b]], rpt, len)) ev->buttons |= (u8)(1 << b);
    ev->dx = hp_get(&m->L->f[m->x], rpt, len);
    ev->dy = hp_get(&m->L->f[m->y], rpt, len);
    ev->wheel = m->wheel >= 0 ? hp_get(&m->L->f[m->wheel], rpt, len) : 0;
    ev->pan   = m->pan   >= 0 ? hp_get(&m->L->f[m->pan], rpt, len) : 0;
    return 1;
}
