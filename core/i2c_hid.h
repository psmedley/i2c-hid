/* HID-over-I2C (Microsoft spec v1.0) client, polled. */
#ifndef I2C_HID_H
#define I2C_HID_H
#include "i2c_dw.h"

struct hid_desc {          /* decoded from the 30-byte wire descriptor */
    u16 len, bcd, rpt_desc_len, rpt_desc_reg, in_reg, max_in,
        out_reg, max_out, cmd_reg, data_reg, vendor, product, version;
};

#define HID_OK         0
#define HID_E_IO      -1
#define HID_E_BADDESC -2
#define HID_E_NORESET -3

struct hid_dev {
    struct hal *h;
    u8 addr;
    struct hid_desc d;
    int dw_rc;                 /* DW_* code of the last failed bus transfer */
};

/* Reads descriptor, powers on, resets. desc_reg is the ACPI _DSM value (0x20
 * on the Latitude 7390). */
int hid_open(struct hid_dev *dev, struct hal *h, u8 addr, u16 desc_reg);

/* Fetch report descriptor into buf (cap bytes). Returns length or <0. */
int hid_get_report_desc(struct hid_dev *dev, u8 *buf, u16 cap);

/* Poll once. Returns report length copied (incl. report ID byte, excl. the
 * 2-byte length prefix), 0 if none pending, <0 on error. */
int hid_poll(struct hid_dev *dev, u8 *buf, u16 cap);
#endif
