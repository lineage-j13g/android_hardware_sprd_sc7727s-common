#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# What every SC7727S phone on Linux 4.19 gets.
# PRODUCT_SHIPPING_API_LEVEL stays unset on purpose.  With an old level,
# Android 9 would not count network traffic with eBPF, and this kernel has
# nothing else for it.

SC7727S_COMMON := hardware/sprd/sc7727s-common

# 512 MB of memory
$(call inherit-product, $(SRC_TARGET_DIR)/product/go_defaults_512.mk)
$(call inherit-product, frameworks/native/build/phone-hdpi-512-dalvik-heap.mk)

DEVICE_PACKAGE_OVERLAYS += $(SC7727S_COMMON)/overlay

# init.  These have to be in the ramdisk: they are read before /system is there.
PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/rootdir/init.sc8830.rc:root/init.sc8830.rc \
    $(SC7727S_COMMON)/rootdir/init.sc8830.usb.rc:root/init.sc8830.usb.rc \
    $(SC7727S_COMMON)/rootdir/ueventd.sc8830.rc:root/ueventd.sc8830.rc

# Without a screen, the log is all there is.  "export SC7727S_BOOTLOG=true"
# keeps the logs of the last starts in /data/bootlog, for ADB or TWRP.
ifeq ($(SC7727S_BOOTLOG),true)
PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/rootdir/bootlog.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/bootlog.rc \
    $(SC7727S_COMMON)/rootdir/bootlog.sh:$(TARGET_COPY_OUT_VENDOR)/bin/bootlog.sh
endif

# Keymaster in software; Gatekeeper falls back to software by itself
PRODUCT_PACKAGES += \
    android.hardware.keymaster@4.0-service

# Vibrator: the stock module uses the LED "vibrator" of the kernel
PRODUCT_PACKAGES += \
    android.hardware.vibrator@1.0-impl \
    android.hardware.vibrator@1.0-service

# Sound.  The phone's tree brings mixer_paths.xml.
PRODUCT_PACKAGES += \
    android.hardware.audio@2.0-service \
    android.hardware.audio@4.0-impl \
    android.hardware.audio.effect@4.0-impl \
    audio.primary.sc8830 \
    audio.r_submix.default

# Android's default is 3 seconds.  Each time, the amplifier goes off and on again.
PRODUCT_PROPERTY_OVERRIDES += \
    ro.audio.flinger_standbytime_ms=15000

PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/configs/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/a2dp_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/a2dp_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml

# Media: H.264 on the phone's codec, everything else with Google's software
PRODUCT_PACKAGES += \
    android.hardware.media.omx@1.0-service \
    libstagefrighthw

PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/configs/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video_le.xml

# Drivers that are modules, except for the GPU's
PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/rootdir/hwmodules.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hwmodules.rc \
    $(SC7727S_COMMON)/rootdir/hwmodules.sh:$(TARGET_COPY_OUT_VENDOR)/bin/hwmodules.sh

# Wi-Fi and hotspot, through nl80211 only
PRODUCT_PACKAGES += \
    hostapd \
    macaddr.sc8830 \
    wificond \
    wpa_supplicant

PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml

PRODUCT_PROPERTY_OVERRIDES += \
    wifi.interface=wlan0

# Traffic counters, see bpf/
PRODUCT_PACKAGES += \
    sc8830_bpf_kern.o

# Bluetooth: the kernel's hci0, nothing of ours
PRODUCT_PACKAGES += \
    android.hardware.bluetooth@1.0-service.btlinux

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# Backlight
PRODUCT_PACKAGES += \
    android.hardware.light@2.0-service.sc8830

# Sensors through IIO.  Which ones a phone has is in its own tree.
PRODUCT_PACKAGES += \
    android.hardware.sensors@1.0-impl \
    android.hardware.sensors@1.0-service \
    sensors.sc8830

# Cameras.  The phone's tree says what is on which input, see camera/config.h.
# What the sensors are set up with is made in camera/sensors.
PRODUCT_PACKAGES += \
    android.hardware.camera.provider@2.4-impl \
    android.hardware.camera.provider@2.4-service \
    camera.sc8830 \
    sr200pc20.fw \
    sr541.fw

# GPS.  Broadcom's closed daemon comes from the phone's vendor tree, gps.xml from
# the phone's own; the rest is in gps/.
PRODUCT_PACKAGES += \
    android.hardware.gnss@1.0-impl \
    android.hardware.gnss@1.0-service \
    gps.sc8830 \
    libsprd_agps_agent \
    libstlport

PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/gps/gps.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/gps.rc

# Graphics: buffers from ION, drawn by Mesa (Lima), shown by the DRM composer
PRODUCT_PACKAGES += \
    android.hardware.graphics.allocator@2.0-impl \
    android.hardware.graphics.allocator@2.0-service \
    android.hardware.graphics.composer@2.1-impl \
    android.hardware.graphics.composer@2.1-service \
    android.hardware.graphics.mapper@2.0-impl \
    gallium_dri \
    gralloc.sc8830 \
    hwcomposer.drm \
    libGLES_mesa

# The Mali-400 does OpenGL ES 2.0 and no more
PRODUCT_PROPERTY_OVERRIDES += \
    ro.hardware.egl=mesa \
    ro.hardware.hwcomposer=drm \
    ro.opengles.version=131072 \
    vendor.hwc.drm.device=/dev/dri/card0

# USB accessories.  Features that need a HAL come together with the HAL.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml

# Shared storage: the kernel has sdcardfs in the variant that is called esdfs
PRODUCT_PROPERTY_OVERRIDES += \
    ro.sys.sdcardfs=false
