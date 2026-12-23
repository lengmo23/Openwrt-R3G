#!/usr/bin/env bash
set -euo pipefail
export STAGING_DIR="$PWD/staging_dir"
kernels=( "$PWD"/build_dir/target-mipsel_*/linux-ramips_mt7621/linux-6.12.122 )
compilers=( "$PWD"/staging_dir/toolchain-mipsel_*/bin/mipsel-openwrt-linux-musl-gcc )
test "${#kernels[@]}" = 1
test "${#compilers[@]}" = 1
k=${kernels[0]}
test -s "$k/Module.symvers"
test -x "${compilers[0]}"
export PATH="$PWD/staging_dir/host/bin:$(dirname "${compilers[0]}"):$PATH"
grep -Fx CONFIG_SOC_MT7621=y "$k/.config"
eth="$k/drivers/net/ethernet/mediatek"
build=(make -C "$k" ARCH=mips CROSS_COMPILE="${compilers[0]%gcc}" V=1)
"${build[@]}" M="$eth/r3g_check" modules
file "$eth/r3g_check/adapter.ko"
for sym in r3g_rx_users r3g_rx_epoch; do
    grep -w "$sym" "$k/Module.symvers"
done
grep -w r3g_fe_reset_chain "$k/Module.symvers"
# External Kbuild only. No change to the kernel config, module installation or images.
"${build[@]}" -k -j2 M="$eth/mtk_hnat" CONFIG_NET_MEDIATEK_HNAT=m modules
file "$eth/mtk_hnat/mtkhnat.ko"

test -s "$eth/mtk_hnat/mtkhnat.ko"
hnat_symbols="$GITHUB_WORKSPACE/build-logs/mtkhnat-symbols.log"
"${compilers[0]%gcc}nm" -u "$eth/mtk_hnat/mtkhnat.ko" | tee "$hnat_symbols"
for sym in r3g_ruleset_chain r3g_fe_reset_chain r3g_rx_epoch r3g_rx_users r3g_bound_rx nf_register_net_hooks dev_fill_forward_path; do
    grep -w "$sym" "$hnat_symbols"
done

# The device tree decides who owns the PPE. Compile it and read the node back.
dts=target/linux/ramips/dts
dtb="$GITHUB_WORKSPACE/build-logs/mi-router-3g.dtb"
"${compilers[0]}" -E -nostdinc -undef -D__DTS__ -x assembler-with-cpp -I "$dts" -I "$k/include" \
    "$dts/mt7621_xiaomi_mi-router-3g.dts" | "$k/scripts/dtc/dtc" -I dts -O dtb -i "$dts" -o "$dtb" -
test "$(fdtget "$dtb" /hnat@1e100000 compatible)" = mediatek,mtk-hnat_v1
test "$(fdtget "$dtb" /hnat@1e100000 mtketh-soc)" = "$(fdtget "$dtb" /ethernet@1e100000 phandle)"

test -s "$eth/mtk_hnat/r3g_watch.ko"
file "$eth/mtk_hnat/r3g_watch.ko"
"${compilers[0]%gcc}nm" -u "$eth/mtk_hnat/r3g_watch.ko" | tee "$GITHUB_WORKSPACE/build-logs/watch-symbols.log"
for sym in r3g_rx_users r3g_rx_epoch dev_fill_forward_path nf_register_net_hook; do
    grep -w "$sym" "$GITHUB_WORKSPACE/build-logs/watch-symbols.log"
done

life="$eth/mtk_hnat/r3g_lifecycle.ko"
test -s "$life"
file "$life"
symbols="$GITHUB_WORKSPACE/build-logs/lifecycle-symbols.log"
"${compilers[0]%gcc}nm" -u "$life" | tee "$symbols"
for sym in r3g_rx_users r3g_rx_epoch r3g_flow_events r3g_fe_reset_chain register_netdevice_notifier unregister_netdevice_notifier; do
    grep -w "$sym" "$symbols"
done
if grep -E 'mtk_foe_entry_(commit|clear)|mtk_ppe_(start|stop)|mtk_flow_offload_cmd' "$symbols"; then
    echo "Unexpected PPE writer in passive observer" >&2
    exit 1
fi
