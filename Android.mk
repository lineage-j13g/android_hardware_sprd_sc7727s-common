# SPDX-License-Identifier: Apache-2.0

LOCAL_PATH := $(call my-dir)

# These modules are only for this platform. Folders in alphabetical order.
ifeq ($(TARGET_BOARD_PLATFORM),sc8830)
include $(call first-makefiles-under,$(LOCAL_PATH))
endif
