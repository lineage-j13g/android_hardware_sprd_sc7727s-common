# hardware/sprd/sc7727s-common

Android 9 (LineageOS 16.0) support for phones with the Spreadtrum SC7727S that run Linux 4.19. Everything here talks to standard kernel interfaces (DRM, ALSA, IIO, LEDs, nl80211). No closed files, no patches to AOSP.

**Status: first build.** Enough for Android to start and answer ADB. There is no picture, sound or network yet, and nothing here has run on a phone.

| Folder | Content | |
|---|---|---|
| `bootimg/` | boot image rule | done |
| `rootdir/` | `init.sc8830.rc`, USB rules, device permissions, boot log | done |
| `sepolicy/` | labels | started |
| `configs/`, `overlay/` | media list, network list without a modem | started |
| `mesa3d/`, `libdrm/`, `gbm_gralloc/`, `drm_hwcomposer/` | graphics | next |
| `audio/` | `audio.primary.sc8830` for the ALSA card | planned |
| `lights/` | backlight | planned |
| `sensors/` | `sensors.sc8830`, accelerometer and proximity through IIO | planned |
| `macaddr/` | sets the phone's own Wi-Fi and Bluetooth addresses | planned |
| `omx/` | wrapper for the hardware video codec | planned |
| `tests/` | checks for the phone | planned |

## Use

In the phone's tree: `include hardware/sprd/sc7727s-common/BoardConfigCommon.mk` and inherit `common.mk`. The phone's tree sets `TARGET_KERNEL_SOURCE`, `BOARD_SPRD_DTBS` (one device tree for each board id, in order) and the partition sizes.

`export SC7727S_BOOTLOG=true` before the build keeps the logs of the last four starts in `/data/bootlog`.

## Rules

* The platform name is `sc8830` (`TARGET_BOARD_PLATFORM`, module and init file names).
* Code for a single phone model belongs in its device tree, not here.
* Closed files belong in the vendor tree.
* Imported code keeps its licence and gets a `SOURCE` file: origin, commit, our changes.
* **Do not sync the old `android_hardware_sprd` next to this repository.** Its modules have the same names.

The plan is in `android_device_samsung_j13g`, branch `lineage-16.0-4.19-plan`.

Licence of our own code: Apache 2.0, see `LICENSE`.
