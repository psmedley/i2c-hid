/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * tp.c - milestone 2a: find every I2C-HID device, poll the touchpad (or touch screen) and decode its reports.  DIAGNOSTIC ONLY: it reads the HID descriptor, the report descriptor
 * and the first raw input reports, and logs them.  It never talks to the mouse stack.
 *
 * The Dell Latitude 7390 DSDT puts the touchpad on one of two places depending on a BIOS setting:
 *     I2C0 (8086:9D60) address 0x20   (TPD0, SYNA2393 / 06CB2846 / ALPS)
 *     I2C1 (8086:9D61) address 0x2C   (TPD1, DELL0823)
 * so the driver tries every Intel LPSS I2C controller (9D60..9D65) and, unless told otherwise, the addresses the DSDT
 * names; if nothing answers it sweeps the whole 7-bit address range (read probes only) and logs which addresses ACK.
 *
 * DEVICE= switches (hex), all optional:  /C:xxxx  only this controller device ID     /A:xx  only this I2C address
 *                                        /R:xxxx  only this HID descriptor register  /Q  quiet boot
 *                                        /L  log only: do not inject the touchpad into MOUSE.SYS (default: inject)
 */
#include "drv.h"
#include "i2c_hid.h"
#include "touch.h"
#include "mouse.h"
#include "tsmouse.h"
#include "pen.h"

#define LPSS_BAR_LEN   0x1000UL
#define MAX_REPORTS    40

static USHORT g_ctl;                            /* 0 = try all */
static UCHAR  g_addr;
static USHORT g_reg;
static UCHAR  g_addr_set, g_reg_set;

static struct hal     g_hal;                    /* used while scanning */
static struct hid_dev g_hid;
static USHORT         g_ready, g_polls;
static UCHAR          g_penlog, g_penflags = 0xFF;   /* pen reports logged so far, last flags byte logged */
static USHORT         g_pn;                  /* reports drained in the current poll (statistics) */
static UCHAR           g_rx0, g_is0;          /* GPP_E7 level (1 = idle high) and GPI_IS bit, sampled before each poll */
static USHORT          g_lowpolls, g_ispolls;  /* polls (since the last stat line) that saw the line low / the status bit set */
static ULONG          g_bar_base;             /* /BAR:xxxxxxxx - address for controllers whose BAR0 is unassigned */
static ULONG          g_tpgpio_base;          /* /GPIO:base:pad - GPIO community and pad of the touchpad interrupt line */
static ULONG          g_tpgpio_pad;
static UCHAR          g_slow;                 /* /S - force standard-speed I2C timing */
static UCHAR          g_want_inject = 1;      /* default on; /L = log only */

/* every I2C-HID device found while scanning */
#define MAXFOUND   8
#define K_OTHER    0
#define K_TOUCHPAD 1                            /* HID Digitizer page, usage 5 (Touch Pad)       */
#define K_TOUCHSCR 2                            /* HID Digitizer page, usage 4 (Touch Screen)    */
static struct {
   USHORT ctl;                                  /* PCI device ID of the I2C controller           */
   UCHAR  addr, kind;
   USHORT reg, vendor, product;
} g_fd[MAXFOUND];
static USHORT g_nfound;

static const UCHAR  k_addr[] = { 0x20, 0x2C, 0x0A, 0x4C, 0x15, 0x10, 0x1C, 0x34, 0x38, 0x3F, 0x6E };
static const USHORT k_reg[]  = { 0x0020, 0x0001, 0x0000 };

static u32 hal_rd(void *c, u16 off)           { (void)c; return mmio_rd(off); }
static void hal_wr(void *c, u16 off, u32 v)   { (void)c; mmio_wr(off, v); }
static void hal_udelay(void *c, u32 us)
{
   (void)c;
   while (us > 30000UL) {
      dd_iodelay(30000);
      us -= 30000UL;
   }
   dd_iodelay((USHORT)us);
}

static ULONG decval(const char *p)
{
   ULONG v = 0;

   while (*p >= '0' && *p <= '9')
      v = v * 10 + (ULONG)(*p++ - '0');
   return v;
}

static ULONG hexval(const char *p)
{
   ULONG v = 0;

   for (;; p++) {
      char c = *p;
      USHORT d;

      if (c >= '0' && c <= '9') d = (USHORT)(c - '0');
      else if (c >= 'a' && c <= 'f') d = (USHORT)(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') d = (USHORT)(c - 'A' + 10);
      else break;
      v = (v << 4) | d;
   }
   return v;
}

/* ---- touch panel interrupt ----------------------------------------------------------------------------------------------
 * ACPI (e.g. Lenovo Miix 510: IRQ 0x1F, pad GPP_E7 = /G:040007): the panel's _CRS has Interrupt(Consumer, Level, ActiveLow, Exclusive)
 * and its pad has GPIROUTIOXAPIC=1, INTSEL=the IRQ.  The panel holds its line low until its report is read.  /I:1F makes the driver SetIRQ that IRQ.
 * Masking the pad does not stop the interrupt (tested: the route bit has no effect), so the handler quiets the source itself: at
 * interrupt time it reads the waiting reports from the panel (about 1 ms each) into a ring, sends EOI and arms the context hook,
 * which decodes the ring and injects the pointer events.  While the interrupt is in use (state 1) the hook does not read the
 * panel.  The 32 ms timer poll is the fallback.  Guards: more than 64 interrupts in one timer tick (state 2), interrupts that
 * find the line high (state 3), or a line that stays low for 4 polls without an interrupt (state 4) switch it off and the
 * hook UnSetIRQs. */
static UCHAR           g_irq_req;                 /* /I:xx, 0 = polling only                                         */
static ULONG           g_gpio_pad;                /* /G:xxxxxx GPIO pad of the interrupt: (group << 16) | pad = the low 24 bits of the ACPI value  */
static UCHAR           g_gpio_set;                /* GPLI of the touch device (Sunrise Point-LP: groups 0 A, 1 B, 2 C, 3 D, 4 E, 5 F, 6 G, 7 GPD)  */
static ULONG           g_pad_bit;                 /* 1 << pad: the pad's bit in GPI_IS                                */
static volatile UCHAR  g_irq_state;               /* 0 off, 1 on, 2 stopped: storm, 3 stopped: line was high, 4 stopped: no interrupts */
static volatile USHORT g_irq_tick;                /* interrupts since the last timer tick                            */
static volatile ULONG  g_irq_total, g_irq_lo, g_irq_hi, g_irq_reps;
static volatile ULONG *g_pad;                     /* the interrupt pad's DW0                                         */
static UCHAR           g_irq_laststate, g_irq_unhooked;
static volatile ULONG *g_pad_is;                  /* GPI_IS of the pad's group (write 1 to clear the pad's bit)       */
static volatile UCHAR  g_irq_hist[16];            /* first 16 interrupts: bit0 line level, bit1 GPI_IS bit 7 on entry */
static UCHAR           g_irq_histn, g_irq_histlog;
static UCHAR           g_irq_deaf;
static ULONG           g_irq_seen;
#define RING_N    32
#define RING_LEN  64
static UCHAR           g_ring[RING_N][RING_LEN];
static volatile UCHAR  g_ring_n[RING_N];          /* length of each queued report */
static volatile UCHAR  g_ring_h, g_ring_t;        /* head (interrupt writes), tail (hook reads) */
static UCHAR           g_isr_buf[RING_LEN];

void tp_parse_args(const char *p)
{
   if (!p)
      return;
   for (; *p; p++) {
      if (*p == '/' && (p[1] & 0xDF) == 'G' && (p[2] & 0xDF) == 'P' && (p[3] & 0xDF) == 'I' && (p[4] & 0xDF) == 'O' && p[5] == ':') {
         const char *q = p + 6;

         g_tpgpio_base = hexval(q);
         while (*q && *q != ':') q++;
         if (*q == ':')
            g_tpgpio_pad = decval(q + 1);
      }
      if (*p == '/' && (p[1] | 0x20) == 's' && p[2] != ':')
         g_slow = 1;
      if (*p == '/' && (p[1] & 0xDF) == 'B' && (p[2] & 0xDF) == 'A' && (p[3] & 0xDF) == 'R' && p[4] == ':')
         g_bar_base = hexval(p + 5);
      if (*p == '/' && (p[1] | 0x20) == 'l' && p[2] != ':')
         g_want_inject = 0;
      if (*p == '/' && (p[1] | 0x20) == 'p' && p[2] == '2')
         mou_set_pack2();
      if (*p == '/' && p[2] == ':') {
         char c = (char)(p[1] & 0xDF);

         if (c == 'C')      g_ctl = (USHORT)hexval(p + 3);
         else if (c == 'A') { g_addr = (UCHAR)hexval(p + 3); g_addr_set = 1; }
         else if (c == 'R') { g_reg = (USHORT)hexval(p + 3); g_reg_set = 1; }
         else if (c == 'I') g_irq_req = (UCHAR)hexval(p + 3);
         else if (c == 'G') { g_gpio_pad = (ULONG)hexval(p + 3) & 0x00FFFFFFUL; g_gpio_set = 1; }
      }
   }
}

static void dump(const UCHAR *p, USHORT n)
{
   USHORT i;

   for (i = 0; i < n; i++) {
      if ((i & 15) == 0) {
         lnl();
         lstr("    ");
         lh16(i);
         lstr(": ");
      }
      lh8(p[i]);
      lputc(' ');
   }
   lnl();
}

static void lbdf(USHORT bdf)
{
   lh8((UCHAR)(bdf >> 8)); lputc(':'); lh8((UCHAR)((bdf >> 3) & 0x1F)); lputc('.');
   lputc((char)('0' + (bdf & 7)));
}

static UCHAR classify(const UCHAR *d, USHORT n)
{
   USHORT i;
   UCHAR  k = K_OTHER;

   for (i = 0; i + 5 < n; i++)
      if (d[i] == 0x05 && d[i + 1] == 0x0D && d[i + 2] == 0x09 && d[i + 4] == 0xA1 && d[i + 5] == 0x01) {
         if (d[i + 3] == 0x05)
            return K_TOUCHPAD;
         if (d[i + 3] == 0x04)
            k = K_TOUCHSCR;
      }
   return k;
}

static const char *kind_name(UCHAR k)
{
   return k == K_TOUCHPAD ? "TOUCHPAD" : (k == K_TOUCHSCR ? "touch screen" : "other HID");
}

/* Try HID descriptor registers at one ACKing address; every device that answers is recorded and described. */
static int try_hid(USHORT ctl, UCHAR addr)
{
   static UCHAR rd[1024];
   USHORT i, n;
   int    rc, len;

   n = g_reg_set ? 1 : (USHORT)(sizeof k_reg / sizeof k_reg[0]);
   for (i = 0; i < n; i++) {
      USHORT reg = g_reg_set ? g_reg : k_reg[i];

      g_hal.abrt_src = 0;
      rc = hid_open(&g_hid, &g_hal, addr, reg);
      lstr("    addr "); lh8(addr); lstr(" desc reg "); lh16(reg); lstr(": hid_open rc="); lh8((UCHAR)(rc & 0xFF));
      lstr(" bus="); lh8((UCHAR)(g_hid.dw_rc & 0xFF)); lstr(" abrt="); lh16((USHORT)g_hal.abrt_src); lnl();
      if (rc != HID_OK)
         continue;

      len = hid_get_report_desc(&g_hid, rd, (u16)sizeof rd);
      lstr("    FOUND I2C-HID device: vendor "); lh16(g_hid.d.vendor); lstr(" product "); lh16(g_hid.d.product);
      lstr(" version "); lh16(g_hid.d.version); lnl();
      lstr("      input reg "); lh16(g_hid.d.in_reg); lstr(" max "); lh16(g_hid.d.max_in);
      lstr("  cmd reg "); lh16(g_hid.d.cmd_reg); lstr("  report desc "); lh16(g_hid.d.rpt_desc_len); lstr(" bytes"); lnl();
      if (len < 0) {
         lstr("      report descriptor read failed"); lnl();
         return 1;
      }
      if (g_nfound < MAXFOUND) {
         g_fd[g_nfound].ctl = ctl;
         g_fd[g_nfound].addr = addr;
         g_fd[g_nfound].reg = reg;
         g_fd[g_nfound].vendor = g_hid.d.vendor;
         g_fd[g_nfound].product = g_hid.d.product;
         g_fd[g_nfound].kind = classify(rd, (USHORT)len);
         lstr("      => "); lstr(kind_name(g_fd[g_nfound].kind)); lnl();
         g_nfound++;
      }
      lstr("      report descriptor:");
      dump(rd, (USHORT)len);
      return 1;
   }
   return 0;
}

/* Probe one controller; records every I2C-HID device. The BAR is always unmapped again. Returns the number found here. */
static int try_ctl(const PCIDEV *dsrc, int sweep)
{
   PCIDEV dcopy = *dsrc;
   const PCIDEV *d = &dcopy;
   USHORT cmd = pci_get_cmd(d->bdf);
   int    rc, found = 0;
   u32    a, b, c, e;
   UCHAR  addr;
   USHORT i, nack = 0;

   lstr("controller 8086:"); lh16(d->dev); lstr(" at "); lbdf(d->bdf); lstr("  BAR0="); lh32(d->bar0);
   lstr(sweep ? "  (full address sweep)" : "  (DSDT addresses)"); lnl();
   if (!dcopy.bar0 && g_bar_base) {
      int ar = pci_assign_bar0(&dcopy, g_bar_base);

      lstr("  BAR0 unassigned: assigning "); lh32(g_bar_base); lstr(ar ? " FAILED" : " ok"); lnl();
      g_bar_base += LPSS_BAR_LEN;
   }
   pci_enable(d);
   if (!d->bar0) {
      lstr("  BAR0 is unassigned; add /BAR:xxxxxxxx (a free 4 KB-aligned address below 4 GB) to the DEVICE= line"); lnl();
      pci_set_cmd(d->bdf, cmd);
      return 0;
   }
   if (bar_map(d->bar0, LPSS_BAR_LEN)) {
      lstr("  BAR0 map failed"); lnl();
      pci_set_cmd(d->bdf, cmd);
      return 0;
   }
   g_hal.rd = hal_rd; g_hal.wr = hal_wr; g_hal.udelay = hal_udelay; g_hal.ctx = 0; g_hal.abrt_src = 0; g_hal.slow = g_slow;
   rc = dw_init(&g_hal);
   lstr("  dw_init rc="); lh8((UCHAR)rc); lstr("  COMP_TYPE="); lh32(mmio_rd(DW_IC_COMP_TYPE));
   lstr("  VER="); lh32(mmio_rd(DW_IC_COMP_VERSION)); lstr("  PARAM1="); lh32(mmio_rd(DW_IC_COMP_PARAM_1));
   lstr("  CON="); lh16((USHORT)mmio_rd(DW_IC_CON)); lnl();
   if (rc)
      goto out;
   dw_get_timing(&g_hal, &a, &b, &c, &e);
   lstr("  SCL SS "); lh16((USHORT)a); lputc('/'); lh16((USHORT)b);
   lstr(" FS "); lh16((USHORT)c); lputc('/'); lh16((USHORT)e); lnl();

   if (g_addr_set) {
      rc = dw_probe(&g_hal, g_addr);
      lstr("  addr "); lh8(g_addr); lstr(rc > 0 ? " ACK" : (rc == 0 ? " NAK" : " bus error")); lstr(" abrt="); lh16((USHORT)g_hal.abrt_src); lnl();
      if (rc > 0)
         found += try_hid(d->dev, g_addr);
      goto out;
   }

   if (!sweep) {
      for (i = 0; i < sizeof k_addr; i++) {
         addr = k_addr[i];
         rc = dw_probe(&g_hal, addr);
         if (rc < 0) {
            lstr("  addr "); lh8(addr); lstr(" bus error/timeout abrt="); lh16((USHORT)g_hal.abrt_src); lnl();
            break;
         }
         if (rc > 0) {
            lstr("  addr "); lh8(addr); lstr(" ACK"); lnl();
            found += try_hid(d->dev, addr);
         }
      }
   } else {
      for (i = 0x08; i <= 0x77; i++) {
         rc = dw_probe(&g_hal, (u8)i);
         if (rc < 0) {
            lstr("  addr "); lh8((UCHAR)i); lstr(" bus error/timeout abrt="); lh16((USHORT)g_hal.abrt_src); lnl();
            break;
         }
         if (rc > 0) {
            nack++;
            lstr("  addr "); lh8((UCHAR)i); lstr(" ACK"); lnl();
            found += try_hid(d->dev, (UCHAR)i);
         }
      }
      if (!nack) {
         lstr("  no device ACKed"); lnl();
      }
   }
out:
   bar_unmap();
   if (!found)
      pci_set_cmd(d->bdf, cmd);
   return found;
}

/* Intel LPSS I2C controllers (DesignWare), vendor 8086.  Taken from the Linux intel-lpss-pci table (I2C entries only).  Only
 * 9D60..9D65 (Sunrise Point-LP) has been verified on hardware; the rest are expected to work.  Atom-class parts (Apollo/Gemini
 * Lake, Broxton, Jasper Lake, Elkhart Lake) and the newest Intel generations are deliberately not listed. */
static const USHORT k_ctl[] = {
   0x9D60, 0x9D61, 0x9D62, 0x9D63, 0x9D64, 0x9D65,                                  /* SPT-LP (verified)  */
   0xA160, 0xA161, 0xA162,                                                          /* SPT-H              */
   0xA2E0, 0xA2E1, 0xA2E2, 0xA2E3,                                                  /* KBL-H              */
   0xA3E0, 0xA3E1, 0xA3E2, 0xA3E3,                                                  /* CML-V              */
   0xA0C5, 0xA0C6, 0xA0D8, 0xA0D9, 0xA0E8, 0xA0E9, 0xA0EA, 0xA0EB,                 /* TGL-LP             */
   0x9DC5, 0x9DC6, 0x9DE8, 0x9DE9, 0x9DEA, 0x9DEB,                                  /* CNL-LP             */
   0xA368, 0xA369, 0xA36A, 0xA36B,                                                  /* CNL-H              */
   0x02C5, 0x02C6, 0x02E8, 0x02E9, 0x02EA, 0x02EB,                                  /* CML-LP             */
   0x06E8, 0x06E9, 0x06EA, 0x06EB,                                                  /* CML-H              */
   0x34C5, 0x34C6, 0x34E8, 0x34E9, 0x34EA, 0x34EB,                                  /* ICL-LP             */
   0x98C5, 0x98C6, 0x98E8, 0x98E9, 0x98EA, 0x98EB,                                  /* LKF                */
   0x43AD, 0x43AE, 0x43D8, 0x43E8, 0x43E9, 0x43EA, 0x43EB,                         /* TGL-H              */
   0x51C5, 0x51C6, 0x51D8, 0x51D9, 0x51E8, 0x51E9, 0x51EA, 0x51EB,                 /* ADL-P              */
   0x54C5, 0x54C6, 0x54E8, 0x54E9, 0x54EA, 0x54EB,                                  /* ADL-M              */
   0x7ACC, 0x7ACD, 0x7ACE, 0x7ACF, 0x7AFC, 0x7AFD,                                  /* ADL-S              */
   0x7A4C, 0x7A4D, 0x7A4E, 0x7A4F, 0x7A7C, 0x7A7D,                                  /* RPL-S              */
   0x7E50, 0x7E51, 0x7E78, 0x7E79, 0x7E7A, 0x7E7B,                                  /* MTL-P              */
   0x7750, 0x7751, 0x7778, 0x7779, 0x777A, 0x777B                                   /* ARL-H              */
};

/* INIT time (ring 0, port-based PCI access): the Intel Serial IO I2C controllers present, for the boot messages. */
int tp_controllers(USHORT *devs, USHORT max)
{
   static PCIDEV d[8];
   USHORT i, n = pci_find_many(k_ctl, (USHORT)(sizeof k_ctl / sizeof k_ctl[0]), d, (USHORT)(max > 8 ? 8 : max));

   for (i = 0; i < n; i++)
      devs[i] = d[i].dev;
   return (int)n;
}

static void scan_all(int sweep)
{
   static PCIDEV found[12];
   USHORT i, n;

   n = (USHORT)pci_find_many(k_ctl, (USHORT)(sizeof k_ctl / sizeof k_ctl[0]), found, 12);
   for (i = 0; i < n; i++) {
      if (g_ctl && g_ctl != found[i].dev)
         continue;
      try_ctl(&found[i], sweep);
   }
}

/* ---- active devices: the touchpad and the touch screen, each with its own controller mapping ---------------------- */
struct act {
   UCHAR            used, is_screen, have_touch, have_mouse, inject;
   volatile UCHAR  *va;
   volatile UCHAR  *gpio;                       /* mapped GPIO community (pad gating), or 0 */
   ULONG            gpio_off;
   struct hal       hal;
   struct hid_dev   hid;
   struct hp_layout layout;
   struct touch_dev touch;
   struct ts_state  ts;
   struct pen_dev    pen;
   struct pen_state  ps;
   UCHAR            have_pen;
   struct mouse_dev mouse;
   USHORT           nrep;
   UCHAR            prev_btn;
   ULONG            nmoves, nfail;
};
static struct act g_act[2];                     /* [0] touchpad, [1] touch screen */
static UCHAR      g_desc[1024];

static u32 ahal_rd(void *c, u16 off)           { return *(volatile ULONG *)((volatile UCHAR *)c + off); }
static void ahal_wr(void *c, u16 off, u32 v)   { *(volatile ULONG *)((volatile UCHAR *)c + off) = v; }

/* Opens device g_fd[i] on its own mapping. The controller is initialised once, even if both devices share it. */
static int activate(struct act *a, USHORT i, int init_ctl)
{
   PCIDEV d;
   int    rc;

   if (pci_find(0x8086, g_fd[i].ctl, &d))
      return -1;
   pci_enable(&d);
   a->va = bar_map2(d.bar0, LPSS_BAR_LEN);
   if (!a->va)
      return -2;
   a->hal.rd = ahal_rd; a->hal.wr = ahal_wr; a->hal.udelay = hal_udelay; a->hal.ctx = (void *)a->va; a->hal.abrt_src = 0; a->hal.slow = g_slow;
   if (init_ctl && dw_init(&a->hal))
      return -3;
   rc = hid_open(&a->hid, &a->hal, g_fd[i].addr, g_fd[i].reg);
   return rc ? -4 : 0;
}

static void setup_decoders(struct act *a, int screen)
{
   int rc = hid_get_report_desc(&a->hid, g_desc, (u16)sizeof g_desc);

   a->is_screen = (UCHAR)screen;
   if (rc <= 0 || hp_parse(g_desc, (u16)rc, &a->layout)) {
      lstr("decoder: report descriptor did not parse"); lnl();
      return;
   }
   if (!screen && mouse_bind(&a->mouse, &a->layout) == 0) {
      a->have_mouse = 1;
      lstr("decoder: relative mouse report id "); lh8(a->mouse.rid); lnl();
   }
   if (screen && pen_bind(&a->pen, &a->layout, 0) == 0) {
      a->have_pen = 1;
      pen_state_init(&a->ps);
      lstr("decoder: pen report id "); lh8(a->pen.rid); lstr(", extents "); lh16((USHORT)a->pen.xmax); lputc('x');
      lh16((USHORT)a->pen.ymax); lstr(", pressure "); lh16((USHORT)a->pen.pmax); lnl();
   }
   if (touch_bind(&a->touch, &a->layout, screen ? 4 : 5) == 0) {
      a->have_touch = 1;
      ts_init(&a->ts);
      lstr("decoder: "); lstr(screen ? "touch screen" : "touch pad"); lstr(" report id "); lh8(a->touch.rid);
      lstr(", "); lh8(a->touch.nf); lstr(" finger slots, extents "); lh16((USHORT)a->touch.xmax); lputc('x');
      lh16((USHORT)a->touch.ymax); lnl();
   } else {
      lstr("decoder: no finger layout"); lnl();
   }
}

/* Read-only look at the touch panel's GPIO pad (diagnostic), and the pointers the interrupt code uses.  Sunrise Point-LP GPIO
   communities sit behind the P2SB at 0xFD000000 + (community << 16): A, B in 0xAF; C, D, E in 0xAE; GPD in 0xAD; F, G in 0xAC.
   Pad config (DW0, DW1) at PCFG + 8 * pad, GPI_IS at 0x100 + 4 * (group index in its community).  Nothing is written here. */
static const struct { UCHAR comm; USHORT pcfg; UCHAR isidx; } k_grp[8] = {
   { 0xAF, 0x400, 0 }, { 0xAF, 0x4C0, 1 },                    /* A, B   */
   { 0xAE, 0x400, 0 }, { 0xAE, 0x4C0, 1 }, { 0xAE, 0x580, 2 }, /* C, D, E */
   { 0xAC, 0x400, 0 }, { 0xAC, 0x4C0, 1 },                    /* F, G   */
   { 0xAD, 0x400, 0 }                                         /* GPD    */
};

static void gpio_log(void)
{
   USHORT grp = (USHORT)(g_gpio_pad >> 16), pad = (USHORT)(g_gpio_pad & 0xFFFF);
   volatile UCHAR *g;

   if (!g_gpio_set)
      return;
   if (grp > 7 || pad > 31) {
      lstr("gpio: pad group "); lh8((UCHAR)grp); lstr(" pad "); lh16(pad); lstr(" is out of range"); lnl();
      return;
   }
   g = bar_map2(0xFD000000UL + ((ULONG)k_grp[grp].comm << 16), 0x1000UL);
   if (!g) {
      lstr("gpio: community 0x"); lh8(k_grp[grp].comm); lstr(" not mapped"); lnl();
      return;
   }
   g_pad = (volatile ULONG *)(g + k_grp[grp].pcfg + 8 * pad);
   g_pad_is = (volatile ULONG *)(g + 0x100 + 4 * k_grp[grp].isidx);
   g_pad_bit = 1UL << pad;
   lstr("gpio pad group "); lh8((UCHAR)grp); lstr(" pad "); lh8((UCHAR)pad); lstr(": DW0="); lh32(g_pad[0]); lstr(" DW1="); lh32(g_pad[1]);
   lstr(" GPI_IS="); lh32(*g_pad_is); lstr(" GPI_IE="); lh32(*(volatile ULONG *)(g + 0x120 + 4 * k_grp[grp].isidx)); lnl();
}

void tp_start(void)
{
   int    rc;
   USHORT i, pad = 0xFFFF, scr = 0xFFFF;

   lstr(DRV_NAME " " DRV_VERSION " "); lstr(g_want_inject ? "pointer injection on" : "log only (/L)"); lnl();
   lstr("Intel Serial IO controllers found:"); lnl();
   if (!pci_list_serialio()) {
      lstr("  none (class 1180h, vendor 8086)"); lnl();
   }

   scan_all(0);
   if (!g_nfound && !g_addr_set) {
      lstr("nothing at the DSDT addresses; sweeping all addresses"); lnl();
      scan_all(1);
   }

   lstr("summary: "); lh8((UCHAR)g_nfound); lstr(" I2C-HID device(s)"); lnl();
   for (i = 0; i < g_nfound; i++) {
      lstr("  ctl "); lh16(g_fd[i].ctl); lstr(" addr "); lh8(g_fd[i].addr); lstr(" reg "); lh16(g_fd[i].reg);
      lstr(" vendor "); lh16(g_fd[i].vendor); lstr(" product "); lh16(g_fd[i].product);
      lstr("  "); lstr(kind_name(g_fd[i].kind)); lnl();
      if (g_fd[i].kind == K_TOUCHPAD && pad == 0xFFFF) pad = i;
      if (g_fd[i].kind == K_TOUCHSCR && scr == 0xFFFF) scr = i;
   }
   if (pad == 0xFFFF && scr == 0xFFFF)
      return;

   if (pad != 0xFFFF) {
      rc = activate(&g_act[0], pad, 1);
      lstr("touchpad open rc="); lh8((UCHAR)(rc & 0xFF)); lnl();
      if (!rc) {
         g_act[0].used = 1;
         setup_decoders(&g_act[0], 0);
      }
   }
   if (scr != 0xFFFF) {
      rc = activate(&g_act[1], scr, !(pad != 0xFFFF && g_fd[pad].ctl == g_fd[scr].ctl));
      lstr("touch screen open rc="); lh8((UCHAR)(rc & 0xFF)); lnl();
      if (!rc) {
         g_act[1].used = 1;
         setup_decoders(&g_act[1], 1);
      }
   }

   if (g_act[0].used && g_tpgpio_base) {
      /* PADCFG offset: PADBAR (community register 0Ch) + pad * 16.  Reports are read only while the pad's RX state is low, the
       * way the line behaves when the device has a report ready (active low); blind reads return stale duplicates on some pads. */
      volatile UCHAR *g = bar_map2(g_tpgpio_base & 0xFFFFF000UL, 0x2000UL);

      if (g) {
         ULONG padbar = *(volatile ULONG *)(g + 0x0C) & 0xFFFFUL;
         ULONG off = padbar + g_tpgpio_pad * 16UL;

         lstr("GPIO community "); lh32(g_tpgpio_base); lstr(" REVID "); lh32(*(volatile ULONG *)g); lstr(" PADBAR "); lh16((USHORT)padbar);
         lstr(" pad "); lh16((USHORT)g_tpgpio_pad); lstr(" DW0 "); lh32(*(volatile ULONG *)(g + off)); lnl();
         if (off + 8 > 0x2000UL) {
            lstr("GPIO pad outside the mapped range; ignoring /GPIO"); lnl();
         } else {
            g_act[0].gpio = g; g_act[0].gpio_off = off;
         }
      } else {
         lstr("GPIO map failed; ignoring /GPIO"); lnl();
      }
   }
   if (g_want_inject && (g_act[0].used || g_act[1].used)) {
      rc = mou_attach();
      lstr("MOUSE$ attach rc="); lh8((UCHAR)(rc & 0xFF)); lnl();
      if (rc == 0) {
         g_act[0].inject = (UCHAR)(g_act[0].used && g_act[0].have_mouse);
         g_act[1].inject = (UCHAR)(g_act[1].used && g_act[1].have_touch);
         lstr("injecting:"); lstr(g_act[0].inject ? " touchpad" : ""); lstr(g_act[1].inject ? " touch screen" : ""); lnl();
      }
   }
   g_ready = 1;
   rc = timer_start();
   gpio_log();
   lstr("polling started rc="); lh8((UCHAR)(rc & 0xFF)); lstr(" - touch the pad and the screen, then TYPE \\DEV\\I2CTP$"); lnl();
   if (g_irq_req && !g_pad) {
      lstr("interrupt IRQ "); lh8(g_irq_req); lstr(" ignored: /G:xxxxxx (the interrupt pad) is missing or not usable"); lnl();
   }
   if (g_irq_req && g_pad) {
      g_irq_state = 1;
      rc = irq_start(g_irq_req);
      if (rc)
         g_irq_state = 0;
      lstr("interrupt IRQ "); lh8(g_irq_req); lstr(" SetIRQ rc="); lh8((UCHAR)(rc & 0xFF)); lnl();
   }
}

/* Logs one raw report (the first MAX_REPORTS per device only) and the decoded contacts. */
static void log_report(struct act *a, const UCHAR *rep, int n)
{
   USHORT i, k = (USHORT)(n > 32 ? 32 : n);

   a->nrep++;
   lstr(a->is_screen ? "scr " : "pad "); lh8((UCHAR)a->nrep); lstr(" @poll "); lh16(g_polls); lstr(" rx="); lh8(g_rx0); lstr(" is="); lh8(g_is0); lstr(":");
   for (i = 0; i < k; i++) {
      lputc(' ');
      lh8(rep[i]);
   }
   lnl();
   if (a->have_touch) {
      static struct touch_frame fr;
      if (touch_decode(&a->touch, rep, (u16)n, &fr)) {
         USHORT j;

         lstr("  touch count "); lh8(fr.count); lstr(":");
         for (j = 0; j < fr.n; j++)
            if (fr.c[j].tip) {
               lstr(" #"); lh16(fr.c[j].id); lputc('@'); lh16((USHORT)fr.c[j].x); lputc(','); lh16((USHORT)fr.c[j].y);
               if (!fr.c[j].conf) lstr("(palm)");
            }
         lnl();
      }
   }
   if (a->nrep >= MAX_REPORTS) {
      lstr("(log full for this device; still running)"); lnl();
   }
}

int tp_irq(void)                                  /* interrupt time */
{
   ULONG v;
   UCHAR h, k, nx;
   int   n;

   if (g_irq_state != 1 || !g_pad || !g_pad_is || !g_act[1].used)
      return 0;
   v = *g_pad;
   h = (UCHAR)(((v >> 1) & 1) | ((*g_pad_is & g_pad_bit) ? 2 : 0));
   *g_pad_is = g_pad_bit;                         /* clear the pad's status bit (write 1) */
   if (g_irq_histn < 16)
      g_irq_hist[g_irq_histn++] = h;
   g_irq_total++;
   g_irq_tick++;
   if (v & 2UL) {                                 /* line high: not a panel interrupt */
      g_irq_hi++;
      if (g_irq_hi > 8UL && g_irq_lo == 0UL)
         g_irq_state = 3;
   } else {
      g_irq_lo++;
   }
   if (g_irq_tick > 64)
      g_irq_state = 2;
   /* quiet the source: read everything the panel has (it lets go of the line when its report is read) */
   for (k = 0; k < 8; k++) {
      n = hid_poll(&g_act[1].hid, g_isr_buf, RING_LEN);
      if (n <= 0)
         break;
      if (n > RING_LEN)
         n = RING_LEN;
      nx = (UCHAR)((g_ring_h + 1) & (RING_N - 1));
      if (nx != g_ring_t) {                       /* ring not full */
         USHORT q;

         for (q = 0; q < (USHORT)n; q++)
            g_ring[g_ring_h][q] = g_isr_buf[q];
         g_ring_n[g_ring_h] = (UCHAR)n;
         g_ring_h = nx;
         g_irq_reps++;
      }
   }
   dd_dh_eoi(g_irq_req);
   hook_arm();
   return 1;
}

void tp_tick(void)                                /* timer tick time */
{
   g_irq_tick = 0;
}

/* The next report of a device: from the interrupt ring while the interrupt is in use, else straight from the panel. */
static int next_report(struct act *a, UCHAR *rep, USHORT max)
{
   if (a->is_screen && g_irq_state == 1) {
      USHORT q, n;

      if (g_ring_t == g_ring_h)
         return 0;
      n = g_ring_n[g_ring_t];
      if (n > max)
         n = max;
      for (q = 0; q < n; q++)
         rep[q] = g_ring[g_ring_t][q];
      g_ring_t = (UCHAR)((g_ring_t + 1) & (RING_N - 1));
      return (int)n;
   }
   return hid_poll(&a->hid, rep, (u16)max);
}

/* Sends translated touch events to MOUSE.SYS.  OS/2 event mask: 1 motion, 2 motion with button 1, 4 button 1, 8 motion with button 2, 0x10 button 2. */
static void inject_events(struct act *a, const struct ptr_event *ev, USHORT ne, USHORT xs, USHORT ys)
{
   USHORT j;

   for (j = 0; j < ne; j++) {
      UCHAR m;

      if (ev[j].buttons & 2)      m = (UCHAR)(ev[j].moved ? 0x08 : 0x10);
      else if (ev[j].buttons & 1) m = (UCHAR)(ev[j].moved ? 2 : 4);
      else                        m = 1;
      if (mou_abs(ev[j].x, ev[j].y, xs, ys, m))
         a->nfail++;
      a->nmoves++;
      if (a->nrep <= MAX_REPORTS && a->nmoves < 60) {
         lstr("  abs "); lh8(m); lputc(' '); lh16(ev[j].x); lputc(','); lh16(ev[j].y); lnl();
      }
   }
}

/* Drains one device. Touchpad movement is added up and handed to MOUSE.SYS in one call. */
static void poll_one(struct act *a)
{
   UCHAR  rep[64];
   int    n;
   USHORT drained;
   long   dx = 0, dy = 0, wh = 0;
   UCHAR  btn = a->prev_btn, any = 0;

   if (a->is_screen && g_pad) {
      g_rx0 = (UCHAR)((*g_pad >> 1) & 1);
      g_is0 = (UCHAR)((*g_pad_is & g_pad_bit) ? 1 : 0);
      if (!g_rx0) g_lowpolls++;
      if (g_is0) g_ispolls++;
   }
   for (drained = 0; drained < 16; drained++) {
      if (a->gpio && (*(volatile ULONG *)(a->gpio + a->gpio_off) & 2UL))
         break;                                 /* interrupt line high: no report waiting */
      n = next_report(a, rep, (USHORT)sizeof rep);
      if (n <= 0)
         break;
      g_pn++;
      if (a->is_screen && n > 1 && (rep[0] == 0x06 || rep[0] == 0x0B) && g_penlog < 250 && (g_penlog < 30 || rep[1] != g_penflags)) {
         USHORT q, m = (USHORT)(n > 28 ? 28 : n);        /* pen reports: raw, the first 30 and then every change of the flags byte */

         g_penlog++;
         g_penflags = rep[1];
         lstr("pen "); lh8(g_penlog); lstr(" len "); lh8((UCHAR)n); lstr(":");
         for (q = 0; q < m; q++) {
            lputc(' '); lh8(rep[q]);
         }
         lnl();
      }
      if (a->nrep < MAX_REPORTS)
         log_report(a, rep, n);
      if (a->inject && a->is_screen) {
         static struct touch_frame fr;
         static struct ptr_event   ev[2];

         if (touch_decode(&a->touch, rep, (u16)n, &fr)) {
            USHORT ne;

            a->ts.tick = (USHORT)(dd_ms() >> 5);                /* real time in 32 ms units: polls now run at the report rate */
            ne = (USHORT)ts_feed(&a->ts, &fr, a->touch.xmax, a->touch.ymax, ev);
            inject_events(a, ev, ne, (USHORT)a->touch.xmax, (USHORT)a->touch.ymax);
         } else if (a->have_pen) {
            static struct pen_rep     pr;
            static struct ptr_event   pe[2];

            if (pen_decode(&a->pen, rep, (u16)n, &pr))
               inject_events(a, pe, (USHORT)pen_feed(&a->ps, &pr, a->pen.xmax, a->pen.ymax, pe), (USHORT)a->pen.xmax, (USHORT)a->pen.ymax);
         }
      } else if (a->inject) {
         struct mouse_ev me;

         if (mouse_decode(&a->mouse, rep, (u16)n, &me)) {
            dx += me.dx; dy += me.dy; wh += me.wheel;
            btn = me.buttons;
            any = 1;
         }
      }
   }
   if (a->inject && a->is_screen && a->have_touch) {     /* a motionless finger may send no reports: still reach the hold time */
      static struct ptr_event ev2[2];

      a->ts.tick = (USHORT)(dd_ms() >> 5);
      inject_events(a, ev2, (USHORT)ts_idle(&a->ts, a->touch.xmax, a->touch.ymax, ev2), (USHORT)a->touch.xmax, (USHORT)a->touch.ymax);
   }
   if (a->inject && !a->is_screen && any && (dx || dy || wh || btn != a->prev_btn)) {
      if (mou_move(dx, dy, wh, btn)) {
         if (!a->nfail)
            lstr("MOUSE$ call returned an error status\r\n");
         a->nfail++;
      }
      a->nmoves++;
      a->prev_btn = btn;
   }
}

/* Called from the context hook about every 32 ms.  Every 128 polls a line "stat ..." is logged if any report arrived:
   real time span, reports, most reports in one poll, longest gap between two polls and the longest poll (milliseconds). */
void tp_poll(void)
{
   static ULONG  t_prev, t_win;
   static USHORT w_polls, w_reps, w_maxrep, w_maxgap, w_maxdur, w_lines;
   ULONG  t0, t1;
   USHORT d;

   if (!g_ready)
      return;
   g_polls++;
   g_pn = 0;
   t0 = dd_ms();
   if (g_act[0].used)
      poll_one(&g_act[0]);
   if (g_act[1].used)
      poll_one(&g_act[1]);
   if (g_irq_state == 1) {                        /* interrupts expected: a line that stays low with none arriving means they do not work */
      if (g_irq_total != g_irq_seen) {
         g_irq_seen = g_irq_total;
         g_irq_deaf = 0;
      } else if (!g_rx0) {
         if (++g_irq_deaf >= 4)
            g_irq_state = 4;
      } else {
         g_irq_deaf = 0;
      }
   }
   if (g_irq_state >= 2 && !g_irq_unhooked) {     /* the interrupt is off: give the IRQ back */
      g_irq_unhooked = 1;
      irq_stop(g_irq_req);
   }
   if (g_irq_state != g_irq_laststate) {
      g_irq_laststate = g_irq_state;
      lstr("interrupt state "); lh8(g_irq_state); lstr(" total "); lh32(g_irq_total); lstr(" low "); lh32(g_irq_lo);
      lstr(" high "); lh32(g_irq_hi); lnl();
      if (g_irq_histn && !g_irq_histlog) {
         USHORT q;

         g_irq_histlog = 1;
         lstr("interrupt history (bit0 line level, bit1 IS on entry, bit2 IS after clear):");
         for (q = 0; q < g_irq_histn; q++) {
            lputc(' '); lh8(g_irq_hist[q]);
         }
         lnl();
      }
   }
   t1 = dd_ms();
   if (!w_polls)
      t_win = t0;
   if (t_prev) {
      d = (USHORT)(t0 - t_prev);
      if (d > w_maxgap) w_maxgap = d;
   }
   t_prev = t0;
   d = (USHORT)(t1 - t0);
   if (d > w_maxdur) w_maxdur = d;
   w_reps = (USHORT)(w_reps + g_pn);
   if (g_pn > w_maxrep) w_maxrep = g_pn;
   if (++w_polls >= 128) {
      if (w_reps && w_lines < 40) {
         lstr("stat polls=0080 span="); lh16((USHORT)(t1 - t_win)); lstr("ms reps="); lh16(w_reps);
         lstr(" maxrep="); lh16(w_maxrep); lstr(" maxgap="); lh16(w_maxgap); lstr("ms maxdur="); lh16(w_maxdur); lstr("ms low="); lh16(g_lowpolls); lstr(" irq="); lh32(g_irq_total); lstr("/"); lh32(g_irq_lo); lstr("/"); lh32(g_irq_hi); lstr(" st="); lh8(g_irq_state); lstr(" ireps="); lh32(g_irq_reps);
         lstr("ms"); lnl();
         w_lines++;
      }
      w_polls = w_reps = w_maxrep = w_maxgap = w_maxdur = 0;
      g_lowpolls = g_ispolls = 0;
   }
}

void tp_stop(void)
{
   g_ready = 0;
   timer_stop();
}
