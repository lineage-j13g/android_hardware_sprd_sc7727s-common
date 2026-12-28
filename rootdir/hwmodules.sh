#!/vendor/bin/sh
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# Loads the drivers that are modules.  The order matters, and some have to
# wait for the hardware, so init's insmod is not enough.
M=/vendor/lib/modules
load() { m=$1; shift; insmod $M/$m.ko "$@" 2>/dev/null || log -p e -t hwmodules "$m did not load"; }

# Sound
load snd-soc-sprd-scx30g
load snd-soc-sc2723
load snd-soc-simple-card-utils
load snd-soc-simple-card

# Video codec
load sprd-vsp

# Bluetooth
load ecdh_generic
load bluetooth
load btbcm
load hci_uart

# Wi-Fi.  Its power switch comes last, so that a memory card has had the time
# to become mmcblk1, which the name of its partitions depends on.
#
# "setprop persist.vendor.wifi.stock_fw 1" and a restart: the phone maker's
# firmware for the chip instead of the one from linux-firmware.
i=0
while [ "$(getprop ro.persistent_properties.ready)" != true ] && [ $i -lt 10 ]; do sleep 1; i=$((i + 1)); done
stock=
if [ "$(getprop persist.vendor.wifi.stock_fw)" = 1 ]; then
	stock=alternative_fw_path=brcm/stock/
	log -p i -t hwmodules "Wi-Fi with the phone maker's firmware"
fi
load brcmutil
load brcmfmac $stock
i=0
while [ ! -e /sys/block/mmcblk1 ] && [ $i -lt 3 ]; do sleep 1; i=$((i + 1)); done
load pwrseq_simple
i=0
while [ ! -e /sys/class/net/wlan0 ] && [ $i -lt 15 ]; do sleep 1; i=$((i + 1)); done
if [ -e /sys/class/net/wlan0 ]; then
	/vendor/bin/macaddr.sc8830 wlan0
else
	# a half started driver would crash the kernel when the phone sleeps
	log -p e -t hwmodules "no wlan0, unloading the Wi-Fi driver"
	rmmod brcmfmac
fi
setprop vendor.hwmodules.ready 1
