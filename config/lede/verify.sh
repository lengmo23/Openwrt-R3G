#!/bin/bash
set -euo pipefail
logs="$GITHUB_WORKSPACE/build-logs"
out="$GITHUB_WORKSPACE/firmware"
mkdir "$out"
cp build_dir/target-mipsel_*/linux-ramips_mt7621/linux-6.18*/.config "$logs/kernel.config"
for option in SWCONFIG=y NET_MT7621_VENDOR=y NET_MEDIATEK_DBG=y NET_MEDIATEK_HNAT=m; do
    grep -Fx "CONFIG_$option" "$logs/kernel.config"
done
for option in NET_MEDIATEK_SOC NET_DSA; do
    grep -Fx "# CONFIG_$option is not set" "$logs/kernel.config"
done
root=(build_dir/target-mipsel_*/root-ramips)
tree=$root
test -s "$tree"/lib/modules/*/mtkhnat.ko*
test -x "$tree/usr/sbin/usbmuxd"
test -x "$tree/usr/bin/idevicepair"
test -x "$tree/etc/init.d/usbmuxd"
test -s "$tree/etc/hotplug.d/usb/40-usbmuxd"
test "$(stat -c %a "$tree/etc/shadow")" = 600
awk -F: '$1=="root"{print $2}' "$tree/etc/shadow" | cmp -s - "$RUNNER_TEMP/root.hash"
grep -F '192.168.5.1' "$tree/bin/config_generate"
grep -F 'tcp_be_liberal=0' "$tree/etc/sysctl.d/30-mt7621-hnat.conf"
awk '{gsub(/[\047\042]/, "")} /^config /{zone=($2=="zone"); wan=0}
     zone && $2=="name" && $3=="wan"{wan=1}
     wan && $2=="input" && $3=="REJECT"{safe=1}
     $2~/^(fullcone6?|flow_offloading(_hw)?)$/ && $3==0{print; n++}
     END{exit !(safe && n==4)}' "$tree/etc/config/firewall"
cd bin/targets/ramips/mt7621
for pkg in $(cat "$GITHUB_WORKSPACE/config/lede/required.txt"); do
    grep -E "^$pkg[[:space:]]" *xiaomi_mi-router-3g.manifest
done
python3 - <<'PY'
from pathlib import Path
import tarfile
def image(suffix):
    path, = Path('.').glob('*xiaomi_mi-router-3g-' + suffix + '.bin')
    print(path, path.stat().st_size)
    return path
k = image('squashfs-kernel1').read_bytes()
u = image('squashfs-rootfs0').read_bytes()
assert k.startswith(bytes.fromhex('27051956')) and len(k) <= 0x400000
assert u.startswith(b'UBI#') and len(u) <= 0x7580000
with tarfile.open(image('squashfs-sysupgrade')) as t:
    base, = [s[:-7] for s in t.getnames() if s.endswith('/kernel')]
    assert t.extractfile(base+'/kernel').read() == k
    assert t.extractfile(base+'/root').read(4) == b'hsqs'
PY
cp *xiaomi_mi-router-3g-{squashfs-*,initramfs-kernel}.bin *xiaomi_mi-router-3g.manifest "$out/"
cp "$logs"/{kernel.config,resolved.config,unresolved.txt} "$out/"
cd "$out"
sha256sum *.bin *.manifest > SHA256SUMS
sha256sum -c SHA256SUMS
cat SHA256SUMS
