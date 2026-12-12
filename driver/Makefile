# SPDX-License-Identifier: GPL-2.0-only
# Mixed 16/32-bit LX PHYSDEVICE build with Open Watcom 2.0 (wcc386, wasm, wlink).
# Cross build on Linux (binl64 on PATH, WATCOM set):  make
CFLAGS = -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=os2 -i=src -i=../core
AFLAGS = -5p -bt=os2 -zq -i=os2

ASM    = startup16 rt32 end16
SRC    = strat pci mem dbg tp mouinj
CORE   = i2c_dw i2c_hid hidparse touch tsmouse mouse pen
HDRS   = os2/kee.h os2/os2dd.h src/drv.h ../core/types.h ../core/i2c_dw.h ../core/i2c_hid.h ../core/hidparse.h ../core/touch.h ../core/tsmouse.h ../core/mouse.h ../core/pen.h

OBJS   = $(addprefix obj/,$(addsuffix .obj,$(ASM) $(SRC) $(CORE)))

I2CTP.SYS: obj $(OBJS) i2ctp.lnk
	wlink @i2ctp.lnk

obj:
	mkdir -p obj

obj/%.obj: os2/%.asm os2/segments.inc
	wasm $(AFLAGS) -fo=$@ $<

obj/%.obj: src/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: ../core/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

clean:
	rm -rf obj I2CTP.SYS I2CTP.map

.PHONY: clean
