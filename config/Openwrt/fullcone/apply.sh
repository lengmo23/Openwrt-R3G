#!/usr/bin/env bash
set -euo pipefail
base="$(cd "$(dirname "$0")" && pwd)"
test -f include/toplevel.mk
test "$(git rev-parse HEAD)" = "9b2171e9c4934faed2e074f9075c26686b55b505"
cp -a "$base/overlay/." .
# libnftnl patch modifies Makefile.am, so regenerate configure build machinery.
grep -Fx 'PKG_VERSION:=1.3.1' package/libs/libnftnl/Makefile
sed -i '/^PKG_INSTALL:=1/i PKG_FIXUP:=autoreconf' package/libs/libnftnl/Makefile
grep -Fx 'PKG_FIXUP:=autoreconf' package/libs/libnftnl/Makefile
grep -Fx 'PKG_VERSION:=1.1.6' package/network/utils/nftables/Makefile
grep -F '+kmod-nft-nat ' package/network/config/firewall4/Makefile
sed -i 's/+kmod-nft-nat /+kmod-nft-nat +kmod-nft-fullcone /' package/network/config/firewall4/Makefile
grep -F '+kmod-nft-nat +kmod-nft-fullcone' package/network/config/firewall4/Makefile
# The module selects CONFIG_NF_CONNTRACK_CHAIN_EVENTS=y; define its default.
grep -Fq '# CONFIG_NF_CONNTRACK_EVENTS is not set' target/linux/generic/config-6.12
sed -i '/^# CONFIG_NF_CONNTRACK_EVENTS is not set/i # CONFIG_NF_CONNTRACK_CHAIN_EVENTS is not set' target/linux/generic/config-6.12
test "$(git -C feeds/luci rev-parse HEAD)" = "4574ce50db23612dffab7edd4ea2c3ac4bdc72c6"
patch -d feeds/luci -p1 --batch --forward < "$base/luci-fullcone.patch"
