# hardware/sprd/sc7727s-common

Android 9 (LineageOS 16.0) support for phones with the Spreadtrum SC7727S that run Linux 4.19. Everything here talks to standard kernel interfaces (DRM, ALSA, IIO, LEDs, nl80211). No closed files, no patches to AOSP.

**Status: just started. There is no code to build yet.** The parts below are planned.

| Folder | Content |
|---|---|
| `bootimg/` | boot image rule |
| `rootdir/` | `init.sc8830.rc`, USB rules, device permissions |
| `audio/` | `audio.primary.sc8830` for the ALSA card |
| `lights/` | backlight |
| `sensors/` | `sensors.sc8830`, accelerometer and proximity through IIO |
| `macaddr/` | sets the phone's own Wi-Fi and Bluetooth addresses |
| `omx/` | wrapper for the hardware video codec |
| `gbm_gralloc/` | graphics buffers |
| `sepolicy/` | labels and rules for our own services |
| `tests/` | checks for the phone |

## Rules

* The platform name is `sc8830` (`TARGET_BOARD_PLATFORM`, module and init file names).
* Code for a single phone model belongs in its device tree, not here.
* Closed files belong in the vendor tree.
* Imported code keeps its licence and gets a `SOURCE` file: origin, commit, our changes.
* **Do not sync the old `android_hardware_sprd` next to this repository.** Its modules have the same names.

The plan is in `android_device_samsung_j13g`, branch `lineage-16.0-4.19-plan`.

Licence of our own code: Apache 2.0, see `LICENSE`.
