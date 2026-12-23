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
exit 0
