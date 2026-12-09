#include "hidparse.h"

#define MAXDEPTH   8
#define MAXUSAGES  16
#define MAXRIDS    16

struct coll { u16 page, usage; u8 finger; };

static long sval(const u8 *p, u8 n)
{
    long v = 0;
    u8 i;
    for (i = 0; i < n; i++) v |= (long)p[i] << (8 * i);
    if (n == 1 && (v & 0x80L))       v -= 0x100L;
    else if (n == 2 && (v & 0x8000L)) v -= 0x10000L;
    return v;
}

static u32 uval(const u8 *p, u8 n)
{
    u32 v = 0;
    u8 i;
    for (i = 0; i < n; i++) v |= (u32)p[i] << (8 * i);
    return v;
}

int hp_parse(const u8 *d, u16 len, struct hp_layout *L)
{
    u16 pos = 0;
    u16 gpage = 0, rsize = 0, rcount = 0;
    long lmin = 0, lmax = 0;
    u8  rid = 0;
    u32 us[MAXUSAGES];
    u8  nus = 0, has_range = 0;
    u32 umin = 0, umax = 0;
    struct coll st[MAXDEPTH];
    u8  depth = 0, fcount = 0;
    u8  rids[MAXRIDS];
    u16 rbits[MAXRIDS];
    u8  nrid = 0;
    u8  i;

    L->n = 0;
    while (pos < len) {
        u8 pre = d[pos++];
        u8 sz = pre & 3, type = (u8)((pre >> 2) & 3), tag = (u8)(pre >> 4);
        const u8 *p;
        u32 v;
        long sv;

        if (pre == 0xFE) {                      /* long item: skip */
            if (pos + 2 > len) return -1;
            pos = (u16)(pos + 2 + d[pos]);
            continue;
        }
        if (sz == 3) sz = 4;
        if (pos + sz > len) return -1;
        p = d + pos;
        v = uval(p, sz);
        sv = sval(p, sz);
        pos = (u16)(pos + sz);

        if (type == 1) {                        /* global */
            switch (tag) {
            case 0: gpage = (u16)v; break;
            case 1: lmin = sv; break;
            case 2: lmax = sv; break;
            case 7: rsize = (u16)v; break;
            case 8: rid = (u8)v; break;
            case 9: rcount = (u16)v; break;
            default: break;
            }
        } else if (type == 2) {                 /* local */
            if (tag == 0) {
                if (nus < MAXUSAGES) us[nus++] = (sz == 4) ? v : (((u32)gpage << 16) | v);
            } else if (tag == 1) { umin = (sz == 4) ? v : (((u32)gpage << 16) | v); has_range = (u8)(has_range | 1); }
            else if (tag == 2) { umax = (sz == 4) ? v : (((u32)gpage << 16) | v); has_range = (u8)(has_range | 2); }
        } else if (type == 0) {                 /* main */
            if (tag == 0xA) {                   /* Collection */
                if (depth >= MAXDEPTH) return -2;
                st[depth].page = nus ? (u16)(us[0] >> 16) : gpage;
                st[depth].usage = nus ? (u16)(us[0] & 0xFFFF) : 0;
                if (depth == 0) fcount = 0;
                st[depth].finger = HP_NOFINGER;
                if ((u8)v == 2 && st[depth].page == 0x0D && st[depth].usage == 0x22)
                    st[depth].finger = fcount++;
                depth++;
            } else if (tag == 0xC) {            /* End Collection */
                if (depth == 0) return -3;
                depth--;
            } else if (tag == 8) {              /* Input */
                u16 *bits = 0;
                u16 c;

                for (i = 0; i < nrid; i++)
                    if (rids[i] == rid) { bits = &rbits[i]; break; }
                if (!bits) {
                    if (nrid >= MAXRIDS) return -4;
                    rids[nrid] = rid;
                    rbits[nrid] = (u16)(rid ? 8 : 0);
                    bits = &rbits[nrid++];
                }
                for (c = 0; c < rcount; c++) {
                    if (!(v & 1)) {             /* not constant */
                        struct hp_field *f;
                        u32 u = 0;
                        u8  k;

                        if (L->n >= HP_MAX_FIELDS) return -5;
                        if (v & 2) {            /* variable */
                            if (nus) u = us[c < nus ? c : (u16)(nus - 1)];
                            else if ((has_range & 3) == 3) u = (c <= umax - umin) ? umin + c : umax;
                        }
                        f = &L->f[L->n++];
                        f->upage = (u16)(u >> 16);
                        f->usage = (u16)(u & 0xFFFF);
                        if (!f->upage) f->upage = gpage;
                        f->off = *bits;
                        f->size = (u8)rsize;
                        f->rid = rid;
                        f->lmin = lmin;
                        f->lmax = lmax;
                        f->finger = HP_NOFINGER;
                        for (k = depth; k > 0; k--)
                            if (st[k - 1].finger != HP_NOFINGER) { f->finger = st[k - 1].finger; break; }
                        f->app_page = depth ? st[0].page : 0;
                        f->app_usage = depth ? st[0].usage : 0;
                    }
                    *bits = (u16)(*bits + rsize);
                }
            }
            nus = 0; has_range = 0; umin = umax = 0;
        }
    }
    return depth ? -6 : 0;
}

long hp_get(const struct hp_field *f, const u8 *rpt, u16 rlen)
{
    u32 v = 0;
    u8  i;

    if ((u16)((f->off + f->size + 7) >> 3) > rlen) return 0;
    for (i = 0; i < f->size; i++) {
        u16 b = (u16)(f->off + i);
        if ((rpt[b >> 3] >> (b & 7)) & 1) v |= 1UL << i;
    }
    if (f->lmin < 0 && f->size < 32 && (v & (1UL << (f->size - 1))))
        return (long)v - (long)(1UL << f->size);
    return (long)v;
}
