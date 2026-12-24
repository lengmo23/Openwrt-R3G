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
sed -i 's/192\.168\.1\.1"/192.168.5.1"/' package/base-files/files/bin/config_generate
sed -i 's/tcp_be_liberal=1/tcp_be_liberal=0/' "$board/etc/sysctl.d/30-mt7621-hnat.conf"
sed -Ei 's/(option[[:space:]]+(fullcone|flow_offloading|flow_offloading_hw)[[:space:]]+)1$/\10/' package/network/config/firewall4/patches/*.patch
install -Dm755 "$cfg/99-rescue" files/etc/uci-defaults/99-rescue
cp "$cfg/rescue.config" .config
make defconfig 2>&1 | tee "$logs/defconfig.log"
cp .config "$logs/resolved.config"
# Every requested symbol must survive defconfig and every excluded one must stay off.
comm -23 <(grep '=y$' "$cfg/rescue.config" | sort) <(sort .config) | tee "$logs/unresolved.txt"
sed -n 's/^# \(CONFIG_[^ ]*\) is not set$/\1=y/p' "$cfg/rescue.config" | sort |
    comm -12 - <(sort .config) | tee -a "$logs/unresolved.txt"
test ! -s "$logs/unresolved.txt"
# Submenu options of unselected apps (_INCLUDE_) are not packages.
if grep -E '^CONFIG_PACKAGE_(kmod-(cfg80211|mac80211|mt76.*|usb.*)|wpad.*|hostapd.*|luci-app-.*)=y' .config | grep -vE 'luci-app-oui=|_INCLUDE_'; then
    echo '::error::Unwanted packages in the rescue image'
    exit 1
fi
