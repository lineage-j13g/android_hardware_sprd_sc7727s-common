#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#

# What the kernel's sr541 driver loads for the two camera sensors, made out of
# text by mkfw.py.

LOCAL_PATH := $(call my-dir)

SC8830_MKFW := $(LOCAL_PATH)/mkfw.py

include $(CLEAR_VARS)
LOCAL_MODULE := sr200pc20.fw
LOCAL_MODULE_CLASS := ETC
LOCAL_MODULE_PATH := $(TARGET_OUT_VENDOR)/firmware
include $(BUILD_SYSTEM)/base_rules.mk

$(LOCAL_BUILT_MODULE): $(LOCAL_PATH)/sr200pc20.txt $(SC8830_MKFW)
	@echo "Camera sensor: $@"
	@mkdir -p $(dir $@)
	$(hide) python3 $(SC8830_MKFW) $< $@

# Samsung's settings for this one are in the vendor tree, which says where:
# TARGET_SR541_SETTINGS.  The program for its processor is here.
ifneq ($(TARGET_SR541_SETTINGS),)
include $(CLEAR_VARS)
LOCAL_MODULE := sr541.fw
LOCAL_MODULE_CLASS := ETC
LOCAL_MODULE_PATH := $(TARGET_OUT_VENDOR)/firmware
include $(BUILD_SYSTEM)/base_rules.mk

$(LOCAL_BUILT_MODULE): PRIVATE_PROGRAM := $(LOCAL_PATH)/sr541_patch.hex
$(LOCAL_BUILT_MODULE): $(TARGET_SR541_SETTINGS) $(LOCAL_PATH)/sr541_patch.hex $(SC8830_MKFW)
	@echo "Camera sensor: $@"
	@mkdir -p $(dir $@)
	$(hide) python3 $(SC8830_MKFW) $< $(PRIVATE_PROGRAM) $@
endif
