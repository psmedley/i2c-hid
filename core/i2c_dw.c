#include "i2c_dw.h"

#define CMD_READ     0x100UL
#define CMD_STOP     0x200UL
#define CMD_RESTART  0x400UL

#define ST_ACTIVITY  0x01UL
#define ST_TFNF      0x02UL
#define ST_RFNE      0x08UL
#define INTR_TX_ABRT 0x40UL

#define POLL_US      10UL
#define TIMEOUT_US   100000UL   /* 100 ms per wait */

static u32 rd(struct hal *h, u16 o) { return h->rd(h->ctx, o); }
static void wr(struct hal *h, u16 o, u32 v) { h->wr(h->ctx, o, v); }

static int wait_enable_state(struct hal *h, u32 want)
{
    u32 t;
    for (t = 0; t < TIMEOUT_US; t += POLL_US) {
        if ((rd(h, DW_IC_ENABLE_STATUS) & 1UL) == want) return DW_OK;
        h->udelay(h->ctx, POLL_US);
    }
    return DW_E_TIMEOUT;
}

static int set_enabled(struct hal *h, int on)
{
    wr(h, DW_IC_ENABLE, on ? 1UL : 0UL);
    return wait_enable_state(h, on ? 1UL : 0UL);
}

int dw_init(struct hal *h)
{
    int rc;
    wr(h, LPSS_PRIV_RESETS, LPSS_RESETS_RELEASE);
    if (rd(h, DW_IC_COMP_TYPE) != DW_COMP_TYPE_MAGIC) return DW_E_NODEV;
    rc = set_enabled(h, 0);
    if (rc) return rc;
    /* master | fast speed (2<<1) | restart enable | slave disable */
    wr(h, DW_IC_CON, 0x01UL | (2UL << 1) | 0x20UL | 0x40UL);
    wr(h, DW_IC_INTR_MASK, 0);
    return DW_OK;
}

void dw_get_timing(struct hal *h, u32 *a, u32 *b, u32 *c, u32 *d)
{
    *a = rd(h, DW_IC_SS_SCL_HCNT); *b = rd(h, DW_IC_SS_SCL_LCNT);
    *c = rd(h, DW_IC_FS_SCL_HCNT); *d = rd(h, DW_IC_FS_SCL_LCNT);
}

static int aborted(struct hal *h)
{
    if (rd(h, DW_IC_RAW_INTR_STAT) & INTR_TX_ABRT) {
        h->abrt_src = rd(h, DW_IC_TX_ABRT_SOURCE);   /* must be read before CLR_TX_ABRT clears it */
        (void)rd(h, DW_IC_CLR_TX_ABRT);
        return 1;
    }
    return 0;
}

static int wait_tx_room(struct hal *h)
{
    u32 t;
    for (t = 0; t < TIMEOUT_US; t += POLL_US) {
        if (aborted(h)) return DW_E_NAK;
        if (rd(h, DW_IC_STATUS) & ST_TFNF) return DW_OK;
        h->udelay(h->ctx, POLL_US);
    }
    return DW_E_TIMEOUT;
}

static int wait_idle(struct hal *h)
{
    u32 t;
    for (t = 0; t < TIMEOUT_US; t += POLL_US) {
        if (!(rd(h, DW_IC_STATUS) & ST_ACTIVITY)) return DW_OK;
        h->udelay(h->ctx, POLL_US);
    }
    return DW_E_TIMEOUT;
}

int dw_xfer(struct hal *h, u8 addr, const u8 *w, u16 wlen, u8 *r, u16 rlen)
{
    int rc;
    u16 i, got = 0;
    u32 cmd, t;

    rc = set_enabled(h, 0);
    if (rc) return rc;
    wr(h, DW_IC_TAR, addr);
    rc = set_enabled(h, 1);
    if (rc) return rc;
    (void)rd(h, DW_IC_CLR_INTR);

    for (i = 0; i < wlen; i++) {
        cmd = w[i];
        if (i == wlen - 1 && rlen == 0) cmd |= CMD_STOP;
        if ((rc = wait_tx_room(h)) != DW_OK) goto fail;
        wr(h, DW_IC_DATA_CMD, cmd);
    }

    for (i = 0; i < rlen; i++) {
        cmd = CMD_READ;
        if (i == 0 && wlen > 0) cmd |= CMD_RESTART;
        if (i == rlen - 1) cmd |= CMD_STOP;
        if ((rc = wait_tx_room(h)) != DW_OK) goto fail;
        wr(h, DW_IC_DATA_CMD, cmd);
        while (got < rlen && (rd(h, DW_IC_STATUS) & ST_RFNE))
            r[got++] = (u8)rd(h, DW_IC_DATA_CMD);
    }

    for (t = 0; got < rlen && t < TIMEOUT_US; t += POLL_US) {
        if (aborted(h)) { rc = DW_E_NAK; goto fail; }
        while (got < rlen && (rd(h, DW_IC_STATUS) & ST_RFNE))
            r[got++] = (u8)rd(h, DW_IC_DATA_CMD);
        if (got < rlen) h->udelay(h->ctx, POLL_US);
    }
    if (got < rlen) { rc = DW_E_TIMEOUT; goto fail; }

    rc = wait_idle(h);
    if (rc == DW_OK && aborted(h)) rc = DW_E_NAK;
    return rc;

fail:
    (void)set_enabled(h, 0);   /* flushes FIFOs, releases the bus */
    return rc;
}

int dw_probe(struct hal *h, u8 addr)
{
    u8 b;
    int rc = dw_xfer(h, addr, 0, 0, &b, 1);

    if (rc == DW_OK) return 1;
    return rc == DW_E_NAK ? 0 : -1;
}
