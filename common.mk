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

# Sound.  Silent until audio.primary.sc8830 exists: audio.primary.default of
# the product base takes everything and plays nothing.
PRODUCT_PACKAGES += \
    android.hardware.audio@2.0-service \
    android.hardware.audio@4.0-impl \
    android.hardware.audio.effect@4.0-impl \
    audio.r_submix.default

PRODUCT_COPY_FILES += \
    frameworks/av/services/audiopolicy/config/audio_policy_configuration_generic.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/primary_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml

# Media: Google's software codecs for now
PRODUCT_PACKAGES += \
    android.hardware.media.omx@1.0-service

PRODUCT_COPY_FILES += \
    $(SC7727S_COMMON)/configs/media_codecs.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_audio.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_audio.xml \
    frameworks/av/media/libstagefright/data/media_codecs_google_video_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_google_video_le.xml

# Mali-400: OpenGL ES 2.0
PRODUCT_PROPERTY_OVERRIDES += \
    ro.opengles.version=131072

# USB accessories.  Features that need a HAL come together with the HAL.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml
