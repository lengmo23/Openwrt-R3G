#!/bin/bash
# Check AdGuard Home in a finished root file system.
set -euo pipefail
cd "$1"
fail() { echo "::error::AdGuard Home: $1"; exit 1; }
for f in usr/bin/AdGuardHome etc/init.d/AdGuardHome usr/share/AdGuardHome/{luci-helper,update_core}.sh; do
    test -x "$f" || fail "not executable: $f"
done
test -L etc/rc.d/S95AdGuardHome || fail 'service not enabled'
test -s usr/lib/lua/luci/i18n/adguardhome.zh-cn.lmo || fail 'no Chinese translation'
for f in base common log manual; do
    test -s "www/luci-static/resources/view/AdGuardHome/$f.js" || fail "no $f.js"
done
# Two services would fight over the same core.
for f in etc/init.d/adguardhome etc/config/adguardhome etc/uci-defaults/adguardhome; do
    test ! -e "$f" || fail "unexpected $f"
done
grep -q "option enabled '0'" etc/config/AdGuardHome || fail 'on by default'
for f in etc/AdGuardHome.yaml usr/share/AdGuardHome/AdGuardHome_template.yaml; do
    grep -qx '  - name: root' "$f" || fail "default login in $f"
done
echo 'AdGuard Home: ok'
