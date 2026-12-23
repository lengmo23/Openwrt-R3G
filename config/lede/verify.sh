#!/bin/bash
# Run every check and report all failures at once. Any failure blocks the image upload.
set -uo pipefail
cfg="$GITHUB_WORKSPACE/config/lede"
logs="$GITHUB_WORKSPACE/build-logs"
out="$GITHUB_WORKSPACE/rescue"
kdir=$(echo build_dir/target-mipsel_*/linux-ramips_mt7621)
tree=$(echo build_dir/target-mipsel_*/root-ramips)
bin=bin/targets/ramips/mt7621
manifest=$(echo $bin/*xiaomi_mi-router-3g.manifest)
image=$(echo $bin/*xiaomi_mi-router-3g-initramfs-kernel.bin)
failed=0
check() {
    local name=$1
    shift
    if "$@"; then echo "ok: $name"; else echo "::error::Failed: $name"; failed=1; fi
}

# Keep evidence for a failed run. No file below holds the password hash.
cp "$kdir"/linux-6.18*/.config "$logs/kernel-final.config"
cp "$manifest" "$logs/"
find "$tree" -printf '%m %s %P %l\n' | sort -k3 > "$logs/rootfs.list"

check 'kernel config' python3 "$cfg/kconfig.py" "$logs/kernel.config" "$logs/kernel-final.config"
switch_module() {
    test -s "$(echo "$tree"/lib/modules/6.18.*/mt753x.ko)" && grep -rqx mt753x "$tree/etc/modules.d"
}
check 'switch module' switch_module

packages() {
    local missing
    missing=$(comm -23 \
        <(sed -n 's/^CONFIG_PACKAGE_\(.*\)=y$/\1/p' "$cfg/rescue.config" | sort -u) \
        <(awk '{print $1}' "$manifest" | sort -u) | grep -vx libustream-openssl)
    test -z "$missing" || { echo "missing from manifest:" $missing; return 1; }
    grep -q '^libustream-openssl' "$manifest"
}
check 'package manifest' packages
minimal() {
    ! awk '{print $1}' "$manifest" | grep -vx luci-app-oui | grep -E \
        '^(luci-app-|kmod-(cfg80211|mac80211|mt76|usb|mediatek-hnat|wireguard)|wpad|hostapd|usbmuxd|libimobiledevice|xray|sing-box|mosdns|adguardhome|hysteria|zerotier|trojan|shadowsocks|ppp$)'
}
check 'no Wi-Fi, proxy or USB packages' minimal

for f in sbin/{sysupgrade,swconfig,mtd} usr/sbin/{ubiformat,ubiattach,uhttpd,dropbear,dnsmasq,nft}; do
    check "executable $f" test -x "$tree/$f"
done
check 'NAND upgrade' grep -q 'xiaomi,mi-router-3g|' "$tree/lib/upgrade/platform.sh"

root_hash() { awk -F: '$1=="root"{print $2}' "$tree/etc/shadow" | cmp -s - "$RUNNER_TEMP/root.hash"; }
check 'root credential from secret' root_hash
check 'Chinese translation' test -s "$tree/usr/lib/lua/luci/i18n/base.zh-cn.lmo"
check 'Chinese by default' cmp "$cfg/99-rescue" "$tree/etc/uci-defaults/99-rescue"
check 'LAN 192.168.5.1' grep -qF '192.168.5.1' "$tree/bin/config_generate"
swconfig_ports() {
    (set +u
     . "$tree/lib/ramips-switch.sh"
     ramips_switch_map xiaomi,mi-router-3g
     ramips_switch_lan_wan 'lan1 lan2' wan
     test "$ramips_switch_ports" = ' 3:lan 2:lan 1:wan')
}
check 'swconfig ports' swconfig_ports
firewall() {
    awk '/^[[:space:]]*#/{next}
         {gsub(/[\047\042]/, "")}
         /^config /{zone=($2=="zone"); wan=0}
         zone && $2=="name" && $3=="wan"{wan=1}
         wan && $2=="input" && $3=="REJECT"{safe=1}
         $2=="dest_port" && $3~/^(22|80|443)$/{open=1}
         END{exit !(safe && !open)}' "$tree/etc/config/firewall"
}
check 'WAN closed' firewall

dtb="$kdir/image-mt7621_xiaomi_mi-router-3g.dtb"
nand=/nand@1e003000/partitions
check 'DTB kernel partition' test "$(fdtget -t x "$dtb" $nand/partition@600000 reg)" = '600000 400000'
check 'DTB ubi partition' test "$(fdtget -t x "$dtb" $nand/partition@a00000 reg)" = 'a00000 7580000'

no_flash_image() { ! ls $bin/*xiaomi_mi-router-3g* | grep -E 'sysupgrade|squashfs|kernel1|rootfs0'; }
check 'RAM image only' no_flash_image
check 'initramfs image' python3 "$cfg/image.py" "$image" "$RUNNER_TEMP/root.hash"

test "$failed" = 0 || exit 1
set -e
mkdir "$out"
cp "$image" "$manifest" "$logs"/{kernel-final.config,resolved.config} "$out/"
cd "$out"
sha256sum -- * > SHA256SUMS
sha256sum -c SHA256SUMS
{
    echo "R3G LEDE RAM rescue $LEDE_REF, commit $GITHUB_SHA, run $GITHUB_RUN_ID"
    echo '```'
    stat -c '%n %s bytes' *.bin
    cat SHA256SUMS
    echo '```'
} | tee -a "$GITHUB_STEP_SUMMARY"
