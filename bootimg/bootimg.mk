#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# Boot and recovery image as S-Boot of these phones wants them:
#  - the device trees of all board variants in a table of Spreadtrum's own
#  - a ramdisk that is not too small, or the boot loader freezes
#  - SEANDROIDENFORCE at the end
# mkbootimg and its arguments are the usual ones.

SC7727S_BOOTIMG := hardware/sprd/sc7727s-common/bootimg
SC7727S_RAMDISK := $(call intermediates-dir-for,PACKAGING,sc7727s_bootimg)/ramdisk.img
SC7727S_RAMDISK_RECOVERY := $(call intermediates-dir-for,PACKAGING,sc7727s_bootimg)/ramdisk-recovery.img

$(INSTALLED_DTIMAGE_TARGET): $(SC7727S_BOOTIMG)/mkdt.py $(INSTALLED_KERNEL_TARGET)
	$(call pretty,"Target device tree image: $@")
	$(hide) python $< $@ $(foreach d,$(BOARD_SPRD_DTBS),$(KERNEL_OUT)/arch/arm/boot/dts/$(d))

$(SC7727S_RAMDISK): $(SC7727S_BOOTIMG)/pad.py $(INSTALLED_RAMDISK_TARGET)
	$(hide) mkdir -p $(dir $@)
	$(hide) python $^ $@

$(SC7727S_RAMDISK_RECOVERY): $(SC7727S_BOOTIMG)/pad.py $(recovery_ramdisk)
	$(hide) mkdir -p $(dir $@)
	$(hide) python $^ $@

$(INSTALLED_BOOTIMAGE_TARGET): $(MKBOOTIMG) $(INTERNAL_BOOTIMAGE_FILES) $(INSTALLED_DTIMAGE_TARGET) $(SC7727S_RAMDISK)
	$(call pretty,"Target boot image: $@")
	$(hide) $(MKBOOTIMG) $(subst --ramdisk $(INSTALLED_RAMDISK_TARGET),--ramdisk $(SC7727S_RAMDISK),$(INTERNAL_BOOTIMAGE_ARGS)) $(INTERNAL_MKBOOTIMG_VERSION_ARGS) $(BOARD_MKBOOTIMG_ARGS) --output $@
	$(hide) echo -n "SEANDROIDENFORCE" >> $@
	$(hide) $(call assert-max-image-size,$@,$(BOARD_BOOTIMAGE_PARTITION_SIZE))

# Only the zip tool needs this one.  It is not flashed, see recovery.fstab.
$(INSTALLED_RECOVERYIMAGE_TARGET): $(MKBOOTIMG) $(recovery_kernel) $(INSTALLED_DTIMAGE_TARGET) $(SC7727S_RAMDISK_RECOVERY)
	$(call pretty,"Target recovery image: $@")
	$(hide) $(MKBOOTIMG) $(subst --ramdisk $(recovery_ramdisk),--ramdisk $(SC7727S_RAMDISK_RECOVERY),$(INTERNAL_RECOVERYIMAGE_ARGS)) $(INTERNAL_MKBOOTIMG_VERSION_ARGS) $(BOARD_MKBOOTIMG_ARGS) --output $@ --id > $(RECOVERYIMAGE_ID_FILE)
	$(hide) echo -n "SEANDROIDENFORCE" >> $@
	$(hide) $(call assert-max-image-size,$@,$(BOARD_RECOVERYIMAGE_PARTITION_SIZE))
