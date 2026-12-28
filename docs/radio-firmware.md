# Wi-Fi and Bluetooth firmware

The Wi-Fi and Bluetooth chip (BCM43430A1, also sold as CYW43438) has processors of its own. The Linux drivers, `brcmfmac` and `hci_bcm`, are open and only hand it its programs.

## Wi-Fi: from linux-firmware

| | Samsung's | linux-firmware's |
|---|---|---|
| Version | 7.10.67.1, September 2015 | 7.45.98.118, March 2021 |
| Licence | none given | Cypress: may be passed on for use with their chips. **Not open source** |
| Protected management frames, WPA3 (`mfp`, `sae`) | no | yes |
| Two channels at once (`mchan`), search for known networks without the main processor (`pno`) | yes | no. Android does not use the second here (`config_wifi_background_scan_support` is off) |

The second one is used now. The settings of the board (`brcmfmac43430-sdio.txt`: crystal, antenna, power limits) are still Samsung's: they belong to the phone, not to the firmware.

On the phone it was seen loading, finding networks and opening a hotspot, under Alpine Linux with the same kernel. **Joining a network with it has not been tried yet.** So Samsung's file is still there, and one setting brings it back:

```
adb root
adb shell setprop persist.vendor.wifi.stock_fw 1     # 0: linux-firmware's again
adb reboot
adb shell "dmesg | grep brcmfmac"                    # names the version that runs
```

Once joining works on the phone, the old file and the setting can go.

## Bluetooth: still Samsung's

`BCM43430A1.hcd` holds corrections for the Bluetooth program in the chip's ROM, and timing for the crystal of the board. The files that may be passed on (Raspberry Pi) name a crystal of 37.4 MHz; this board has 26 MHz. With the wrong one the radio would be off its frequencies.

linux-firmware has no file for this chip.

## Why not write our own

* The program drives a radio: calibration, transmit power, timing in microseconds. None of that is documented, and part of it is in a second processor with microcode of its own that is not documented either.
* The largest open project for these chips, nexmon, adds functions to Broadcom's firmware. It does not replace it.
* A mistake there can transmit on wrong frequencies or with too much power, which an emulator cannot show.
