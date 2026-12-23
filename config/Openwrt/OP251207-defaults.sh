#!/bin/sh
# Fresh-install defaults only; do not overwrite an existing custom LAN.
case "$(uci -q get network.lan.ipaddr)" in
    192.168.1.1|192.168.1.1/24)
        uci -q delete network.lan.ipaddr
        uci add_list network.lan.ipaddr='192.168.5.1/24'
        uci commit network
        ;;
esac
case "$(uci -q get system.@system[0].timezone)" in
    ''|GMT0)
        uci set system.@system[0].timezone='CST-8'
        uci set system.@system[0].zonename='Asia/Shanghai'
        uci commit system
        ;;
esac
# Owner requested both factory APs to be enabled without a Wi-Fi key.
# Only touch the standard generated OpenWrt APs, not a restored/custom network.
# This is an insecure commissioning default. Change Wi-Fi and root credentials
# before placing the router in a shared environment. WAN firewall remains intact.
/sbin/wifi config
for iface in $(uci -q show wireless | sed -n 's/^wireless\.\(default_radio[0-9][0-9]*\)=wifi-iface$/\1/p'); do
    [ "$(uci -q get "wireless.$iface.mode")" = ap ] || continue
    [ "$(uci -q get "wireless.$iface.network")" = lan ] || continue
    [ "$(uci -q get "wireless.$iface.ssid")" = OpenWrt ] || continue
    [ "$(uci -q get "wireless.$iface.encryption")" = none ] || continue
    [ -z "$(uci -q get "wireless.$iface.key")" ] || continue
    device="$(uci -q get "wireless.$iface.device")"
    case "$(uci -q get "wireless.$device.band")" in
        2g|5g)
            uci set "wireless.$device.disabled=0"
            uci set "wireless.$iface.disabled=0"
            ;;
    esac
done
uci commit wireless
exit 0
