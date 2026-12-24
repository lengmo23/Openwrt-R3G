#!/bin/bash
# Build the LEDE 6.18 kernel image and the two vendor drivers only. This is the quick check
# before the full build and uses the Ubuntu cross compiler (GCC 13, like LEDE).
set -eo pipefail
lede=$1
work=$2
cfg="$GITHUB_WORKSPACE/config/lede/mtkwifi"
logs="$GITHUB_WORKSPACE/build-logs"
linux="$work/linux"
make=(make -C "$linux" ARCH=mips CROSS_COMPILE=mipsel-linux-gnu- -j"$(nproc)")

if [ ! -s "$linux/Module.symvers" ]; then
    hash=$(sed -n 's/^LINUX_KERNEL_HASH-6.18.69 = //p' "$lede/include/kernel-6.18")
    curl -fsSL --retry 3 -o "$work/linux.tar.xz" https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.18.69.tar.xz
    echo "$hash  $work/linux.tar.xz" | sha256sum -c
    rm -rf "$linux" && mkdir "$linux"
    tar xf "$work/linux.tar.xz" -C "$linux" --strip-components=1
    t="$lede/target/linux"
    cp -a "$t/generic/files/." "$t/ramips/files/." "$linux/"
    for d in generic/{backport,pending,hack}-6.18 ramips/patches-6.18; do
        "$lede/scripts/patch-kernel.sh" "$linux" "$t/$d" > "$logs/patch.log" 2>&1 || { tail -30 "$logs/patch.log"; exit 1; }
    done
    "$lede/scripts/kconfig.pl" + "$t/generic/config-6.18" "$t/ramips/mt7621/config-6.18" > "$linux/.config"
    "${make[@]}" olddefconfig > "$logs/kernel.log" 2>&1
    "${make[@]}" vmlinux modules_prepare >> "$logs/kernel.log" 2>&1 || { tail -40 "$logs/kernel.log"; exit 1; }
    cp "$linux/vmlinux.symvers" "$linux/Module.symvers"
fi
cp "$linux/.config" "$logs/driver-kernel.config"
grep -Fx CONFIG_WIRELESS_EXT=y "$linux/.config"
grep -Fx CONFIG_WEXT_PRIV=y "$linux/.config"

python3 "$cfg/port.py" "$lede/package/lean/mt/drivers"
result=0
build() {
    local name=$1 prefix=$2 dir=$3 ko=$4 pkg="$lede/package/lean/mt/drivers/$1" opts
    # Same options as the package recipe passes: CONFIG_<prefix>_X becomes CONFIG_X.
    opts=$(sed -n "s/^CONFIG_${prefix}_\([A-Z0-9_]*\)=\(.*\)/\1=\2/p" "$lede/.config" | tr -d '"' |
        while IFS== read -r k v; do
            if sed -n '/^PKG_KCONFIG/,/^$/p' "$pkg/Makefile" | tr -s ' \t\\' '\n' | grep -qx "$k"; then echo "CONFIG_$k=$v"; fi
        done)
    echo "== $name:" $opts
    if "${make[@]}" -k M="$pkg/src/$dir" $opts modules > "$logs/$name.log" 2>&1; then
        ls -l "$pkg/src/$dir/$ko"
        grep -E 'incompatible|discards|int-conversion|makes (integer|pointer)|implicit-function' "$logs/$name.log" | sort -u || true
        modinfo "$pkg/src/$dir/$ko" | grep -E 'vermagic|alias|depends'
    else
        echo "::error::$name failed: $(grep -c ' error: ' "$logs/$name.log") errors"
        grep -E 'error:|undefined!|\*\*\*' "$logs/$name.log" | sed "s#$pkg/src/##" | sort -u | head -80
        result=1
    fi
}
build mt7603e MT7603E mt7603_wifi_ap mt7603e.ko
build mt7612e MT76X2E mt76x2_ap mt76x2_ap.ko
exit $result
