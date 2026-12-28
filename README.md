# hardware/sprd/sc7727s-common

Android 9 (LineageOS 16.0) support for phones with the Spreadtrum SC7727S that run Linux 4.19. Everything here talks to standard kernel interfaces (DRM, ALSA, IIO, LEDs, nl80211). No closed files, no patches to AOSP.

**Status: complete enough for a first start.** The native half of Android 9 (everything but Java) was built from these trees with LineageOS's own build system and run in an emulator of the phone: init, storage, USB, firewall and traffic counters, SurfaceFlinger on Mesa, video layers, sound on speaker and headphones, recording, sensors, backlight and vibrator work there. **No Android has run on a phone yet.** Not tested before that: what the GPU draws, decoded video pictures, Wi-Fi and Bluetooth.

| Folder | Content |
|---|---|
| `bootimg/` | boot image rule, with the device tree table that S-Boot wants |
| `rootdir/` | `init.sc8830.rc`, USB rules, device permissions, module loading, boot log |
| `sepolicy/` | labels; the system stays permissive |
| `configs/`, `overlay/` | media and audio lists, network list without a modem |
| `mesa3d/` | Mesa 21.1.8 with Lima, a repository of its own (`android_external_mesa3d`) |
| `libdrm/`, `drm_hwcomposer/` | newer than Android 9's own, see their `SOURCE` files |
| `gralloc/` | `gralloc.sc8830`: buffers from ION, contiguous where the screen or the codec needs it |
| `audio/` | `audio.primary.sc8830` for the ALSA card |
| `lights/` | backlight |
| `sensors/` | `sensors.sc8830`: accelerometer and proximity through IIO |
| `macaddr/` | gives Wi-Fi the phone's own address |
| `wifi/` | settings for wpa_supplicant |
| `bpf/` | traffic counters for netd that Linux 4.19 accepts |
| `tests/` | `sc8830_haltest`: uses each part the way Android does, without Java |
| `omx/` | `libstagefrighthw`: H.264 decoder up to 720p, on Spreadtrum's closed library from the vendor tree |

Not there: calls, camera, GPS, FM radio, headset microphone and buttons, video encoding in hardware.

## Use

In the phone's tree: `include hardware/sprd/sc7727s-common/BoardConfigCommon.mk` and inherit `common.mk`. The phone's tree sets `TARGET_KERNEL_SOURCE`, `BOARD_SPRD_DTBS` (one device tree for each board id, in order) and the partition sizes.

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
