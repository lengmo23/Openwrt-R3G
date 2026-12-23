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
sed -i '/\/etc\/shadow/d' package/lean/default-settings/files/zzz-default-settings
sed -i 's/tcp_be_liberal=1/tcp_be_liberal=0/' "$board/etc/sysctl.d/30-mt7621-hnat.conf"
# Keep subsequent patch context aligned with the initial firewall4 patch.
sed -Ei 's/(option[[:space:]]+(fullcone|flow_offloading|flow_offloading_hw)[[:space:]]+)1$/\10/' package/network/config/firewall4/patches/*.patch
cp "$cfg/r3g.config" .config
make defconfig
cp .config "$logs/resolved.config"
comm -23 <(grep '^CONFIG_PACKAGE_.*=y$' "$cfg/r3g.config" | sort) \
         <(sort .config) | tee "$logs/unresolved.txt"
for pkg in $(cat "$cfg/required.txt"); do
    grep -Fx "CONFIG_PACKAGE_$pkg=y" .config || { echo "::error::Missing $pkg"; exit 1; }
done
grep -Fx 'CONFIG_PACKAGE_libcurl=y' .config
