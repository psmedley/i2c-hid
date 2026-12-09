/* Synopsys DesignWare I2C master (Intel LPSS / Sunrise Point-LP), polled. */
#ifndef I2C_DW_H
#define I2C_DW_H
#include "types.h"

/* Hardware access supplied by the OS shim (or by the test mock). */
struct hal {
    u32  (*rd)(void *ctx, u16 off);
    void (*wr)(void *ctx, u16 off, u32 val);
    void (*udelay)(void *ctx, u32 us);
    void *ctx;
    u32  abrt_src;     /* IC_TX_ABRT_SOURCE captured at the last abort (bit0 = address NAK, bit3 = data NAK) */
};

#define DW_OK          0
#define DW_E_NODEV    -1   /* COMP_TYPE magic mismatch */
#define DW_E_TIMEOUT  -2
#define DW_E_NAK      -3   /* TX_ABRT (address or data NAK) */

/* Offsets from the controller BAR0. */
#define DW_IC_CON            0x00
#define DW_IC_TAR            0x04
#define DW_IC_DATA_CMD       0x10
#define DW_IC_SS_SCL_HCNT    0x14
#define DW_IC_SS_SCL_LCNT    0x18
#define DW_IC_FS_SCL_HCNT    0x1C
#define DW_IC_FS_SCL_LCNT    0x20
#define DW_IC_INTR_MASK      0x30
#define DW_IC_RAW_INTR_STAT  0x34
#define DW_IC_CLR_INTR       0x40
#define DW_IC_CLR_TX_ABRT    0x54
#define DW_IC_ENABLE         0x6C
#define DW_IC_STATUS         0x70
#define DW_IC_TXFLR          0x74
#define DW_IC_RXFLR          0x78
#define DW_IC_TX_ABRT_SOURCE 0x80
#define DW_IC_ENABLE_STATUS  0x9C
#define DW_IC_COMP_PARAM_1   0xF4
#define DW_IC_COMP_VERSION   0xF8
#define DW_IC_COMP_TYPE      0xFC
#define DW_COMP_TYPE_MAGIC   0x44570140UL

/* Intel LPSS private block (BAR0 + 0x200). */
#define LPSS_PRIV_RESETS     0x204
#define LPSS_RESETS_RELEASE  0x03UL

/* Take controller out of LPSS reset, verify it is a DW core, configure for
 * 7-bit fast-mode master. SCL timing counts are left as firmware set them
 * (logged by caller via dw_get_timing); returns DW_OK or DW_E_*. */
int dw_init(struct hal *h);

void dw_get_timing(struct hal *h, u32 *ss_h, u32 *ss_l, u32 *fs_h, u32 *fs_l);

/* One bus transaction: write wlen bytes (may be 0), then repeated-start and
 * read rlen bytes (may be 0). */
int dw_xfer(struct hal *h, u8 addr, const u8 *w, u16 wlen, u8 *r, u16 rlen);
/* 1 = a device ACKed this 7-bit address, 0 = NAK, <0 = bus error/timeout. Issues one 1-byte read. */
int dw_probe(struct hal *h, u8 addr);
#endif
