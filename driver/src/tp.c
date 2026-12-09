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

#define LPSS_BAR_LEN   0x1000UL
#define MAX_REPORTS    40

static USHORT g_ctl;                            /* 0 = try all */
static UCHAR  g_addr;
static USHORT g_reg;
static UCHAR  g_addr_set, g_reg_set;

static struct hal     g_hal;                    /* used while scanning */
static struct hid_dev g_hid;
static USHORT         g_ready, g_polls;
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

void tp_parse_args(const char *p)
{
   if (!p)
      return;
   for (; *p; p++) {
      if (*p == '/' && (p[1] | 0x20) == 'l' && p[2] != ':')
         g_want_inject = 0;
      if (*p == '/' && (p[1] | 0x20) == 'p' && p[2] == '2')
         mou_set_pack2();
      if (*p == '/' && p[2] == ':') {
         char c = (char)(p[1] & 0xDF);

         if (c == 'C')      g_ctl = (USHORT)hexval(p + 3);
         else if (c == 'A') { g_addr = (UCHAR)hexval(p + 3); g_addr_set = 1; }
         else if (c == 'R') { g_reg = (USHORT)hexval(p + 3); g_reg_set = 1; }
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
static int try_ctl(const PCIDEV *d, int sweep)
{
   USHORT cmd = pci_get_cmd(d->bdf);
   int    rc, found = 0;
   u32    a, b, c, e;
   UCHAR  addr;
   USHORT i, nack = 0;

   lstr("controller 8086:"); lh16(d->dev); lstr(" at "); lbdf(d->bdf); lstr("  BAR0="); lh32(d->bar0);
   lstr(sweep ? "  (full address sweep)" : "  (DSDT addresses)"); lnl();
   pci_enable(d);
   if (bar_map(d->bar0, LPSS_BAR_LEN)) {
      lstr("  BAR0 map failed"); lnl();
      pci_set_cmd(d->bdf, cmd);
      return 0;
   }
   g_hal.rd = hal_rd; g_hal.wr = hal_wr; g_hal.udelay = hal_udelay; g_hal.ctx = 0; g_hal.abrt_src = 0;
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
   struct hal       hal;
   struct hid_dev   hid;
   struct hp_layout layout;
   struct touch_dev touch;
   struct ts_state  ts;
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
   a->hal.rd = ahal_rd; a->hal.wr = ahal_wr; a->hal.udelay = hal_udelay; a->hal.ctx = (void *)a->va; a->hal.abrt_src = 0;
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
   lstr("polling started rc="); lh8((UCHAR)(rc & 0xFF)); lstr(" - touch the pad and the screen, then TYPE \\DEV\\I2CTP$"); lnl();
}

/* Logs one raw report (the first MAX_REPORTS per device only) and the decoded contacts. */
static void log_report(struct act *a, const UCHAR *rep, int n)
{
   USHORT i, k = (USHORT)(n > 32 ? 32 : n);

   a->nrep++;
   lstr(a->is_screen ? "scr " : "pad "); lh8((UCHAR)a->nrep); lstr(" @poll "); lh16(g_polls); lstr(":");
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

/* Drains one device. Touchpad movement is added up and handed to MOUSE.SYS in one call. */
static void poll_one(struct act *a)
{
   UCHAR  rep[64];
   int    n;
   USHORT drained;
   long   dx = 0, dy = 0, wh = 0;
   UCHAR  btn = a->prev_btn, any = 0;

   for (drained = 0; drained < 16; drained++) {
      n = hid_poll(&a->hid, rep, (u16)sizeof rep);
      if (n <= 0)
         break;
      if (a->nrep < MAX_REPORTS)
         log_report(a, rep, n);
      if (a->inject && a->is_screen) {
         static struct touch_frame fr;
         static struct ptr_event   ev[2];

         if (touch_decode(&a->touch, rep, (u16)n, &fr)) {
            USHORT j, ne = (USHORT)ts_feed(&a->ts, &fr, a->touch.xmax, a->touch.ymax, ev);

            for (j = 0; j < ne; j++) {
               UCHAR m = ev[j].buttons ? (UCHAR)(ev[j].moved ? 2 : 4) : 1;

               if (mou_abs(ev[j].x, ev[j].y, (USHORT)a->touch.xmax, (USHORT)a->touch.ymax, m))
                  a->nfail++;
               a->nmoves++;
               if (a->nrep <= MAX_REPORTS && a->nmoves < 60) {
                  lstr("  abs "); lh8(m); lputc(' '); lh16(ev[j].x); lputc(','); lh16(ev[j].y); lnl();
               }
            }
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

/* Called from the context hook about every 32 ms. */
void tp_poll(void)
{
   if (!g_ready)
      return;
   g_polls++;
   if (g_act[0].used)
      poll_one(&g_act[0]);
   if (g_act[1].used)
      poll_one(&g_act[1]);
}

void tp_stop(void)
{
   g_ready = 0;
   timer_stop();
}
