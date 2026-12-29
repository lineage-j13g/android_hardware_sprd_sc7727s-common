# hardware/sprd/sc7727s-common

Android 9 (LineageOS 16.0) support for phones with the Spreadtrum SC7727S that run Linux 4.19. Everything here talks to standard kernel interfaces (DRM, ALSA, IIO, LEDs, nl80211). No closed files, no patches to AOSP.

**Status: starts on the phone.** The first build reached the setup wizard on a SM-J100H, with picture and sound. What failed there (crashing apps, Wi-Fi, storage) is fixed since, but not tried on the phone again.

Seen working on the phone with complete Android 9 (2026-12-29): Wi-Fi, Bluetooth, both kinds of storage, photos, video recording and playback, voice recorder, flashlight, sensors, Home key, sleep. New and only tried in the emulator: H.264 decoder and encoder on the codec chip (off until the phone has shown that they are right), file transfer and tethering over USB with Windows, the IOMMU for codec and cameras. Not right yet: the sound of touches, some upright videos in the browser. Not known: GPS, the headset socket, hotspot.

The native half of Android 9 (everything but Java) also runs in an emulator of the phone, where the rest was tried.

| Folder | Content |
|---|---|
| `bootimg/` | boot image rule, with the device tree table that S-Boot wants |
| `rootdir/` | `init.sc8830.rc`, USB rules, device permissions, module loading, boot log |
| `sepolicy/` | labels; the system stays permissive |
| `configs/`, `overlay/` | media and audio lists, network list without a modem |
| `mesa3d/` | Mesa 21.1.8 with Lima, a repository of its own (`android_external_mesa3d`) |
| `libdrm/`, `drm_hwcomposer/` | newer than Android 9's own, see their `SOURCE` files |
| `gralloc/` | `gralloc.sc8830`: buffers from ION, contiguous where the screen or the codec needs it |
| `audio/` | `audio.primary.sc8830` for the ALSA card; `persist.vendor.audio.mic_gain` says how much louder it makes the microphone, in dB (18) |
| `camera/` | `camera.sc8830`: camera HAL 3 on V4L2; the CPU converts, scales and makes the JPEGs. Autofocus is the sensor's own, the lamp the LED `torch`. `sensors/`: what the camera sensors are set up with, as text and C |
| `gps/` | `hal/`: `gps.sc8830`, talks to Broadcom's closed daemon `gpsd`; `agps/`: lets `gpsd` talk to a modem; `compat/`: what `gpsd` misses in Android 9 |
| `lights/` | backlight |
| `sensors/` | `sensors.sc8830`: accelerometer and proximity through IIO |
| `macaddr/` | gives Wi-Fi the phone's own address |
| `wifi/` | settings for wpa_supplicant |
| `bpf/` | traffic counters for netd that Linux 4.19 accepts |
| `tests/` | `sc8830_haltest`: uses each part the way Android does, without Java; `avc/`, `gps/`, `camera/`: tests for a PC |
| `omx/` | `libstagefrighthw`: H.264 decoder and encoder up to 720p, programs the codec chip itself |
| `docs/` | how the codec chip, `gpsd` and the camera sensors work, which closed files are gone and which are left |

Not there: calls, FM radio. The cameras have no exposure settings and no continuous autofocus, and preview and video end at 640x480. The "flash" is the lamp at its steady 100 mA, which reaches less far than the short bright pulse of the stock software.

## Use

In the phone's tree: `include hardware/sprd/sc7727s-common/BoardConfigCommon.mk` and inherit `common.mk`. The phone's tree sets `TARGET_KERNEL_SOURCE`, `BOARD_SPRD_DTBS` (one device tree for each board id, in order) and the partition sizes. It also describes the cameras (`ro.vendor.camera.<input>`, see `camera/config.h`) and brings `gps.xml`. `TARGET_SR541_SETTINGS` names the settings of an SR541 camera sensor; without it that sensor's file is not made.

`export SC7727S_BOOTLOG=true` before the build keeps the logs of the last four starts in `/data/bootlog`.

## Rules

* The platform name is `sc8830` (`TARGET_BOARD_PLATFORM`, module and init file names).
* Code for a single phone model belongs in its device tree, not here.
* Closed files belong in the vendor tree.
* Imported code keeps its licence and gets a `SOURCE` file: origin, commit, our changes.
* Android 9's own `libdrm`, `drm_hwcomposer` and `mesa3d` must be removed in the local manifest; `j13g.xml` in the phone's tree does that.
* The kernel offers Android its shared storage as `esdfs`; `ro.sys.sdcardfs=false` tells Android so.
* There is no vendor Wi-Fi HAL: without one in `manifest.xml`, Android talks to `wificond` and wpa_supplicant directly.
* **Do not sync the old `android_hardware_sprd` next to this repository.** Its modules have the same names.

The plan is in `android_device_samsung_j13g`, branch `lineage-16.0-4.19-plan`.

Licence of our own code: Apache 2.0, see `LICENSE`.
