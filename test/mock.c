/* Mock DesignWare controller + fake I2C-HID touchpad at 0x20 (host test). */
#include <stdio.h>
#include <string.h>
#include "../core/i2c_hid.h"

#define SLAVE 0x20
static u32 tar, enabled, abrt, abrt_src, in_reset = 1;
static u8 wbuf[16]; static int wlen;
static u8 resp[128]; static int rlen_, rpos;
static u8 rx[64]; static int rxn, rxh;
static int tx_cmds;
static u8 report_q[16]; static int report_n;
static int reset_pending;

static const u8 hid_desc[30] = {
 30,0, 0x00,0x01, 0x20,0x00, 0x21,0x00, 0x22,0x00, 0x20,0x00, 0,0, 0,0,
 0x23,0x00, 0x24,0x00, 0xCB,0x06, 0x93,0x23, 0x01,0x00, 0,0,0,0 };
static const u8 rpt_desc[32] = { 0x05,0x0D,0x09,0x05,0xA1,0x01 /* ...fake */ };

static void prepare_response(void)
{
    rlen_ = 0; rpos = 0;
    if (wlen == 2 && wbuf[0] == 0x20) { memcpy(resp, hid_desc, 30); rlen_ = 30; }
    else if (wlen == 2 && wbuf[0] == 0x21) { memcpy(resp, rpt_desc, 32); rlen_ = 32; }
    else if (wlen == 0) {                       /* plain input read */
        if (reset_pending) { resp[0]=resp[1]=0; rlen_=2; reset_pending=0; }
        else if (report_n) {
            resp[0]=(u8)(report_n+2); resp[1]=0; memcpy(resp+2, report_q, report_n);
            rlen_ = report_n+2; report_n = 0;
        } else { resp[0]=resp[1]=0; rlen_=2; }
    }
}

static void finish_write(void)
{
    if (wlen == 4 && wbuf[0] == 0x23 && wbuf[3] == 0x01) reset_pending = 1;
}

static u32 rd(void *c, u16 o)
{
    (void)c;
    switch (o) {
    case DW_IC_COMP_TYPE: return DW_COMP_TYPE_MAGIC;
    case DW_IC_ENABLE_STATUS: return enabled;
    case DW_IC_STATUS: return 0x02 | (rxh < rxn ? 0x08 : 0);   /* TFNF, RFNE */
    case DW_IC_RAW_INTR_STAT: return abrt ? 0x40 : 0;
    case DW_IC_TX_ABRT_SOURCE: return abrt_src;
    case DW_IC_CLR_TX_ABRT: abrt = 0; abrt_src = 0; return 0;
    case DW_IC_DATA_CMD: return rxh < rxn ? rx[rxh++] : 0;
    case DW_IC_FS_SCL_HCNT: return 0x75; case DW_IC_FS_SCL_LCNT: return 0xA0;
    default: return 0;
    }
}

static void wr(void *c, u16 o, u32 v)
{
    (void)c;
    switch (o) {
    case DW_IC_ENABLE:
        enabled = v & 1; if (!enabled) { rxn = rxh = 0; wlen = 0; }
        break;
    case DW_IC_TAR: tar = v; break;
    case LPSS_PRIV_RESETS: in_reset = (v & 3) != 3; break;
    case DW_IC_DATA_CMD:
        tx_cmds++;
        if (!enabled || in_reset || tar != SLAVE) { abrt = 1; abrt_src = 1; break; }
        if (v & 0x100) {
            if (rpos == 0 && rlen_ == 0) prepare_response();
            rx[rxn++] = rpos < rlen_ ? resp[rpos++] : 0xFF;
            if (v & 0x200) { rlen_ = 0; rpos = 0; wlen = 0; }
        } else {
            if (wlen < (int)sizeof wbuf) wbuf[wlen++] = (u8)v;
            if (v & 0x200) { finish_write(); wlen = 0; }
        }
        break;
    default: break;
    }
}
static void ud(void *c, u32 us) { (void)c; (void)us; }

int main(void)
{
    struct hal h; struct hid_dev dev; u8 rd_[64], rep[16]; int n, i, fails = 0;
    h.rd = rd; h.wr = wr; h.udelay = ud; h.ctx = 0; h.abrt_src = 0;

    if (dw_init(&h) != DW_OK) { puts("FAIL dw_init"); return 1; }
    puts("dw_init ok");
    if (hid_open(&dev, &h, SLAVE, 0x20) != HID_OK) { puts("FAIL hid_open"); return 1; }
    printf("HID vid=%04X pid=%04X in_reg=%04X max_in=%u rpt_len=%u\n",
           dev.d.vendor, dev.d.product, dev.d.in_reg, dev.d.max_in, dev.d.rpt_desc_len);
    if (dev.d.vendor != 0x06CB) fails++;
    n = hid_get_report_desc(&dev, rd_, sizeof rd_);
    printf("report desc len=%d first=%02X %02X\n", n, rd_[0], rd_[1]);
    if (n != 32 || rd_[0] != 0x05) fails++;

    if (hid_poll(&dev, rep, sizeof rep) != 0) { puts("FAIL idle poll"); fails++; }
    report_q[0]=0x04; report_q[1]=0x01; report_q[2]=0x55; report_n=3;
    n = hid_poll(&dev, rep, sizeof rep);
    printf("poll -> %d bytes:", n); for (i=0;i<n;i++) printf(" %02X", rep[i]); puts("");
    if (n != 3 || rep[2] != 0x55) fails++;

    if (dw_probe(&h, SLAVE) != 1) { puts("FAIL probe ack"); fails++; }
    if (dw_probe(&h, 0x2C) != 0) { puts("FAIL probe nak"); fails++; }
    if (h.abrt_src != 1) { printf("FAIL abrt_src=%lu\n", h.abrt_src); fails++; }
    else puts("probe ACK/NAK and abort source ok");

    /* wrong address must NAK, not hang */
    { struct hid_dev bad; if (hid_open(&bad, &h, 0x21, 0x20) == HID_OK) { puts("FAIL badaddr"); fails++; } else printf("wrong address rejected ok (dw_rc=%d)\n", bad.dw_rc); if (bad.dw_rc != DW_E_NAK) fails++; }

    puts(fails ? "TESTS FAILED" : "ALL TESTS PASSED");
    return fails != 0;
}
