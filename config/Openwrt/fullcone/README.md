# Full Cone NAT test port for OpenWrt 25.12.7

This is an opt-in IPv4 UDP Full Cone NAT port for the standard `wan` masquerading zone; it does not turn on Full Cone NAT for other zones or zones with source/destination masquerade restrictions. A separate option, `fullcone6`, does the same for IPv6 UDP and only acts while `masq6` (NAT66) is on for `wan`. Both are off by default. The kernel module alone is not sufficient: libnftnl, nftables, firewall4 and LuCI must agree.

Sources:
- [ImmortalWrt v25.12.2](https://github.com/immortalwrt/immortalwrt/tree/v25.12.2): fullconenat-nft recipe and kernel 6.12 compatibility patch, libnftnl and nftables expression patches.
- [Conntrack notifier chains](https://github.com/immortalwrt/immortalwrt/commit/ae5a064f132b6476d1094fbb7fe2066db272c7d4): avoids known interference between fullcone and ctnetlink (issue #2496).
- [nft-fullcone](https://github.com/fullcone-nat-nftables/nft-fullcone/tree/07d93b626ce5ea885cd16f9ab07fac3213c355d9): fixed source and hash from original recipe.
- Adapted firewall4 rule assembly and LuCI settings for this firmware; original firewall defaults unchanged.

Use LuCI firewall General Settings to opt in. Full Cone NAT makes an existing UDP mapping reachable from other remote peers; do not enable indiscriminately. Test actual WAN/LAN, STUN, restricted masquerade, nft rule loading, conntrack accounting, IPv6, offload and P2P on a spare router before deploying. Compile success alone does not verify runtime behavior. Hardware flow offloading remains a separate setting and is not changed by this port.
