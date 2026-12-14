/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * drv.h - services shared by the modules of the I2C trackpad driver (diagnostic build).
 */
#ifndef DRV_H
#define DRV_H

#include "os2dd.h"

#define DRV_NAME     "I2CTP"
#define DRV_VERSION  "0.0.10"
#define DRV_FILE     "I2CTP.SYS"
#define DRV_DATE     __DATE__

typedef union { ULONG l; USHORT w[2]; UCHAR b[4]; } U32;

/* ---- log (dbg.c): everything goes to COM1 and to a buffer readable from \DEV\I2CTP$ ----------- */
void   lputc(char c);
void   lstr(const char *s);
void   lh8(UCHAR b);
void   lh16(USHORT w);
void   lh32(ULONG v);
void   lnl(void);
void   dd_dev_open(USHORT sfn);
void   dd_dev_close(USHORT sfn);
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n);

/* ---- strat.c ------------------------------------------------------------------------------------ */
ULONG  dd_ms(void);
void   dd_msleep(USHORT ms);

/* ---- mem.c -------------------------------------------------------------------------------------- */
void  *phys_ioremap(ULONG phys, ULONG size);    /* task-time physical mapping (KernVMAlloc) */
void   phys_iounmap(void *va);

/* ---- PCI and MMIO (pci.c) ---------------------------------------------------------------------- */
typedef struct {
   USHORT bdf;
   USHORT ven, dev;
   USHORT cls;                                  /* base class << 8 | sub class */
   ULONG  bar0;
   UCHAR  bar64;                                /* BAR0 is a 64-bit memory BAR */
   UCHAR  irq_line, irq_pin;
} PCIDEV;

int    pci_list_serialio(void);                 /* logs every Intel LPSS controller found       */
int    pci_find(USHORT ven, USHORT dev, PCIDEV *out);
int    pci_find_many(const USHORT *ids, USHORT n, PCIDEV *out, USHORT max);   /* Intel (8086) IDs from a table, one bus pass */
int    pci_assign_bar0(PCIDEV *d, ULONG addr);
int    pci_enable(const PCIDEV *d);             /* memory space + bus master, D0                */
int    bar_map(ULONG bar0, ULONG len);
void   bar_unmap(void);
volatile UCHAR *bar_map2(ULONG bar0, ULONG len);   /* independent mapping, kept for polling */
USHORT pci_get_cmd(USHORT bdf);
void   pci_set_cmd(USHORT bdf, USHORT cmd);
ULONG  mmio_rd(ULONG off);
void   mmio_wr(ULONG off, ULONG v);
int    hook_init(void);
void   hook_arm(void);
void   __cdecl dd_hook_c(void);
void   __cdecl dd_timer_c(void);
USHORT __cdecl dd_irq_c(void);
int    timer_start(void);
void   timer_stop(void);

/* ---- mouinj.c: feeding MOUSE.SYS through its IDC entry ------------------------------------------ */
int    mou_attach(void);                        /* 0 = MOUSE$ found and its IDC entry looks valid */
/* relative movement; buttons bit0 left, bit1 right, bit2 middle (current state); returns 0 if MOUSE.SYS accepted it */
int    mou_move(long dx, long dy, long wheel, UCHAR buttons);

/* absolute position (function 60h): x,y within 0..xsize/ysize; event = OS/2 mouse event mask (1 move, 2 move+B1, 4 B1 change) */
int    mou_abs(USHORT x, USHORT y, USHORT xsize, USHORT ysize, UCHAR event);
void   mou_set_pack2(void);                     /* MouseDataAbsolute with 2-byte alignment (12 bytes) instead of 11 */

/* ---- tp.c: the trackpad bring-up ---------------------------------------------------------------- */
void   tp_parse_args(const char *args);
int    tp_controllers(USHORT *devs, USHORT max);   /* INIT time: device IDs of the Intel Serial IO I2C controllers found, count */
void   tp_start(void);                          /* CMD_INITCOMPLETE time: probe the hardware    */
void   tp_poll(void);                           /* called from the context hook                 */
void   tp_stop(void);
int    tp_irq(void);                            /* interrupt time: the touch panel's interrupt (1 = ours)  */
void   tp_tick(void);                           /* timer tick time: storm guard                            */
void   irq_stop(UCHAR irq);                    /* DevHlp_UnSetIRQ (task time)                             */
int    irq_start(UCHAR irq);                    /* DevHlp_SetIRQ (exclusive) for the touch panel interrupt */

#endif
