# i2c-hid - I2C-HID touchpad and touch screen driver for OS/2 / ArcaOS

`I2CTP.SYS` is a physical device driver (mixed 16/32-bit LX, built with Open Watcom 2.0) for Intel LPSS I2C
controllers (DesignWare; verified on Sunrise Point-LP 8086:9D60..9D65). It finds I2C-HID devices, polls them, and feeds pointer movement to
`MOUSE.SYS` through its IDC entry (the interface USBMOUSE.SYS uses).

Tested so far only on a Dell Latitude 7390 booted UEFI/non-CSM (Alps touchpad 044E:120A on I2C1 0x2C, Wacom touch screen
056A:4840 on I2C0 0x0A). Touchpad pointer, buttons and tap work. Touch screen injection (0.0.7) is untested.

- `core/`   portable C89: DesignWare I2C master, I2C-HID, HID report-descriptor parser, touch/mouse decoders, touch->pointer
- `driver/` the OS/2 driver (see `driver/README.md` for switches and the log)
- `test/`   host tests (`make -C test run`), using the real Alps and Wacom descriptors

Build (Linux cross build, Open Watcom 2.0 on PATH, `WATCOM` set): `make -C driver`

Switches on the `DEVICE=` line: `/L` log only, `/Q` quiet, `/C:xxxx` `/A:xx` `/R:xxxx` restrict the scan, `/P2` alternate
absolute-packet layout. The log is readable with `TYPE \DEV\I2CTP$` (also on COM1).

## Other hardware

Much of the code is hardware-independent (I2C-HID protocol, HID parsing, mouse and touch decoding, the `MOUSE$` injection,
the log). What differs per machine:

1. **The I2C controller.** Intel LPSS I2C controllers from Sunrise Point to Arrow Lake are in the table (from the Linux `intel-lpss-pci` list), but only Sunrise Point-LP (8086:9D60..9D65) has been verified on hardware. Atom-class Intel parts (Apollo/Gemini Lake, Jasper/Elkhart Lake), the newest generations, AMD and other designs are not handled yet. Newer Intel generations, AMD and
   other designs need small adapters (PCI IDs, power/reset handling).
2. **Where the device lives.** Controller and address can vary, even with a BIOS setting. The driver scans for I2C-HID
   devices, and the log shows what it found.
3. **Device quirks.** Some pads need extra initialisation or only give proper reports in precision-touchpad mode.
4. **Interrupts.** The driver currently polls (about every 32 ms); using the real interrupt needs the GPIO pin from the ACPI tables.

### Help wanted: logs from other machines

If you have an ArcaOS/OS/2 machine with an I2C touchpad or touch screen, please try the driver with `/L` (log only) first,
then send the log (`TYPE \DEV\I2CTP$ > I2CTP.LOG`) in an issue, together with the machine model and, if you can, its ACPI
DSDT. Even a failing log tells us what the controller and device do. A new machine is usually one test build and one log.

Licence: GPL-2.0-only (parts of the OS/2 plumbing derive from the iwlwifi OS/2 driver).
