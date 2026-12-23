#!/usr/bin/env bash
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
k=$1
eth="$k/drivers/net/ethernet/mediatek"
mkdir -p "$eth/r3g_check" "$eth/mtk_hnat"
cp "$src"/{adapter.c,wired.c,cases.h,port.h} "$eth/r3g_check/"
echo 'obj-m := adapter.o' > "$eth/r3g_check/Makefile"
cp "$src/../vendor/"* "$eth/mtk_hnat/"
cp "$src"/{port.h,rx_policy.h,r3g_watch.c,lifecycle.h,r3g_lifecycle.c,r3g_bind.c,r3g_bind.h,r3g_v1.h} "$eth/mtk_hnat/"
printf '\nmtkhnat-objs += r3g_bind.o\nobj-m += r3g_watch.o r3g_lifecycle.o\n' >> "$eth/mtk_hnat/Makefile"
for flag in SOC_MT7621 NET_MEDIATEK_SOC SKB_EXTENSIONS NET_DSA NET_DSA_MT7530 NET_DSA_TAG_MTK; do
    grep -Fx "CONFIG_$flag=y" "$k/.config"
done
grep -Eq '^CONFIG_NF_CONNTRACK=[ym]$' "$k/.config"
grep -Eq '^CONFIG_NF_FLOW_TABLE=[ym]$' "$k/.config"
