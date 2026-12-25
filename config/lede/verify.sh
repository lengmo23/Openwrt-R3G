#!/bin/bash
# Run every check and report all failures at once. Any failure blocks the firmware upload.
set -uo pipefail
cfg="$GITHUB_WORKSPACE/config/lede"
logs="$GITHUB_WORKSPACE/build-logs"
out="$GITHUB_WORKSPACE/firmware"
kdir=$(echo build_dir/target-mipsel_*/linux-ramips_mt7621)
tree=$(echo build_dir/target-mipsel_*/root-ramips)
bin=bin/targets/ramips/mt7621
manifest=$(echo $bin/*xiaomi_mi-router-3g.manifest)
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
check "overclock to $CPU_MHZ MHz" grep -aq "CPU overclocked from 880 to $CPU_MHZ MHz" "$kdir"/linux-6.18*/vmlinux

module() {
    test -s "$(echo "$tree"/lib/modules/6.18.*/"$1.ko")" && grep -rqx "$1" "$tree/etc/modules.d"
}
for m in mtkhnat mt753x nft_fullcone nft_compat wireguard tun \
         ipheth rndis_host cdc_ether cdc_ncm xhci-mtk-hcd; do
    check "module $m" module "$m"
done

for f in usr/sbin/{usbmuxd,xtables-nft-multi,trojan-plus,dnsmasq,ubiformat} \
         usr/bin/{idevicepair,idevice_id,AdGuardHome,mosdns,xray,sing-box,hysteria,wg,zerotier-one} \
         sbin/{swconfig,sysupgrade} etc/init.d/usbmuxd; do
    check "executable $f" test -x "$tree/$f"
done
# mt_wifi loads both vendor modules from preinit instead of modules.d. mt76 also names its
# 2.4 GHz module mt7603e.ko, so look for a string that only the vendor driver has.
vendor_wifi() {
    local dir
    dir=$(echo "$tree"/lib/modules/6.18.*)
    grep -q 'l1profile\.dat' "$dir/mt7603e.ko" && grep -q 'mt7615\.2\.dat' "$dir/mt76x2_ap.ko" &&
    grep -q 'modprobe mt7603e' "$tree/lib/preinit/91_load_wifi.sh" &&
    grep -q 'modprobe mt76x2_ap' "$tree/lib/preinit/91_load_wifi.sh"
}
check 'vendor Wi-Fi modules' vendor_wifi
no_mt76() { ! awk '{print $1}' "$manifest" | grep -E '^kmod-(mt76-|mt76x02|mt76x2$|mt7603$)'; }
check 'no mt76 packages' no_mt76
check 'usbmuxd hotplug' test -s "$tree/etc/hotplug.d/usb/40-usbmuxd"
check 'NAND upgrade' grep -q 'xiaomi,mi-router-3g|' "$tree/lib/upgrade/platform.sh"

# Every package requested in r3g.config must be installed. Other names are build switches.
packages() {
    local missing
    missing=$(comm -23 \
        <({ tr ' ' '\n' < "$cfg/required.txt"
            sed -n 's/^CONFIG_PACKAGE_\(.*\)=y$/\1/p' "$cfg/r3g.config" |
                grep -vE '_(INCLUDE|Nftables)_|^dnsmasq_full_'; } | sed '/^$/d' | sort -u) \
        <(awk '{print $1}' "$manifest" | sort -u))
    test -z "$missing" || { echo "missing from manifest:" $missing; return 1; }
}
check 'package manifest' packages
check 'AdGuard Home' bash "$cfg/adguardhome/check.sh" "$tree"

root_hash() { awk -F: '$1=="root"{print $2}' "$tree/etc/shadow" | cmp -s - "$RUNNER_TEMP/root.hash"; }
check 'shadow mode 600' test "$(stat -c %a "$tree/etc/shadow")" = 600
check 'root credential from secret' root_hash
# base-files ships two scripts that can write shadow. 10_migrate-shadow acts only when passwd
# holds a hash, 50-root-passwd only when board.d declares a password. Nothing else may touch it.
keeps_credential() {
    local writers
    writers=$(grep -rlE '/etc/shadow\b|passwd +root|chpasswd' "$tree/etc/uci-defaults" |
        grep -vE '/(10_migrate-shadow|50-root-passwd)$')
    test -z "$writers" || { echo "writes shadow:" $writers; return 1; }
    grep -q '^root:x:' "$tree/etc/passwd" && ! grep -rq 'ucidef_set_root_password' "$tree/etc/board.d"
}
check 'first boot keeps the credential' keeps_credential
check 'LAN 192.168.5.1' grep -qF '192.168.5.1' "$tree/bin/config_generate"
# Conntrack misses what the PPE forwards. A strict window check then drops live connections.
check 'TCP window check fits HNAT' grep -qx 'net.netfilter.nf_conntrack_tcp_be_liberal=1' "$tree/etc/sysctl.d/30-mt7621-hnat.conf"
check 'HNAT and MAC defaults' cmp "$cfg/99-r3g-hnat" "$tree/etc/uci-defaults/99-r3g-hnat"
check 'Argon 3.2.3' grep -q '^luci-theme-argon - 3\.2\.3-' "$manifest"
check 'Argon is the default theme' test "$(grep -rl 'set luci.main.mediaurlbase=' "$tree/etc/uci-defaults")" = "$tree/etc/uci-defaults/30_luci-theme-argon"
check 'fixed HNAT entry' grep -qF "'_hnat'" "$tree/www/luci-static/resources/view/firewall/zones.js"
swconfig_ports() {
    (set +u
     . "$tree/lib/ramips-switch.sh"
     ramips_switch_map xiaomi,mi-router-3g
     ramips_switch_lan_wan 'lan1 lan2' wan
     test "$ramips_switch_ports" = ' 3:lan 2:lan 1:wan')
}
check 'swconfig ports' swconfig_ports

# Both vendor radios start as open APs. The uci-defaults script adds ra0 and rai0 to br-lan.
wifi() {
    local d="$tree/etc/wireless" f
    grep -qx 'INDEX0_profile_path=/etc/wireless/mt7615/mt7615.1.dat' "$d/l1profile.dat" || return 1
    for f in "$d"/mt7615/mt7615.{1,2}.dat; do
        grep -qx 'AuthMode=OPEN' "$f" && grep -qx 'EncrypType=NONE' "$f" &&
        grep -qx 'RadioOn=1' "$f" && grep -qE '^SSID1=.+' "$f" || return 1
    done
    cmp "$cfg/mtkwifi/99-mtkwifi" "$tree/etc/uci-defaults/99-mtkwifi"
}
check 'factory Wi-Fi' wifi
check '5 GHz crash guard' test -x "$tree/etc/init.d/mtkwifi-guard" -a -L "$tree/etc/rc.d/S19mtkwifi-guard"

firewall() {
    awk '/^[[:space:]]*#/{next}
         {gsub(/[\047\042]/, "")}
         /^config /{zone=($2=="zone"); wan=0}
         zone && $2=="name" && $3=="wan"{wan=1}
         wan && $2=="input" && $3=="REJECT"{safe=1}
         $2=="dest_port" && $3~/^(22|80|443)$/{open=1}
         $2~/^(fullcone6?|flow_offloading(_hw)?)$/ && $3==0{print; n++}
         END{exit !(safe && !open && n==4)}' "$tree/etc/config/firewall"
}
check 'WAN closed, NAT1 and offload off' firewall

dtb="$kdir/image-mt7621_xiaomi_mi-router-3g.dtb"
nand=/nand@1e003000/partitions
check 'DTB kernel partition' test "$(fdtget -t x "$dtb" $nand/partition@600000 reg)" = '600000 400000'
check 'DTB ubi partition' test "$(fdtget -t x "$dtb" $nand/partition@a00000 reg)" = 'a00000 7580000'
check 'DTB HNAT LAN' test "$(fdtget "$dtb" /hnat@1e100000 mtketh-lan)" = eth0.1
check 'DTB HNAT WAN' test "$(fdtget "$dtb" /hnat@1e100000 mtketh-wan)" = eth0.2
check 'Wi-Fi uplink stays off the PPE' test "$(fdtget "$dtb" /hnat@1e100000 mtketh-ppd)" = none

check 'NAND images' python3 "$cfg/images.py" $bin

test "$failed" = 0 || exit 1
set -e
# The full initramfs is about 65 MiB. lzma-loader copies itself forward by only 24 MiB
# and overwrites its own source, so that image cannot boot and is not delivered.
mkdir "$out" "$GITHUB_WORKSPACE/encrypted"
cp $bin/*xiaomi_mi-router-3g-squashfs-*.bin "$manifest" "$out/"
cp "$logs"/{kernel-final.config,resolved.config} "$out/"
cd "$out"
# The file name has to tell these images apart from the stock 880 MHz build.
for f in *; do mv "$f" "cpu${CPU_MHZ}MHz-$f"; done
sha256sum -- * > SHA256SUMS
sha256sum -c SHA256SUMS
# The vendor driver licence does not allow redistribution and this repository is public.
# Upload only an archive that the owner's local private key can open.
tar cf - -- * | openssl cms -encrypt -binary -stream -aes-256-cbc -outform DER \
    -out "$GITHUB_WORKSPACE/encrypted/firmware.tar.cms" "$cfg/mtkwifi/artifact.crt"
{
    echo "R3G LEDE $LEDE_REF, commit $GITHUB_SHA, run $GITHUB_RUN_ID"
    echo '```'
    stat -c '%n %s bytes' *.bin
    cat SHA256SUMS
    echo '```'
} | tee -a "$GITHUB_STEP_SUMMARY"
