#!/bin/bash
set -eo pipefail
cfg="$GITHUB_WORKSPACE/config/lede"
logs="$GITHUB_WORKSPACE/build-logs"
board=target/linux/ramips/mt7621/base-files
. "$board/lib/ramips-switch.sh"
ramips_switch_map xiaomi,mi-router-3g
ramips_switch_lan_wan 'lan1 lan2' wan
test "$ramips_switch_ports" = ' 3:lan 2:lan 1:wan'
grep -F '6t@eth0' "$board/etc/board.d/02_network"
grep -F 'mtketh-' target/linux/ramips/dts/mt7621_xiaomi_mi-router-3g.dts
sed -i 's/192\.168\.1\.1"/192.168.5.1"/' package/base-files/files/bin/config_generate
sed "s/@MHZ@/$CPU_MHZ/" "$cfg/overclock.patch" > target/linux/ramips/patches-6.18/999-z-mt7621-overclock.patch
sed -i '/\/etc\/shadow/d' package/lean/default-settings/files/zzz-default-settings
cp "$cfg/99-r3g-hnat" "$board/etc/uci-defaults/"
# HNAT loops vendor Wi-Fi uplink through the PPE by way of eth0. With swconfig those packets never
# come back. Name no such port, so that the CPU forwards the uplink. Downlink still binds.
sed -i '/^&hnat {$/a\	mtketh-ppd = "none";' target/linux/ramips/dts/mt7621_xiaomi_mi-router-3g.dts
# mtkhnat is always on. Show that instead of a choice, its MediaTek HNAT entry stops firewall4.
patch -d feeds/luci -p1 --fuzz=0 < "$cfg/luci-hnat.patch"
# Every theme claims the default on first boot and Design runs last. Leave it to Argon.
sed -i '/set luci.main.mediaurlbase=/d' feeds/luci/themes/luci-theme-design/root/etc/uci-defaults/30_luci-theme-design
# Keep subsequent patch context aligned with the initial firewall4 patch.
sed -Ei 's/(option[[:space:]]+(fullcone|flow_offloading|flow_offloading_hw)[[:space:]]+)1$/\10/' package/network/config/firewall4/patches/*.patch
# Vendor Wi-Fi: port both drivers to 6.18 and drop the device's default mt76 packages.
python3 "$cfg/mtkwifi/port.py" package/lean/mt/drivers
sed -i '/define Device\/xiaomi_mi-router-3g$/,/^endef/s/kmod-mt7603 kmod-mt76x2 //' target/linux/ramips/image/mt7621.mk
install -m 644 "$cfg/mtkwifi/99-mtkwifi" package/base-files/files/etc/uci-defaults/99-mtkwifi
install -m 755 "$cfg/mtkwifi/mtkwifi-guard" package/base-files/files/etc/init.d/mtkwifi-guard
cat "$cfg/r3g.config" "$cfg/mtkwifi/wifi.config" > .config
make defconfig 2>&1 | tee "$logs/defconfig.log"
cp .config "$logs/resolved.config"
comm -23 <(grep '^CONFIG_PACKAGE_.*=y$' "$cfg/r3g.config" | sort) \
         <(sort .config) | tee "$logs/unresolved.txt"
test ! -s "$logs/unresolved.txt"
grep -Fx 'CONFIG_IPTABLES_NFTABLES=y' .config
grep -Fx 'CONFIG_PACKAGE_libustream-openssl=y' .config
if grep -E '^CONFIG_PACKAGE_libustream-(mbedtls|wolfssl)=y' .config; then
    echo '::error::Conflicting libustream TLS backends'
    exit 1
fi
for pkg in $(cat "$cfg/required.txt"); do
    grep -Fx "CONFIG_PACKAGE_$pkg=y" .config || { echo "::error::Missing $pkg"; exit 1; }
done
grep -Fx 'CONFIG_PACKAGE_libcurl=y' .config
# Match missing dependencies to selected recipes, including transitive packages.
awk '
    FILENAME == ".config" && /^CONFIG_PACKAGE_.*=y$/ { selected[substr($0,16,length($0)-17)]=1 }
    /^Source-Makefile: / { recipe=$2 }
    /^Package: / && ($2 in selected) { active[recipe]=1 }
    /^WARNING: Makefile / && /dependency on .*which does not exist/ {
        gsub(/\047/, "", $3)
        if ($3 in active) { print "::error::" $0; bad=1 }
    }
    END { exit bad }
' .config tmp/.packageinfo "$logs/defconfig.log"
