/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * pci.c - PCI discovery (configuration mechanism #1, plain port I/O: needs no BIOS, so it works
 * in UEFI/non-CSM boots), BAR0 MMIO, and the timer -> context hook polling driver.
 */
#include "drv.h"

#define PCI_ADDR_PORT   0x0CF8
#define PCI_DATA_PORT   0x0CFC

#define PCI_CMD_MEM     0x0002
#define PCI_CMD_MASTER  0x0004

static volatile UCHAR *g_bar0_va;
static ULONG           g_bar_len;

/* ---- configuration space ------------------------------------------------------------ */
static ULONG cfg_rd(USHORT bdf, UCHAR reg)
{
   USHORT fl;
   ULONG  v;

   fl = rt_irq_save();
   dd_outpd(PCI_ADDR_PORT, 0x80000000UL | ((ULONG)bdf << 8) | (ULONG)(reg & 0xFC));
   v = dd_inpd(PCI_DATA_PORT);
   rt_irq_restore(fl);
   return v;
}

static void cfg_wr(USHORT bdf, UCHAR reg, ULONG v)
{
   USHORT fl;

   fl = rt_irq_save();
   dd_outpd(PCI_ADDR_PORT, 0x80000000UL | ((ULONG)bdf << 8) | (ULONG)(reg & 0xFC));
   dd_outpd(PCI_DATA_PORT, v);
   rt_irq_restore(fl);
}

static void fill(USHORT bdf, ULONG id, PCIDEV *o)
{
   ULONG r;

   o->bdf = bdf;
   o->ven = (USHORT)(id & 0xFFFF);
   o->dev = (USHORT)(id >> 16);
   r = cfg_rd(bdf, 0x08);
   o->cls = (USHORT)(r >> 16);
   o->bar0 = 0;
   r = cfg_rd(bdf, 0x10);
   if (!(r & 1UL)) {                            /* memory BAR */
      o->bar0 = r & 0xFFFFFFF0UL;
      if ((r & 0x06) == 0x04 && cfg_rd(bdf, 0x14) != 0UL) {
         lstr("[BAR0 above 4 GB, not reachable]"); lnl();
         o->bar0 = 0;
      }
   }
   r = cfg_rd(bdf, 0x3C);
   o->irq_line = (UCHAR)(r & 0xFF);
   o->irq_pin  = (UCHAR)((r >> 8) & 0xFF);
}

/* Calls visit(bdf, id) for every function present on the bus. */
typedef int (*VISIT)(USHORT bdf, ULONG id, void *arg);

static int scan(VISIT visit, void *arg)
{
   USHORT bus, dev, fn, bdf;
   ULONG  id, hdr;
   int    rc;

   for (bus = 0; bus < 256; bus++)
      for (dev = 0; dev < 32; dev++)
         for (fn = 0; fn < 8; fn++) {
            bdf = (USHORT)((bus << 8) | (dev << 3) | fn);
            id = cfg_rd(bdf, 0x00);
            if ((id & 0xFFFFUL) == 0xFFFFUL) {
               if (fn == 0)
                  break;
               continue;
            }
            rc = visit(bdf, id, arg);
            if (rc)
               return rc;
            if (fn == 0) {
               hdr = cfg_rd(bdf, 0x0C);
               if (!(hdr & 0x00800000UL))        /* not multi-function */
                  break;
            }
         }
   return 0;
}

/* ---- list every Intel Serial IO (LPSS) controller: class 11h/80h "signal processing" ----- */
static int v_list(USHORT bdf, ULONG id, void *arg)
{
   PCIDEV d;
   ULONG  cmd;

   (void)arg;
   if ((id & 0xFFFFUL) != 0x8086UL)
      return 0;
   fill(bdf, id, &d);
   if (d.cls != 0x1180)
      return 0;
   cmd = cfg_rd(bdf, 0x04);
   lstr("  pci "); lh8((UCHAR)(bdf >> 8)); lputc(':'); lh8((UCHAR)((bdf >> 3) & 0x1F)); lputc('.');
   lputc((char)('0' + (bdf & 7)));
   lstr("  8086:"); lh16(d.dev);
   lstr("  BAR0="); lh32(d.bar0);
   lstr("  CMD="); lh16((USHORT)cmd);
   lstr("  IRQ="); lh8(d.irq_line); lputc('/'); lh8(d.irq_pin);
   lnl();
   (*(int *)arg)++;
   return 0;
}

int pci_list_serialio(void)
{
   int n = 0;

   scan(v_list, &n);
   return n;
}

/* ---- find one device by vendor/device ID --------------------------------------------- */
struct find_arg { USHORT ven, dev; PCIDEV *out; };

static int v_find(USHORT bdf, ULONG id, void *p)
{
   struct find_arg *a = (struct find_arg *)p;

   if ((USHORT)(id & 0xFFFF) != a->ven || (USHORT)(id >> 16) != a->dev)
      return 0;
   fill(bdf, id, a->out);
   return 1;
}

int pci_find(USHORT ven, USHORT dev, PCIDEV *out)
{
   struct find_arg a;

   a.ven = ven; a.dev = dev; a.out = out;
   return scan(v_find, &a) ? 0 : -1;
}

/* ---- one pass: every Intel device whose ID is in a table ----------------------------- */
struct many_arg { const USHORT *ids; USHORT n, max, found; PCIDEV *out; };

static int v_many(USHORT bdf, ULONG id, void *p)
{
   struct many_arg *a = (struct many_arg *)p;
   USHORT i, dev = (USHORT)(id >> 16);

   if ((USHORT)(id & 0xFFFF) != 0x8086)
      return 0;
   for (i = 0; i < a->n; i++)
      if (a->ids[i] == dev) {
         fill(bdf, id, &a->out[a->found]);
         return ++a->found >= a->max;
      }
   return 0;
}

int pci_find_many(const USHORT *ids, USHORT n, PCIDEV *out, USHORT max)
{
   struct many_arg a;

   a.ids = ids; a.n = n; a.max = max; a.found = 0; a.out = out;
   scan(v_many, &a);
   return a.found;
}

/* Enable memory decoding and put the function in D0 (PCI power management capability). */
int pci_enable(const PCIDEV *d)
{
   ULONG  cmd = cfg_rd(d->bdf, 0x04);
   UCHAR  cap;
   USHORT guard = 0;

   cmd |= PCI_CMD_MEM | PCI_CMD_MASTER;
   cfg_wr(d->bdf, 0x04, (cmd & 0x0000FFFFUL));  /* write command only; do not touch the status bits */

   if (!(cfg_rd(d->bdf, 0x04) & 0x00100000UL))  /* status bit 4: capability list */
      return 0;
   cap = (UCHAR)(cfg_rd(d->bdf, 0x34) & 0xFC);
   while (cap && guard++ < 48) {
      ULONG c = cfg_rd(d->bdf, cap);

      if ((UCHAR)c == 0x01) {                   /* PCI Power Management */
         ULONG pm = cfg_rd(d->bdf, (UCHAR)(cap + 4));

         lstr("  PMCSR="); lh16((USHORT)pm);
         if (pm & 3UL) {
            cfg_wr(d->bdf, (UCHAR)(cap + 4), pm & 0x0000FFFCUL);   /* D0 */
            dd_msleep(20);
            lstr(" -> D0");
         }
         lnl();
         break;
      }
      cap = (UCHAR)((c >> 8) & 0xFC);
   }
   return 0;
}

USHORT pci_get_cmd(USHORT bdf)           { return (USHORT)(cfg_rd(bdf, 0x04) & 0xFFFF); }
void   pci_set_cmd(USHORT bdf, USHORT c) { cfg_wr(bdf, 0x04, (ULONG)c); }

/* ---- BAR0 MMIO ----------------------------------------------------------------------- */
int bar_map(ULONG bar0, ULONG len)
{
   if (g_bar0_va)
      return 0;
   if (!bar0)
      return -1;
   g_bar_len = len;
   g_bar0_va = (volatile UCHAR *)phys_ioremap(bar0, len);
   return g_bar0_va ? 0 : -2;
}

void bar_unmap(void)
{
   if (g_bar0_va) {
      phys_iounmap((void *)g_bar0_va);
      g_bar0_va = 0;
   }
}

volatile UCHAR *bar_map2(ULONG bar0, ULONG len)
{
   return bar0 ? (volatile UCHAR *)phys_ioremap(bar0, len) : 0;
}

ULONG mmio_rd(ULONG off)
{
   if (!g_bar0_va || off + 4 > g_bar_len)
      return 0xFFFFFFFFUL;
   return *(volatile ULONG *)(g_bar0_va + off);
}

void mmio_wr(ULONG off, ULONG v)
{
   if (!g_bar0_va || off + 4 > g_bar_len)
      return;
   *(volatile ULONG *)(g_bar0_va + off) = v;
}

/* ---- timer (interrupt time) -> context hook (task-like time) polling ----------------- */
static ULONG  g_hook;
static USHORT g_hook_ok, g_timer_on, g_poll_on;
USHORT        g_hook_runs, g_hook_armfail, g_tmr_ticks;

int hook_init(void)
{
   USHORT rc;

   if (g_hook_ok)
      return 0;
   KernSerialize16BitDD();
   rc = dd_dh_alloc_ctxhook(dd_ctxhook_offset(), &g_hook);
   KernUnserialize16BitDD();
   if (rc != 0)
      return -1;
   g_hook_ok = 1;
   return 0;
}

void hook_arm(void)
{
   if (g_hook_ok && dd_dh_arm_ctxhook(0UL, g_hook) != 0)
      g_hook_armfail++;
}

/* Context hook body: runs outside interrupt context, so the polled I2C transfer is allowed to take its time. */
void __cdecl dd_hook_c(void)
{
   g_hook_runs++;
   tp_poll();
}

/* DevHlp_SetTimer tick (about every 32 ms), interrupt time: only arm the hook. */
void __cdecl dd_timer_c(void)
{
   g_tmr_ticks++;
   tp_tick();
   if (g_poll_on)
      hook_arm();
}

/* The touch panel interrupt (GPIO pad GPP_E7 routed to an IOAPIC IRQ, see tp.c); claimed only when /I:xx was given. */
USHORT __cdecl dd_irq_c(void)
{
   return (USHORT)tp_irq();
}

void irq_stop(UCHAR irq)
{
   KernSerialize16BitDD();
   dd_dh_unsetirq(irq);
   KernUnserialize16BitDD();
}

/* DevHlp_SetIRQ for the touch panel's interrupt: exclusive; whether it is level / active low is up to the system's IRQ setup. */
int irq_start(UCHAR irq)
{
   USHORT rc;

   KernSerialize16BitDD();
   rc = dd_dh_setirq(dd_irq_offset(), irq, 0);
   KernUnserialize16BitDD();
   return rc ? -1 : 0;
}

int timer_start(void)
{
   if (hook_init())
      return -1;
   if (!g_timer_on) {
      if (dd_dh_settimer(dd_timer_offset()))
         return -2;
      g_timer_on = 1;
   }
   g_poll_on = 1;
   return 0;
}

void timer_stop(void)
{
   g_poll_on = 0;
   if (g_timer_on) {
      dd_dh_resettimer(dd_timer_offset());
      g_timer_on = 0;
   }
}
