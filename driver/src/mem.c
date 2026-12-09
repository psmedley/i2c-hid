/* SPDX-License-Identifier: GPL-2.0-only */
/* mem.c - task-time physical-to-linear mapping (same algorithm as uniaud32 __ioremap / iounmap). */
#include "drv.h"

void *phys_ioremap(ULONG phys, ULONG size)
{
   ULONG off  = phys & 0xFFFUL;
   ULONG base = phys & ~0xFFFUL;
   ULONG len  = (size + off + 0xFFFUL) & ~0xFFFUL;
   void *va   = NULL;
   short sel  = 0;

   if (!len)
      len = 4096UL;
   if (KernVMAlloc(len, KEE_VMA_PHYS, &va, (void **)&base, &sel) != 0 || !va)
      return NULL;
   return (void *)((UCHAR *)va + off);
}

void phys_iounmap(void *va)
{
   if (va)
      KernVMFree((void *)(((ULONG)va) & ~0xFFFUL));
}
