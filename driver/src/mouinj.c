/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mouinj.c - hands pointer movement to MOUSE.SYS (device MOUSE$) through its IDC entry, the same interface USBMOUSE.SYS uses.
 * Function 81h (PRCIRQ_EX) takes relative movement, wheel and the current button state.  The request packet lives in the
 * DATA16 block mou_blk (+0 attach record, +16 RP_GENIOCTL, +48 MouseDataEx); mou_idc_16 (startup16.asm) makes the far call.
 */
#include "drv.h"
#include "kee.h"

#define MOU_FN_PRCIRQ_EX   0x81
#define MOU_FN_PRCIRQABS   0x60
#define MOU_OK             0x0100               /* STATUS_DONE | 0 */
#define MB_ATT             0
#define MB_RP              16
#define MB_DATA            48

extern ULONG sel_rights(USHORT sel);
#pragma aux sel_rights = "movzx edx,dx" "xor eax,eax" "lar eax,edx" parm [dx] value [eax] modify [edx];
extern ULONG sel_limit(USHORT sel);
#pragma aux sel_limit = "movzx edx,dx" "xor eax,eax" "lsl eax,edx" parm [dx] value [eax] modify [edx];

static UCHAR *g_blk;                            /* flat pointer to DATA16:mou_blk */
static ULONG  g_blk_far;
static UCHAR  g_prev_btn;
static UCHAR  g_attached;

/* An IDC far call through a bad selector from a driver header traps, so check the entry before ever using it. */
static int idc_valid(USHORT sel, USHORT ofs, USHORT dsel)
{
   if (!sel || !(sel & 0xFFF8U) || (sel & 7))
      return 0;
   if ((sel_rights(sel) & 0xF800UL) != 0x9800UL)
      return 0;
   if (ofs > sel_limit(sel))
      return 0;
   if (dsel && ((sel_rights(dsel) & 0x9000UL) != 0x9000UL))
      return 0;
   return 1;
}

/* Walks the driver chain (like Dev32Help_FindDD; DevHlp AttachDD can fault on some systems). att = { ofs, cs, idcofs, idccs, 0, ds } */
static int drv_find(const char *name8, USHORT *att)
{
   UCHAR *base, *h;
   ULONG  nx;
   USHORT n, i;

   base = (UCHAR *)KernSelToFlat(0x700000UL);
   if (!base)
      return -1;
   h = base + *(USHORT *)(base + *(USHORT *)(base + 0x0A));
   for (n = 0; n < 64 && h; n++) {
      for (i = 0; i < 8 && h[0x0A + i] == (UCHAR)name8[i]; i++) ;
      if (i == 8) {
         att[0] = *(USHORT *)(h + 6);
         att[1] = *(USHORT *)(h + 0x12);
         att[2] = *(USHORT *)(h + 8);
         att[3] = *(USHORT *)(h + 0x12);
         att[4] = 0;
         att[5] = *(USHORT *)(h + 0x14);
         if (!idc_valid(att[3], att[2], att[5]))
            return -3;
         return 0;
      }
      nx = *(ULONG *)h;
      if (nx == 0xFFFFFFFFUL)
         break;
      h = (UCHAR *)KernSelToFlat(nx);
   }
   return -2;
}

int mou_attach(void)
{
   int rc;

   g_blk_far = dd_mou16_far();
   g_blk = (UCHAR *)rt_virt16_to_lin(g_blk_far);
   if (!g_blk)
      return -1;
   rc = drv_find("MOUSE$  ", (USHORT *)(g_blk + MB_ATT));
   if (rc) {
      g_blk[4] = g_blk[5] = g_blk[6] = g_blk[7] = 0;        /* never call */
      return rc;
   }
   g_attached = 1;
   return 0;
}

static void put16(UCHAR *p, USHORT v) { p[0] = (UCHAR)v; p[1] = (UCHAR)(v >> 8); }
static void put32(UCHAR *p, ULONG v) { put16(p, (USHORT)v); put16(p + 2, (USHORT)(v >> 16)); }

/* One IDC call with each axis within -127..127. */
static int send1(long dx, long dy, long wheel, UCHAR buttons)
{
   UCHAR *rp = g_blk + MB_RP, *d = g_blk + MB_DATA;
   UCHAR  pressed = (UCHAR)(buttons & ~g_prev_btn), released = (UCHAR)(g_prev_btn & ~buttons);
   USHORT i;

   for (i = 0; i < 32; i++)
      rp[i] = 0;
   for (i = 0; i < 24; i++)
      d[i] = 0;

   put16(d + 0, 24);                            /* Length */
   d[2] = 1;                                    /* mouse ID */
   d[3] = 1;                                    /* feature: wheel */
   put32(d + 4, (ULONG)dx);
   put32(d + 8, (ULONG)dy);
   put32(d + 16, (ULONG)wheel);                 /* ScrollY */
   d[20] = 3;                                   /* buttons */
   d[21] = buttons;
   d[22] = pressed;
   d[23] = released;

   rp[0] = 29;                                  /* RPH.Len */
   rp[2] = 0x10;                                /* RPH.Cmd: generic IOCtl */
   rp[13] = 0x81;                               /* Category (ignored by MOUSE.SYS) */
   rp[14] = MOU_FN_PRCIRQ_EX;                   /* Function */
   put32(rp + 15, g_blk_far + MB_DATA);         /* ParmPacket 16:16 -> MouseDataEx */
   put16(rp + 25, 24);                          /* ParmLen */

   dd_mou_call();
   g_prev_btn = buttons;
   return (rp[3] | (rp[4] << 8)) == MOU_OK ? 0 : 1;
}

int mou_move(long dx, long dy, long wheel, UCHAR buttons)
{
   int rc = 0;

   if (!g_attached)
      return -1;
   for (;;) {
      long cx = dx > 127 ? 127 : (dx < -127 ? -127 : dx);
      long cy = dy > 127 ? 127 : (dy < -127 ? -127 : dy);

      dx -= cx; dy -= cy;
      rc |= send1(cx, cy, wheel, buttons);
      wheel = 0;
      if (!dx && !dy)
         break;
   }
   return rc;
}

/* MouseDataAbsolute as USBMOUSE.SYS defines it: UCHAR deviceStatus, USHORT positionX, positionY, SHORT wheel, USHORT resolutionX,
 * resolutionY.  MOUSE.SYS is built with byte packing (11 bytes); mou_set_pack2 (/P2) selects the 12-byte 2-aligned layout. */
static UCHAR g_pack2;

void mou_set_pack2(void) { g_pack2 = 1; }

int mou_abs(USHORT x, USHORT y, USHORT xsize, USHORT ysize, UCHAR event)
{
   UCHAR *rp = g_blk + MB_RP, *d = g_blk + MB_DATA;
   USHORT i, o = g_pack2 ? 1 : 0;

   if (!g_attached)
      return -1;
   for (i = 0; i < 32; i++)
      rp[i] = 0;
   for (i = 0; i < 16; i++)
      d[i] = 0;
   d[0] = event;
   put16(d + 1 + o, x);
   put16(d + 3 + o * 2, y);
   put16(d + 5 + o * 3, 0);                     /* wheel */
   put16(d + 7 + o * 3, xsize);
   put16(d + 9 + o * 3, ysize);

   rp[0] = 29;
   rp[2] = 0x10;
   rp[13] = 0x81;
   rp[14] = MOU_FN_PRCIRQABS;
   put32(rp + 15, g_blk_far + MB_DATA);
   put16(rp + 25, g_pack2 ? 12 : 11);

   dd_mou_call();
   return (rp[3] | (rp[4] << 8)) == MOU_OK ? 0 : 1;
}
