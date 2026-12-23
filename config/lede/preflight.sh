#!/bin/bash
set -euo pipefail
logs="$GITHUB_WORKSPACE/build-logs"
make -j"$(nproc)" V=s prepare
linux=$(echo build_dir/target-mipsel_*/linux-ramips_mt7621/linux-6.18*)
cp "$linux/.config" "$logs/kernel.config"
# Comparing the snapshot with itself checks the required symbols early.
python3 "$GITHUB_WORKSPACE/config/lede/kconfig.py" "$logs/kernel.config" "$logs/kernel.config"
test -s "$linux/drivers/net/ethernet/mt7621-vendor/mtk_eth_soc.o"
test -s "$linux/drivers/net/ethernet/mt7621-vendor/mt753x/mt753x.ko"
