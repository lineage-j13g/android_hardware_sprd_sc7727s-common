#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Board settings for every phone with a Spreadtrum SC7727S on Linux 4.19.
# Sizes, screen and the kernel's name belong to the phone's own tree.

SC7727S_COMMON := hardware/sprd/sc7727s-common

# Two Cortex-A7
TARGET_ARCH := arm
TARGET_ARCH_VARIANT := armv7-a-neon
TARGET_CPU_VARIANT := cortex-a7
TARGET_CPU_ABI := armeabi-v7a
TARGET_CPU_ABI2 := armeabi

# "sc8830" is what the boot loader and Samsung call the whole family
TARGET_BOARD_PLATFORM := sc8830
TARGET_NO_BOOTLOADER := true
TARGET_NO_RADIOIMAGE := true

# The binder driver of 4.19 has only the 64 bit interface
TARGET_USES_64_BIT_BINDER := true

# Kernel, built with Android's GCC 4.9.  The prefix picks the linker ld.bfd;
# with arm-linux-androideabi- it would be gold, which cannot link this kernel.
TARGET_KERNEL_CONFIG := sprd_sc7727s_defconfig
TARGET_KERNEL_ADDITIONAL_CONFIG := sprd_android.config
TARGET_KERNEL_CROSS_COMPILE_PREFIX := arm-linux-androidkernel-
BOARD_KERNEL_IMAGE_NAME := zImage

# Boot image.  S-Boot ignores the command line in it; the one that counts is
# in sprd_android.config.  Device trees are a separate part, see bootimg/.
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 2048
BOARD_RAMDISK_OFFSET := 0x01000000
BOARD_MKBOOTIMG_ARGS := --kernel_offset 0x00008000 --ramdisk_offset $(BOARD_RAMDISK_OFFSET) --tags_offset 0x00000100
BOARD_KERNEL_SEPARATED_DT := true
BOARD_CUSTOM_BOOTIMG := true
BOARD_CUSTOM_BOOTIMG_MK := $(SC7727S_COMMON)/bootimg/bootimg.mk

# Graphics: Mesa with Lima for the Mali-400.  The screen is another device,
# reached by the composer alone.
BOARD_GPU_DRIVERS := lima
USE_OPENGL_RENDERER := true
TARGET_USES_HWC2 := true

# File systems
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_FLASH_BLOCK_SIZE := 131072

# HALs
DEVICE_MANIFEST_FILE += $(SC7727S_COMMON)/manifest.xml

# Wi-Fi.  BOARD_WLAN_DEVICE stays unset: its values stand for vendor drivers,
# and this one is the kernel's own.
WPA_SUPPLICANT_VERSION := VER_0_8_X
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_HOSTAPD_DRIVER := NL80211

# Bluetooth
BOARD_HAVE_BLUETOOTH := true

# Sound settings in XML
USE_XML_AUDIO_POLICY_CONF := 1

# 512 MB phones: a smaller allocator, and apps compiled during the build
MALLOC_SVELTE := true
WITH_DEXPREOPT := true
WITH_DEXPREOPT_BOOT_IMG_AND_SYSTEM_SERVER_ONLY := false

# Labels only; the system stays permissive (kernel command line)
BOARD_SEPOLICY_DIRS += $(SC7727S_COMMON)/sepolicy
