# R3G MTK SDK experiment — compatibility preflight

This branch is isolated from the verified OpenWrt 25.12.7 + Full Cone NAT build
(`bbd54d19c8ea358c8e272ce693c67131b11b218f`). No MTK firmware has been produced.
The verified baseline remains available on `migration/openwrt-25.12.7`.

## Source and initial findings

- R3G (first generation): ramips/mt7621, MT7603E and MT7612E. Device tree uses
  MT7530 DSA, WAN port 1 and LAN ports 2/3. The upstream Ethernet driver already
  initializes one PPE with offload version 1.
- [MediaTek SDK 6.12 pinned source](https://github.com/mediatek/mtk-openwrt-feeds/tree/73cec6695fab17032a668a0b12fe536d83dfcaa2):
  the HNAT package is restricted to TARGET_mediatek, but its Kconfig lists MT7621
  and its driver still includes HNAT V1.1 (NETSYS V1). That is a potential source
  path, not proof that the 6.12 SDK supports the ramips R3G board.
- A target-file replay of OpenWrt 25.12.7's generic backport, pending, hack and
  ramips patches touching MediaTek Ethernet and netdevice headers completed
  without patch errors on Linux 6.12.122. The SDK's
  `999-eth-91-mtk_eth_soc-add-mtkhnat-driver-support.patch` then failed 10 of
  11 hunks in `mtk_eth_soc.c` with fuzz disabled. It assumes a different vendor
  Ethernet driver (reset/debug support and newer NPU/RX descriptors).
- HNAT source uses `ndo_flow_offload_check` and includes `mtk_eth_reset.h`,
  which do not exist in the target's standard Ethernet/netdevice interfaces.
  The vendor patch also disables native PPE setup and reset: do not enable both
  implementations over the same hardware.
- [Historical MT7621 HNAT V1.1](https://github.com/sirntar/mtk-openwrt-feeds/tree/6dd2c8e025be0b36022a6c1ff287e24a69167289)
  and [packet-drop fix](https://github.com/sirntar/mtk-openwrt-feeds/commit/7dfaadab09d23b81a30785f6ddf61dcb27fdad32)
  target Linux 5.4. They are behavioral references, not drop-in modules for 6.12.
- The SDK's modern Wi-Fi target is not the R3G chipset. Do not substitute
  MT7615 for MT7612E. No vendor Wi-Fi module is included.

## Reproduce the gate

`python3 config/Openwrt/mtk-sdk/preflight.py` fetches pinned source files,
applies only relevant target diffs in a temporary directory, and dry-runs the
vendor Ethernet patch without fuzz. It exits nonzero for incompatibility;
it does not execute downloaded vendor scripts, change the original firmware,
compile a kernel module or publish a firmware. The experimental workflow is
intentionally a preflight, and its logs are diagnostic only.

## Next technical gate

Analyze the NETSYS V1 HNAT dependencies and port the minimal Ethernet/netdevice
interfaces without importing NETSYS V2/V3 or replacing the DSA stack.
First validate compilation against the exact MIPS 6.12 kernel with native PPE
ownership explicitly separated. Preserve ordinary routing when acceleration
is not available. Only after the module builds, determine device-tree mapping,
boot/DSA safety and coexistence with firewall4 Full Cone NAT and mt76.
The vendor Wi-Fi source, licensing and kernel compatibility are a separate
gate; do not load old binary modules or publish unverified firmware.
