#!/bin/bash
set -euo pipefail
logs="$GITHUB_WORKSPACE/build-logs"
jobs=$(nproc)
# LEDE prepare builds the toolchain and patched target kernel. World reuses both.
make -j"$jobs" V=s prepare
cp build_dir/target-mipsel_*/linux-ramips_mt7621/linux-6.18*/.config "$logs/kernel.config"
for option in SWCONFIG=y NET_MT7621_VENDOR=y NET_MEDIATEK_DBG=y NET_MEDIATEK_HNAT=m; do
    grep -Fx "CONFIG_$option" "$logs/kernel.config"
done
for option in NET_MEDIATEK_SOC NET_DSA; do
    grep -Fx "# CONFIG_$option is not set" "$logs/kernel.config"
done
test -s build_dir/target-mipsel_*/linux-ramips_mt7621/linux-6.18*/drivers/net/ethernet/mt7621-vendor/mtk_hnat/mtkhnat.ko
make -j"$jobs" V=s package/network/config/firewall4/prepare package/network/utils/iptables/prepare
make -j"$jobs" V=s package/feeds/packages/usbmuxd/compile package/network/utils/iptables/compile package/trojan-plus/compile
# Fail before the long build when either vendor driver does not compile or link.
make -j"$jobs" V=s package/lean/mt/drivers/mt7603e/compile package/lean/mt/drivers/mt7612e/compile
test -s build_dir/target-mipsel_*/linux-ramips_mt7621/mt7603_wifi/mt7603_wifi_ap/mt7603e.ko
test -s build_dir/target-mipsel_*/linux-ramips_mt7621/mt76x2/mt76x2_ap/mt76x2_ap.ko
# port.py adds this flag only if the compiler has it, and the target compiler does.
grep -q 'strict-flex-arrays=0' build_dir/target-mipsel_*/linux-ramips_mt7621/mt76x2/mt76x2/ap/.ap.o.cmd
test -s staging_dir/target-mipsel_*/usr/lib/pkgconfig/libtatsu-1.0.pc
