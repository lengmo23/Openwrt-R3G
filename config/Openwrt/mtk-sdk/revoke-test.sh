#!/bin/sh
# Bench test: does traffic to a LAN client stop once nftables drops it?
# Run on the router while the client on lan1 downloads at full speed:
#   sh revoke-test.sh <client IPv4 or IPv6> [rounds] [port]
# For a Wi-Fi client pass its AP netdev as port, for example phy1-ap0.
# Bytes sent by the CPU (tx_bytes) are compared with bytes that left the switch
# port (TxBytes). The difference was forwarded by the PPE.
# On Wi-Fi every frame passes the CPU, so there "hw packets" are the frames the
# PPE translated for the AP plus those the CPU gave the PPE for upload, and the
# CPU column stays 0.
case $1 in *:*) fam=ip6 ;; *) fam=ip ;; esac
ip=$1; rounds=${2:-5}; dev=${3:-lan1}
d=${R3G_DIR:-/sys/kernel/debug/r3g_hnat}
[ -n "$ip" ] && [ -r "$d/status" ] || { echo "usage: $0 <client IP> [rounds] [port], mtkhnat loaded"; exit 2; }

# cpu bytes, port bytes, cpu packets, port unicast packets
snap() {
	if [ -e "/sys/class/net/$dev/phy80211" ]; then
		echo 0 $(cat "/sys/class/net/$dev/statistics/tx_bytes") 0 $(($(stat wifi_tx) + $(stat wifi_up_tx)))
		return
	fi
	ethtool -S "$dev" | awk '$1=="tx_bytes:"{a=$2} $1=="TxBytes:"{b=$2}
		$1=="tx_packets:"{c=$2} $1=="TxUnicast:"{e=$2} END{print a,b,c,e}'
}
stat() { awk -v k="$1" '$1==k{print $2}' "$d/status"; }
unblock() {
	for h in $(nft -a list chain inet fw4 forward | sed -n 's/.*r3g-test.*# handle \([0-9]*\).*/\1/p'); do
		nft delete rule inet fw4 forward handle "$h"
	done
}
trap unblock EXIT
trap 'exit 1' INT TERM HUP

n=0; leaked=0; valid=0
while [ $n -lt "$rounds" ]; do
	n=$((n + 1)); i=0
	# Wait for the client's download to be bound again.
	while ! grep -q "nat .*>$ip:" "$d/bindings"; do
		i=$((i + 1)); [ $i -gt 30 ] && { echo "round $n: nothing bound to $ip, is it downloading?"; exit 1; }
		sleep 1
	done
	sleep 2
	set -- $(snap); a=$1 b=$2 c=$4; sleep 2; set -- $(snap)
	cpu=$((($1 - a) / 2048)); port=$((($2 - b) / 2048)); fast=$(($4 - c))
	r0=$(stat revoked)
	printf 'insert rule inet fw4 forward %s daddr %s counter drop comment "r3g-test"\ninsert rule inet fw4 forward %s saddr %s counter drop comment "r3g-test"\n' $fam "$ip" $fam "$ip" | nft -f - || exit 1
	set -- $(snap); a=$3 b=$4; sleep 2; set -- $(snap)
	hw=$((($4 - b) - ($3 - a)))
	act=$(grep -c "[ >]$ip:" "$d/bindings")
	hit=$(nft list chain inet fw4 forward | sed -n "s/.*daddr $ip counter packets \([0-9]*\).*r3g-test.*/\1/p")
	unblock
	echo "round $n: before cpu ${cpu}KiB/s port ${port}KiB/s | blocked: hw packets $hw, bound $act, dropped by rule ${hit:-0}, revoked +$(($(stat revoked) - r0)), quarantined $(stat quarantined)"
	# Only a round with hardware traffic before and arriving packets after proves anything.
	[ $port -gt $((cpu * 2 + 100)) ] && [ $fast -gt 100 ] && [ "${hit:-0}" -gt 0 ] && valid=$((valid + 1))
	{ [ $hw -gt 5 ] || [ "$act" != 0 ]; } && leaked=$((leaked + 1))
done
echo "rounds $n, valid $valid, suspicious $leaked"
