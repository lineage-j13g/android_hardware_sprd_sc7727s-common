# USB to a computer

The rules are in `rootdir/init.sc8830.usb.rc`. Android's Java part sets `sys.usb.config`, the rules put the matching functions together in configfs, and the kernel reports the cable through `/sys/class/android_usb/android0`.

| Function | Who does it |
|---|---|
| adb | `adbd` through FunctionFS, `/dev/usb-ffs/adb` |
| MTP, PTP | Android's MtpServer through FunctionFS, `/dev/usb-ffs/mtp` and `ptp` |
| tethering | the kernel's `rndis.gs4`, network `usb0` |
| accessory | the kernel's `accessory.gs2` |

The stock rules (`init.usb.configfs.rc`) want a function `mtp.gs0`, which only Google's old kernels have. So ours are for `sys.usb.configfs` = 2.

`sys.usb.ffs.aio_compat` makes adbd and MtpServer send one blocking transfer after the other instead of queueing several. It is slower, but it is the way TWRP works on this phone, where the connection has always been reliable; with the queued way the computer reset the phone again and again on 2026-12-30. The kernel's USB settings changed at the same time, so it is not known yet which of the two was needed.

## What Windows needs

Windows asks each new device for the string 0xEE and then for a "compatible ID" of each function. It takes its MTP driver only by that ID, and its RNDIS driver by the ID or by the class e0/01/03. Until 2026-12-29 the phone did not answer this question. `os_desc/` in configfs switches the answer on; the IDs of MTP and PTP come from MtpServer, the one of tethering is in the rules.

Windows remembers the answer for each vendor, product and `bcdDevice`. That is why the last one is set to 0x0900: a computer that already knew the phone asks again. Change it when the answer changes.

## Test

`sc8830_haltest usb` goes through all modes and checks state and messages. `sc8830_haltest usb own` also transfers files over MTP and asks for the IDs. It needs a kernel with `CONFIG_USB_DUMMY_HCD` and no Java part: the emulator is then both phone and computer.

| Emulator, 2026-12-29 | |
|---|---|
| all seven modes, with and without adb | switched in 20 to 280 ms, connected and configured reported |
| MTP: files of 0 to 9000001 bytes, both ways | the same |
| IDs | MTP, PTP and RNDIS given |

Not covered: the phone's own USB controller (dwc2), Windows itself, and Android's Java part.
