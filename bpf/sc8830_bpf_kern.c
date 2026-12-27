/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * netd's traffic counters for Linux 4.19.
 *
 * Android 9's own program hands the kernel whatever number it found in a map.
 * Kernels since 4.15 load a program for a cgroup only if its answer can be
 * nothing but 0 or 1.  The counting itself stays Android's.
 */
#include <linux/bpf.h>

#include "bpf_kern.h"

ELF_SEC(BPF_CGROUP_INGRESS_PROG_NAME)
int sc8830_cgroup_ingress(struct __sk_buff* skb) {
    return bpf_traffic_account(skb, BPF_INGRESS) ? 1 : 0;
}

ELF_SEC(BPF_CGROUP_EGRESS_PROG_NAME)
int sc8830_cgroup_egress(struct __sk_buff* skb) {
    return bpf_traffic_account(skb, BPF_EGRESS) ? 1 : 0;
}

ELF_SEC(XT_BPF_EGRESS_PROG_NAME)
int sc8830_xt_egress(struct __sk_buff* skb) {
    uint32_t key = skb->ifindex;
    bpf_update_stats(skb, IFACE_STATS_MAP, BPF_EGRESS, &key);
    return BPF_PASS;
}

ELF_SEC(XT_BPF_INGRESS_PROG_NAME)
int sc8830_xt_ingress(struct __sk_buff* skb) {
    uint32_t key = skb->ifindex;
    bpf_update_stats(skb, IFACE_STATS_MAP, BPF_INGRESS, &key);
    return BPF_PASS;
}
