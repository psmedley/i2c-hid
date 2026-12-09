# i2c-hid - I2C-HID touchpad and touch screen driver for OS/2 / ArcaOS

`I2CTP.SYS` is a physical device driver (mixed 16/32-bit LX, built with Open Watcom 2.0) for Intel Sunrise Point-LP
LPSS I2C controllers (8086:9D60..9D65, DesignWare). It finds I2C-HID devices, polls them, and feeds pointer movement to
`MOUSE.SYS` through its IDC entry (the interface USBMOUSE.SYS uses).

Tested so far only on a Dell Latitude 7390 booted UEFI/non-CSM (Alps touchpad 044E:120A on I2C1 0x2C, Wacom touch screen
056A:4840 on I2C0 0x0A). Touchpad pointer, buttons and tap work. Touch screen injection (0.0.7) is untested.

- `core/`   portable C89: DesignWare I2C master, I2C-HID, HID report-descriptor parser, touch/mouse decoders, touch->pointer
- `driver/` the OS/2 driver (see `driver/README.md` for switches and the log)
- `test/`   host tests (`make -C test run`), using the real Alps and Wacom descriptors

Build (Linux cross build, Open Watcom 2.0 on PATH, `WATCOM` set): `make -C driver`

Switches on the `DEVICE=` line: `/L` log only, `/Q` quiet, `/C:xxxx` `/A:xx` `/R:xxxx` restrict the scan, `/P2` alternate
absolute-packet layout. The log is readable with `TYPE \DEV\I2CTP$` (also on COM1).

Licence: GPL-2.0-only (parts of the OS/2 plumbing derive from the iwlwifi OS/2 driver).
