# I2CTP.SYS - I2C-HID touchpad driver, milestone 2a (diagnostic)

Reads the HID descriptor, the report descriptor and the first raw input reports of an I2C-HID touchpad and logs them.
It does **not** talk to the mouse stack, so it cannot change how your pointer behaves.

## Install

Copy `I2CTP.SYS` to `C:\OS2\BOOT\` and add to CONFIG.SYS:

    DEVICE=C:\OS2\BOOT\I2CTP.SYS /V

0.0.3 searches for every I2C-HID device (touchpad, touch screen, ...) and classifies each from its report descriptor: every Intel LPSS I2C controller (8086:9D60..9D65), the addresses named in the 7390 DSDT
(0x20, 0x2C, 0x0A, 0x4C ...), and, if nothing answers, a full 0x08-0x77 read-probe sweep. For every device that ACKs it
tries the HID descriptor registers 0x20, 0x01 and 0x00, keeps scanning, and logs the bus result and the DesignWare abort-source bits.

Optional switches (hex) to restrict the search: `/C:9D61` controller, `/A:2C` I2C address, `/R:20` HID descriptor
register, `/Q` silent boot.

## Use

After boot, touch the pad, then:

    TYPE \DEV\I2CTP$

The log is also written to COM1 (the same trace port the iwlwifi driver uses).

## What the log should show

1. every Intel Serial IO controller found (`8086:9D60` .. ), with BAR0, command register, IRQ
2. `dw_init rc=00  COMP_TYPE=44570140`  (DesignWare core present)
3. the SCL counts the firmware left in the controller
4. `hid_open rc=00` and the vendor/product IDs, the register map and the report descriptor as hex
5. `rep NN @poll XXXX: ...` for each raw input report (up to 64)

Send me that log and the next milestone (descriptor parser + gesture layer + MOUSE$ injection) can be matched to the real
device.

## Layout

    os2/    16-bit startup, 32-bit runtime thunks (trimmed from the iwlwifi driver skeleton)
    src/    strat.c pci.c mem.c dbg.c tp.c
    ../core portable I2C (DesignWare) and I2C-HID code, host-tested against a mock device
    Makefile, i2ctp.lnk

Build (Open Watcom 2.0, Linux cross build): `export WATCOM=...; export PATH=$WATCOM/binl64:$WATCOM/binl:$PATH INCLUDE=; make`

## Licence

The os2/ plumbing and the strat/pci/mem/dbg structure derive from the iwlwifi driver (GPL-2.0-only); the SPDX headers are kept.

## Not yet tested on hardware

Built and linked only. Interrupts are not used yet: polling runs from a 32 ms DevHlp timer that arms a context hook.

Polling goes to the first device whose descriptor is a Touch Pad (Digitizer page, usage 5); if there is none it polls the
first device found (e.g. a touch screen) so the report path can still be tested. Log buffer: 32 KB.

## 0.0.4: report decoding (still diagnostic)

The chosen device's report descriptor is parsed (core/hidparse.c) and its touch collection bound (core/touch.c). Each
touch report is logged raw, then decoded (`touch count N: #id@x,y`), and for a touch screen the translator
(core/tsmouse.c) logs the pointer events it WOULD send (`would send: move button1 DOWN x,y`). Nothing is injected into
MOUSE$ yet. Host tests: test/mock.c (I2C/HID), test/touchtest.c (the real Wacom descriptor), test/tstest.c (touch -> pointer).

## 0.0.5 - touchpad pointer injection (untested on hardware)

`DEVICE=C:\I2CTP.SYS /M` makes the driver feed the touchpad's relative mouse reports (HID report ID 1) to MOUSE.SYS through
its IDC entry (function 81h, the interface USBMOUSE.SYS uses). Without `/M` it only logs, as in 0.0.4. If MOUSE$ is not found,
or its IDC entry fails validation, the driver logs `MOUSE$ attach rc=..` and does not inject.
Touch-screen injection (absolute) is not implemented yet; the screen is still decode-and-log only.

## 0.0.6

Polls the touchpad and the touch screen (each on its own controller mapping). Pointer injection is now the default
(`/L` = log only, `/M` is accepted and ignored), since these machines have no other pointer. The touch screen is still
decode-and-log only (`scr` lines in the log).

## 0.0.7

Touch screen injection: one finger = pointer + button 1 (touch = press, drag, lift = release), via MOUSE.SYS function 60h
(absolute position). `/L` still disables all injection. The MouseDataAbsolute packet is built byte-packed (11 bytes) as
MOUSE.SYS is compiled with `-zp`; if the touch point lands in the wrong place add `/P2` (12-byte layout).
Untested on hardware.

## 0.0.8

The controller list now covers the Intel LPSS I2C controllers from the Linux `intel-lpss-pci` table: Sunrise Point (SPT-LP,
SPT-H), Kaby Lake-H, Comet Lake, Cannon Lake, Ice Lake, Lakefield, Tiger Lake, Alder Lake, Raptor Lake-S, Meteor Lake and
Arrow Lake-H. Only 8086:9D60..9D65 has been verified on hardware; the others are expected to work. The Atom-class parts
(Apollo/Gemini/Broxton, Jasper Lake, Elkhart Lake) and the newest generations are not included yet. The PCI bus is walked once.

## 0.0.9 - HP Victus 15 / ELAN0788 support (from Elbert Pol's ELANTP driver)

Elbert Pol (TeLLie) wrote a similar driver (ELANTP.SYS + ELANMOU.SYS v0.17) for an HP Victus 15-fa0000 (Alder Lake-P,
controller 8086:51E8 at 00:15.0, ELAN0788 touchpad 04F3:321A at I2C address 0x15, HID descriptor register 1) and shared its
logs and notes. Nothing was copied from his code; what his logs showed was added here:

- **`/BAR:xxxxxxxx`** - on that machine the firmware leaves BAR0 of the I2C controller at 0. The driver now assigns the given
  32-bit address (4 KB aligned, free in the memory map; `80800000` worked there) to any controller whose BAR0 is 0 or above
  4 GB, and adds 1000h for each further one. Without the switch it logs that BAR0 is unassigned.
- **LPSS reset release** now writes 7 (FUNC | IDMA, as Linux does) instead of 3. 3 was enough on Sunrise Point.
- **I2C timing.** The fast-mode (400 kHz) counts the firmware left are used if they look sane (each >= 8, sum 150..1000);
  otherwise the driver falls back to standard mode with counts 1000/1200 (about 45..98 kHz for a 100..216 MHz clock).
  `/S` forces the standard-mode timing.
- **`/GPIO:base:pad`** - read a touchpad report only while the interrupt pad's RX state is low (PADCFG DW0 bit 1), as ELANTP
  does; blind reads can return stale duplicate reports. `base` is the GPIO community address in hex, `pad` is decimal (the pad
  number within that community). PADCFG is found at PADBAR (community register 0Ch) + pad * 16. HP Victus 15: `/GPIO:FD6A0000:71`.
  Without the switch the driver reads blindly, as before.
- The ELAN descriptor (from his logs) is in the host tests: mouse mode report ID 1 (buttons, dX, dY) decodes with the existing decoder.

HP Victus 15 example: `DEVICE=C:\I2CTP.SYS /BAR:80800000 /GPIO:FD6A0000:71`. Do not load ELANTP/ELANMOU at the same time.
Not tested here (no such machine): the Victus path is verified only through the host tests and his logs; the Latitude 7390
path changed too (reset value, timing check) and needs a re-test.

## 0.0.10

Fix: the boot-time switch check in `strat.c` rejected the 0.0.9 switches ("Invalid parameter."). It now accepts `/S`, `/M` (old, ignored),
`/BAR:hex` and `/GPIO:hex:decimal`. The touchpad GPIO pad of `/GPIO:` no longer shares a variable with the touch-panel `/G:` switch
(they were the same variable by accident after the merge). Reported by Elbert Pol.
