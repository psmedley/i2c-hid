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

static USHORT g_opt_v = 1, g_opt_q;
static KEEVMLock g_lock_code32, g_lock_data32;

static void say(const char *s)
{
   const char *p;

   if (g_opt_q || !s)
      return;
   for (p = s; *p; p++) {
      tcom_always(*p);
      if (g_init16 && g_init16->msg_len < INIT16_MBUF_SZ - 3)
         g_init16->msg_buf[g_init16->msg_len++] = *p;
   }
   tcom_always(13); tcom_always(10);
   if (g_init16 && g_init16->msg_len < INIT16_MBUF_SZ - 2) {
      g_init16->msg_buf[g_init16->msg_len++] = '\r';
      g_init16->msg_buf[g_init16->msg_len++] = '\n';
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

   tcom_always('I'); tcom_always('0');
   g_data16_sel = data16_sel;
   g_init16 = (INIT16_SHARED *)rt_virt16_to_lin(MAKE_FP16(data16_sel, off_init16));

   if (lock_segments32()) {
      say(DRV_NAME ": could not be loaded: KernVMLock failed on 32-bit segments.");
      if (g_init16)
         g_init16->init_rc = STDON | STERR | ERROR_I24_GEN_FAILURE;
      return;
   }

   rp = (RP_INIT *)rt_virt16_to_lin(rp_fp16);
   if (rp && FP16_VALID(rp->Args))
      args = (const char *)rt_virt16_to_lin(rp->Args);
   if (args) {
      const char *p;

      for (p = args; *p; p++)
         if (p[0] == '/' && (p[1] & 0xDF) == 'Q')
            g_opt_q = 1;
   }
   tp_parse_args(args);
   if (rp)
      rp->Data1 = 0;
}

/* ---- Ring-0 INIT phase 2 (I2CHLP$ CMD_CLOSE) ------------------------------------------ */
void __cdecl rt_init32_done(void)
{
   if (!g_init16 || g_init16->init_rc)
      return;
   if (g_opt_v)
      say(DRV_NAME " " DRV_VERSION ": I2C-HID touchpad diagnostic driver. Probe runs at end of boot; read \\DEV\\I2CTP$.");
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
