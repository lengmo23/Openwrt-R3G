#!/bin/bash
# Replace the official AdGuard Home page with a pinned MinimaxFlora/luci-app-adguardhome.
# Run in the source tree after "feeds update -a" and before "feeds install".
set -euo pipefail
ref=1f4aeb655ec865c1c1ba6757d9bf396c2861aec1 # 1.1.3
app=feeds/luci/applications/luci-app-adguardhome
core=feeds/packages/net/adguardhome/Makefile
test -d "$app"
rm -rf "$app"
git init -q "$app"
git -C "$app" fetch -q --depth 1 https://github.com/MinimaxFlora/luci-app-adguardhome.git "$ref"
git -C "$app" checkout -q --detach FETCH_HEAD
test "$(git -C "$app" rev-parse HEAD)" = "$ref"
rm -rf "$app/.git"
# The only change to the page: the default login is root / root instead of the upstream one.
hash='$2y$10$lpdSQ5OBLcN1FLIZfkhlduUhlsHQ9nT5uvTiRF.ehjlc79zh/1hOW'
for f in "$app"/root/{etc/AdGuardHome.yaml,usr/share/AdGuardHome/AdGuardHome_template.yaml}; do
    sed -i -e 's|^  - name: admin$|  - name: root|' -e "s|^    password: .*|    password: $hash|" "$f"
    grep -A2 '^users:' "$f"
    grep -Fqx '  - name: root' "$f"
    test "$(grep -Fcx "    password: $hash" "$f")" = 1
done
# One script is not executable upstream.
chmod +x "$app"/root/usr/share/AdGuardHome/*.sh
# The page brings its own service. Of the official package keep only the core.
test "$(grep -cE 'files/adguardhome\.(init|conf|config|defaults) ' "$core")" = 3
sed -i -E '/files\/adguardhome\.(init|conf|config|defaults) /d' "$core"
# Drop the index, or the old recipes stay in it.
rm -rf feeds/luci.tmp feeds/packages.tmp
