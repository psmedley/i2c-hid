#include "i2c_hid.h"

static u16 le16(const u8 *p) { return (u16)(p[0] | (p[1] << 8)); }

static int reg_read(struct hid_dev *d, u16 reg, u8 *buf, u16 len)
{
    u8 w[2];
    w[0] = (u8)(reg & 0xFF); w[1] = (u8)(reg >> 8);
    d->dw_rc = dw_xfer(d->h, d->addr, w, 2, buf, len);
    return d->dw_rc == DW_OK ? HID_OK : HID_E_IO;
}

static int command(struct hid_dev *d, u8 opcode, u8 arg)
{
    u8 w[4];
    w[0] = (u8)(d->d.cmd_reg & 0xFF); w[1] = (u8)(d->d.cmd_reg >> 8);
    w[2] = arg;                /* power state / report type+ID */
    w[3] = opcode;
    d->dw_rc = dw_xfer(d->h, d->addr, w, 4, 0, 0);
    return d->dw_rc == DW_OK ? HID_OK : HID_E_IO;
}

int hid_open(struct hid_dev *dev, struct hal *h, u8 addr, u16 desc_reg)
{
    u8 raw[30], in[8];
    int rc, i;

    dev->h = h; dev->addr = addr; dev->dw_rc = 0;
    if ((rc = reg_read(dev, desc_reg, raw, sizeof raw)) != HID_OK) return rc;

    dev->d.len = le16(raw + 0);   dev->d.bcd = le16(raw + 2);
    dev->d.rpt_desc_len = le16(raw + 4);  dev->d.rpt_desc_reg = le16(raw + 6);
    dev->d.in_reg = le16(raw + 8);        dev->d.max_in = le16(raw + 10);
    dev->d.out_reg = le16(raw + 12);      dev->d.max_out = le16(raw + 14);
    dev->d.cmd_reg = le16(raw + 16);      dev->d.data_reg = le16(raw + 18);
    dev->d.vendor = le16(raw + 20);       dev->d.product = le16(raw + 22);
    dev->d.version = le16(raw + 24);
    if (dev->d.len != 30 || dev->d.bcd != 0x0100 || dev->d.max_in < 2)
        return HID_E_BADDESC;

    if ((rc = command(dev, 0x08, 0x00)) != HID_OK) return rc;  /* SET_POWER on */
    if ((rc = command(dev, 0x01, 0x00)) != HID_OK) return rc;  /* RESET */

    /* Device answers with a 2-byte zero-length input report when ready. */
    for (i = 0; i < 100; i++) {
        dev->h->udelay(dev->h->ctx, 5000);
        if (dw_xfer(dev->h, addr, 0, 0, in, 2) == DW_OK &&
            in[0] == 0 && in[1] == 0)
            return HID_OK;
    }
    return HID_E_NORESET;
}

int hid_get_report_desc(struct hid_dev *dev, u8 *buf, u16 cap)
{
    if (dev->d.rpt_desc_len > cap) return HID_E_BADDESC;
    if (reg_read(dev, dev->d.rpt_desc_reg, buf, dev->d.rpt_desc_len) != HID_OK)
        return HID_E_IO;
    return dev->d.rpt_desc_len;
}

int hid_poll(struct hid_dev *dev, u8 *buf, u16 cap)
{
    u8 tmp[64];
    u16 n, len;
    u16 want = dev->d.max_in;

    if (want > sizeof tmp) want = sizeof tmp;
    /* Input is read directly (no register write) per the spec. A NAK here
     * just means nothing is pending on this silicon. */
    if (dw_xfer(dev->h, dev->addr, 0, 0, tmp, want) != DW_OK) return 0;
    len = le16(tmp);
    if (len <= 2 || len == 0xFFFF || len > want) return 0;
    n = (u16)(len - 2);
    if (n > cap) n = cap;
    { u16 i; for (i = 0; i < n; i++) buf[i] = tmp[2 + i]; }
    return n;
}
