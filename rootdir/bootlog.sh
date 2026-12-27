#!/system/bin/sh
#
# Copyright (C) 2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# Keeps the logs of the last four starts, 4 MB each at most.  They can hold
# names of networks and accounts: look through them before passing them on.
D=/data/bootlog
rm -rf $D/3
for n in 2 1 0; do [ -d $D/$n ] && mv $D/$n $D/$((n + 1)); done
mkdir -p $D/0
cd $D/0
cat /sys/fs/pstore/console-ramoops* > last-kernel.txt 2>/dev/null
/system/bin/logcat -b all -f $D/0/logcat.txt -r 1024 -n 3 &
i=0
while [ $i -lt 30 ]; do
	dmesg > kernel.txt
	getprop | grep -vE 'serialno|mac|imei' > properties.txt
	ps -A > processes.txt
	i=$((i + 1))
	sleep 10
done
wait
