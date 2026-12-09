/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * dbg.c - COM1 trace plus a log buffer that can be read back with  TYPE \DEV\I2CTP$
 */
#include "drv.h"

#define LOG_SZ 32768U

static char   g_log[LOG_SZ];
static USHORT g_logn;
static USHORT g_rd_sfn = 0xFFFF;
static USHORT g_rd_pos;

void lputc(char c)
{
   tcom_always(c);
   if (g_logn < LOG_SZ)
      g_log[g_logn++] = c;
}

void lstr(const char *s)
{
   while (*s)
      lputc(*s++);
}

void lh8(UCHAR b)
{
   static const char hx[] = "0123456789ABCDEF";

   lputc(hx[(b >> 4) & 0x0F]);
   lputc(hx[b & 0x0F]);
}

void lh16(USHORT w) { lh8((UCHAR)(w >> 8)); lh8((UCHAR)w); }
void lh32(ULONG v)  { lh16((USHORT)(v >> 16)); lh16((USHORT)v); }
void lnl(void)      { lputc(13); lputc(10); }

void dd_dev_open(USHORT sfn)
{
   g_rd_sfn = sfn;
   g_rd_pos = 0;
}

void dd_dev_close(USHORT sfn)
{
   if (sfn == g_rd_sfn)
      g_rd_sfn = 0xFFFF;
}

/* Copies up to n bytes of the log to the caller's (physical) buffer; returns the byte count (0 = end of log). */
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n)
{
   UCHAR *va;
   USHORT k;

   if (sfn != g_rd_sfn || g_rd_pos >= g_logn || !n)
      return 0;
   k = (USHORT)(g_logn - g_rd_pos);
   if (k > n)
      k = n;
   va = (UCHAR *)phys_ioremap(phys, k);
   if (!va)
      return 0;
   rt_movmem(va, g_log + g_rd_pos, k);
   phys_iounmap(va);
   g_rd_pos = (USHORT)(g_rd_pos + k);
   return k;
}
