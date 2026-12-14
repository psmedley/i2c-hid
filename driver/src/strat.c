/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * strat.c - 32-bit strategy routine, Ring-0 INIT and KernVMLock segment locking.
 *
 * Boot flow (mixed 16/32-bit LX PHYSDEVICE, same scheme as the iwlwifi driver):
 *   1. I2CHLP$ CMD_INIT (Ring 3) saves DevHelpInit.
 *   2. I2CTP$ CMD_INIT (Ring 3, startup16.asm) opens I2CHLP$ -> Ring 0 -> rt_init32(): locks CODE32/DGROUP
 *      with KernVMLock and parses the DEVICE= line.
 *   3. Closing I2CHLP$ -> rt_init32_done() (boot banner), then Ring 3 prints it with DosWrite.
 *   4. CMD_INITCOMPLETE: tp_start() probes the hardware (BAR mapping needs task-time services).
 */
#include "drv.h"

INIT16_SHARED *g_init16;
USHORT         g_data16_sel;
ULONG          g_cs32_start, g_cs32_len;
ULONG          g_ds32_start, g_ds32_len;

/* Boot messages follow the EDM2 "Suggestion for OS/2 and eComStation Drivers Arguments": quiet by default (errors only),
 * /V verbose (version, build date, hardware found), /Q nothing at all, /W wait for a key, /AA beep when loaded.  Every line
 * starts with "I2CTP: " and long messages are wrapped at 79 columns with the prefix on every line.  No copyright, license or
 * author text is printed here (README.md, LICENSE and the sources carry it). */
static USHORT g_opt_v, g_opt_q, g_opt_w, g_opt_aa;
static KEEVMLock g_lock_code32, g_lock_data32;

#define BM_COLS    79
#define BM_PREFIX  DRV_NAME ": "
#define BM_PRELEN  (sizeof(BM_PREFIX) - 1)

static void out_char(char c)
{
   tcom_always(c);
   if (g_init16 && g_init16->msg_len < INIT16_MBUF_SZ - 1)
      g_init16->msg_buf[g_init16->msg_len++] = c;
}

/* One message, word-wrapped; every output line gets the prefix.  Nothing is printed with /Q. */
static void msg(const char *text)
{
   int len = 0, n, cut, i;

   if (g_opt_q || !text)
      return;
   while (text[len])
      len++;
   while (len > 0) {
      n = len;
      if (n > BM_COLS - (int)BM_PRELEN) {
         cut = BM_COLS - (int)BM_PRELEN;
         while (cut > 0 && text[cut] != ' ')
            cut--;
         n = cut ? cut : BM_COLS - (int)BM_PRELEN;
      }
      for (i = 0; i < (int)BM_PRELEN; i++)
         out_char(BM_PREFIX[i]);
      for (i = 0; i < n; i++)
         out_char(text[i]);
      out_char('\r'); out_char('\n');
      text += n;
      len -= n;
      if (len > 0 && *text == ' ') {
         text++;
         len--;
      }
   }
}

/* "I2CTP: I2CTP.SYS could not be loaded. <reason>" and the failing return code for INIT. */
static void fail(const char *reason)
{
   static char line[160];
   const char *p;
   USHORT n = 0;

   for (p = DRV_FILE " could not be loaded. "; *p && n < sizeof line - 1; p++) line[n++] = *p;
   for (p = reason; *p && n < sizeof line - 1; p++) line[n++] = *p;
   line[n] = 0;
   msg(line);
   if (g_init16)
      g_init16->init_rc = STDON | STERR | ERROR_I24_GEN_FAILURE;
}

static void hex4(char *d, USHORT v)
{
   static const char h[] = "0123456789ABCDEF";

   d[0] = h[(v >> 12) & 15]; d[1] = h[(v >> 8) & 15]; d[2] = h[(v >> 4) & 15]; d[3] = h[v & 15];
}

/* After the last message: /W adds the "press a key" line and asks the 16-bit part to wait, /AA asks it to beep (success only). */
static void finish(int ok)
{
   USHORT fl = 0;

   if (g_opt_w && !g_opt_q) {
      msg("Press any key to continue.");
      fl |= 1;
   }
   if (ok && g_opt_aa)
      fl |= 2;
   if (g_init16)
      g_init16->init_flags = fl;
}

static int is_sep(char c) { return c == 0 || c == ' ' || c == '\t'; }
static int is_hex(char c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f'); }

/* The CONFIG.SYS arguments: the line starts with the driver's file name.  Returns 0 if every parameter is valid:
 * /V /Q /W /AA /L /S /M /P2, /C:hex /A:hex /R:hex /I:hex /G:hex, /BAR:hex and /GPIO:hex:decimal.  The values themselves are read by tp_parse_args(). */
static int parse_boot_args(const char *a)
{
   const char *p = a;

   if (!p)
      return 0;
   while (*p && !is_sep(*p))                       /* the driver file name */
      p++;
   for (;;) {
      char c;

      while (*p == ' ' || *p == '\t')
         p++;
      if (!*p)
         return 0;
      if (*p != '/')
         return 1;
      c = (char)(p[1] & 0xDF);
      p += 2;
      if (c == 'V' && is_sep(*p))      g_opt_v = 1;
      else if (c == 'Q' && is_sep(*p)) g_opt_q = 1;
      else if (c == 'W' && is_sep(*p)) g_opt_w = 1;
      else if (c == 'L' && is_sep(*p)) ;
      else if (c == 'A' && (*p & 0xDF) == 'A' && is_sep(p[1])) { g_opt_aa = 1; p++; }
      else if (c == 'P' && *p == '2' && is_sep(p[1])) p++;
      else if ((c == 'S' || c == 'M') && is_sep(*p)) ;               /* /S slow I2C timing; /M (old) accepted */
      else if (c == 'B' && (*p & 0xDF) == 'A' && (p[1] & 0xDF) == 'R' && p[2] == ':' && is_hex(p[3])) {    /* /BAR:hex */
         p += 3;
         while (is_hex(*p))
            p++;
         if (!is_sep(*p))
            return 1;
      }
      else if (c == 'G' && (*p & 0xDF) == 'P' && (p[1] & 0xDF) == 'I' && (p[2] & 0xDF) == 'O' && p[3] == ':' && is_hex(p[4])) {
         p += 4;                                                      /* /GPIO:hex:decimal */
         while (is_hex(*p))
            p++;
         if (*p != ':' || p[1] < '0' || p[1] > '9')
            return 1;
         p++;
         while (*p >= '0' && *p <= '9')
            p++;
         if (!is_sep(*p))
            return 1;
      }
      else if ((c == 'A' || c == 'C' || c == 'R' || c == 'I' || c == 'G') && *p == ':' && is_hex(p[1])) {
         p++;
         while (is_hex(*p))
            p++;
         if (!is_sep(*p))
            return 1;
      } else
         return 1;
   }
}

static int lock_segments32(void)
{
   ULONG b, e, sz;

   b = ((ULONG)_OffBeginDS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalDS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_ds32_start = b;
   g_ds32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_data32, (KEEVMPageList *)-1, NULL))
      return -1;

   b = ((ULONG)_OffBeginCS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalCS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_cs32_start = b;
   g_cs32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_code32, (KEEVMPageList *)-1, NULL))
      return -2;
   return 0;
}

/* ---- clock -------------------------------------------------------------------------- */
ULONG dd_ms(void)
{
   volatile ULONG *sis = (volatile ULONG *)_KernSISData;
   return sis[1];                               /* SIS_MsCount at byte offset +4 in GINFOSEG */
}

#define EVT_SLEEP 0x51434101UL

void dd_msleep(USHORT ms)
{
   KernBlock(EVT_SLEEP, (ULONG)ms, KEE_BLOCK_NOSIGNALS, NULL, NULL);
}

/* ---- Ring-0 INIT phase 1 (startup16.asm -> rt32.asm:INIT32_) ------------------------- */
void __cdecl rt_init32(FARPTR16 rp_fp16, USHORT data16_sel, USHORT off_init16)
{
   RP_INIT *rp;
   const char *args = NULL;
   static USHORT devs[8];

   tcom_always('I'); tcom_always('0');
   g_data16_sel = data16_sel;
   g_init16 = (INIT16_SHARED *)rt_virt16_to_lin(MAKE_FP16(data16_sel, off_init16));

   rp = (RP_INIT *)rt_virt16_to_lin(rp_fp16);
   if (rp && FP16_VALID(rp->Args))
      args = (const char *)rt_virt16_to_lin(rp->Args);
   if (parse_boot_args(args)) {
      fail("Invalid parameter.");
      finish(0);
      return;
   }
   if (lock_segments32()) {
      fail("Locking the driver memory failed.");
      finish(0);
      return;
   }
   if (tp_controllers(devs, 8) <= 0) {
      fail("No Intel Serial IO I2C controller was found.");
      finish(0);
      return;
   }
   tp_parse_args(args);
   if (rp)
      rp->Data1 = 0;
}

/* ---- Ring-0 INIT phase 2 (I2CHLP$ CMD_CLOSE) ------------------------------------------ */
void __cdecl rt_init32_done(void)
{
   static USHORT devs[8];
   static char   line[96];
   int           n, i, k = 0;
   const char   *p;

   if (!g_init16 || g_init16->init_rc)
      return;
   if (g_opt_v) {
      for (p = DRV_FILE " version " DRV_VERSION ", built " DRV_DATE "."; *p && k < (int)sizeof line - 1; p++) line[k++] = *p;
      line[k] = 0;
      msg(line);
      n = tp_controllers(devs, 8);
      k = 0;
      for (p = "Intel Serial IO I2C controllers found:"; *p; p++) line[k++] = *p;
      for (i = 0; i < n && k < (int)sizeof line - 8; i++) {
         line[k++] = ' ';
         hex4(line + k, devs[i]);
         k += 4;
      }
      line[k++] = '.';
      line[k] = 0;
      msg(line);
   }
   finish(1);
}

static void rt_initdone(RPH *rp)
{
   tp_start();
   rp->Status |= STDON;
}

/* ---- 32-bit post-INIT strategy routine (startup16.asm -> STRATEGY32_) ------------------ */
USHORT __cdecl rt_strategy32(FARPTR16 rp_fp16)
{
   USHORT sel = FP16_SEL(rp_fp16);
   USHORT off = FP16_OFF(rp_fp16);
   union {
      RPH          rph;
      RP_OPENCLOSE oc;
      RP_RW        rw;
   } rp;

   if (!FP16_VALID(rp_fp16))
      return STDON | STERR | ERROR_I24_GEN_FAILURE;

   copy_from_sel16(&rp.rph, sel, off, (USHORT)sizeof(RPH));
   rp.rph.Status = 0;

   switch (rp.rph.Cmd) {
   case CMD_INITCOMPLETE:
      rt_initdone(&rp.rph);
      break;
   case CMD_OPEN:
      copy_from_sel16(&rp.oc, sel, off, (USHORT)sizeof(RP_OPENCLOSE));
      rp.rph.Status = 0;
      dd_dev_open(rp.oc.sfn);
      rp.rph.Status |= STDON;
      break;
   case CMD_CLOSE:
      copy_from_sel16(&rp.oc, sel, off, (USHORT)sizeof(RP_OPENCLOSE));
      rp.rph.Status = 0;
      dd_dev_close(rp.oc.sfn);
      rp.rph.Status |= STDON;
      break;
   case CMD_READ: {
      USHORT cnt;

      copy_from_sel16(&rp.rw, sel, off, (USHORT)sizeof(RP_RW));
      rp.rph.Status = 0;
      cnt = dd_dev_read(rp.rw.sfn, rp.rw.Xfer, rp.rw.Count);
      /* updated Count goes back to the caller's RP_RW (offset 18: RPH(13)+Media(1)+Xfer(4)) */
      copy_to_sel16(sel, (USHORT)(off + 18), &cnt, (USHORT)sizeof(cnt));
      rp.rph.Status |= STDON;
      break;
   }
   case CMD_SHUTDOWN:
      tp_stop();
      rp.rph.Status |= STDON;
      break;
   default:
      rp.rph.Status |= STDON;
      break;
   }
   return rp.rph.Status;
}
