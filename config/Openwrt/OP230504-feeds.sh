#!/bin/bash
# Prepare package overrides before regenerating feed indexes.
set -euo pipefail

go_ref=f6dc3b9748b0ed1ed38933f913e1516e187868d2
rm -rf feeds/packages/lang/golang
git init -q feeds/packages/lang/golang
git -C feeds/packages/lang/golang remote add origin https://github.com/sbwml/packages_lang_golang.git
git -C feeds/packages/lang/golang fetch --depth=1 origin "$go_ref"
git -C feeds/packages/lang/golang checkout --detach FETCH_HEAD
test "$(git -C feeds/packages/lang/golang rev-parse HEAD)" = "$go_ref"

for pkg in xray-core adguardhome; do
    test -f "feeds/smpackage/$pkg/Makefile"
    rm -rf "feeds/packages/net/$pkg"
    cp -a "feeds/smpackage/$pkg" "feeds/packages/net/$pkg"
done

# Use the pinned stable sing-box recipe that built successfully on 25.12.7.
# Preserve the official recipe's Go build options, rather than force-linking the old 1.9.3.
here="$(cd "$(dirname "$0")" && pwd)"
rm -rf feeds/packages/net/sing-box
cp -a "$here/legacy-sing-box" feeds/packages/net/sing-box
grep -Fx 'PKG_VERSION:=1.13.21' feeds/packages/net/sing-box/Makefile
# Preserve user configuration; do not ship a shared password/open wireless or delete AdGuard Home.
install -m755 "$here/legacy-default-settings.sh" package/extra/default-settings/files/zzz-default-settings

# The selected 5.15.162 kernel's nft_parse_register_load has three arguments.
# Keep the upstream range/flags fixes, adapting only the two API calls.
fc_patch=feeds/smpackage/fullconenat-nft/patches/011-honour-port-range-and-flags.patch
test "$(grep -Fc 'nft_parse_register_load(ctx, tb[' "$fc_patch")" -eq 2
sed -i 's/nft_parse_register_load(ctx, tb\[/nft_parse_register_load(tb[/g' "$fc_patch"
test "$(grep -Fc 'nft_parse_register_load(tb[' "$fc_patch")" -eq 2

# Discard indexes made before the overrides so dependency metadata is fresh.
rm -rf feeds/packages.tmp feeds/smpackage.tmp
./scripts/feeds update -i -a
./scripts/feeds install -a

grep -E '^GO_VERSION_(MAJOR_MINOR|PATCH)' feeds/packages/lang/golang/golang/Makefile
grep -E '^PKG_VERSION' feeds/packages/net/{xray-core,adguardhome}/Makefile
