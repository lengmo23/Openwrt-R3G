# R3G MTK SDK experiment — compatibility preflight

The sections are in chronological order. The current state is "Vendor-owned
plain IPv4 path" plus the last section, "Full firmware and forwarding
acceleration", which replaces the bench image. Earlier statements that the
native driver always owns the PPE describe earlier revisions.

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
compile a kernel module or publish a firmware. The original experiment was
a preflight, and its logs are diagnostic only.

## Remaining integration work

Analyze the NETSYS V1 HNAT dependencies and port the minimal Ethernet/netdevice
interfaces without importing NETSYS V2/V3 or replacing the DSA stack.
First validate compilation against the exact MIPS 6.12 kernel with native PPE
ownership explicitly separated. Preserve ordinary routing when acceleration
is not available. Only after the module builds, determine device-tree mapping,
boot/DSA safety and coexistence with firewall4 Full Cone NAT and mt76.
The vendor Wi-Fi source, licensing and kernel compatibility are a separate
gate; do not load old binary modules or publish unverified firmware.

## Direct wired path probe

The first probe used gcc and gcc-mipsel-linux-gnu. It checks pinned
declarations extracted from SDK hnat.h and upstream Linux netdevice.h,
runs host tests and compiles a standalone little-endian MIPS32r2 object.
The object is discarded. This checks neither a complete kernel ABI nor a
working module. The original failed patch replay remains reproducible manually.

SDK patches 999-hnat-03 through 08 introduce the old path API and VLAN,
bridge, PPPoE, DSA and macvlan support. Linux 6.12 net/dsa/user.c already
returns the user port and advances to the conduit in dsa_user_fill_forward_path.
The first test covered the direct DSA to Ethernet case from 07. A zero result
must leave the packet in software. Bridge and tagged paths need separate
handling before ordinary br-lan traffic can be accelerated. No hooks are
registered. Native PPE remains the sole owner. The SDK reset notifier
(MTK_FE_RESET_NAT_DONE) and RX skb entry, reason and PPE metadata still
need a coordinated lifetime across DMA reset and buffer reuse.

[Historical R3G DTS](https://github.com/padavanonly/immortalwrt/blob/edd25462a13ab1fde900869b4d1464601d857dc3/target/linux/ramips/dts/mt7621_xiaomi_mi-router-3g.dts#L98-L117)
removes switch0 compatibility, uses gsw and maps eth1/eth0 to WAN/LAN.
That 5.10 swconfig topology cannot supply this board's current DSA mapping.
Its [eqos script](https://github.com/padavanonly/immortalwrt/blob/edd25462a13ab1fde900869b4d1464601d857dc3/package/emortal/luci-app-eqos-mtk/root/usr/sbin/eqos)
depends on vendor debugfs QDMA queues, hnat_setting, iptables DSCP and
IPv6 packet marks. Verify queue semantics and firewall4 mark ownership
before adding a UI. Keep software and hardware flow offload disabled in
any future SDK runtime test, and exclude native PPE initialization first.

## Kernel compilation experiment

The current job builds the clean OpenWrt toolchain and R3G kernel with the
migration config and Full Cone overlay. It then builds adapter.ko against
the generated kernel and attempts all six objects from the pinned vendor
Makefile with Kbuild keep-going enabled. Only diagnostics are uploaded.
No modules are installed, no firmware is assembled and no runtime hardware
access is enabled. An SDK failure leaves the workflow red.

The host tests now accept an untagged bridge path only for LAN 2/3.
The V1 source port occupies bits 19–21. Bit 22 is RX_DMA_SPECIAL_TAG,
not part of the SDK's four-bit sport value. The RX record is a private
snapshot, never a write into skb headroom. Its epoch must be checked
again under serialization before committing an entry.

The reset gate is an isolated model. Real integration must quiesce before
mtk_prepare_for_reset, drain in-flight operations, and resume only after
verified hardware and table reinitialization. The SDK uses a vendor
MTK_FE_RESET_NAT_DONE event for hnat_warm_init. Native mtk_pending_work
does not provide it. Never fabricate the event or enable both owners.
The adapter has no packet hooks or reset notifier and does not link to
the vendor module. Passing its tests does not establish working HNAT.

## MT7621-only SDK changes after run 51346031948

The adapter built as MIPS32r2. The six vendor translation units emitted
28 errors. Apply mt7621-v1.patch only to the pinned temporary SDK copy.
Keep the V1.1 wired IB2 format and single PPE. V1 has a three-bit packet
type, so IPv6 HNAPT/HNAT types 10/11 cannot occur. The V1.1 data has no
wireless DMA or multicast offload. Do not use V3 NPU destinations, extra
PPE ports, or V3 flow-check interrupts. Use the native queue count and
retain MTK DSA tagging. Vendor QDMA debugfs links are unavailable.

A stock Ethernet owner must reject SDK probe before any FE writes, even
during initialization. Early failure must not touch unmapped registers.
This guard does not establish a runtime handoff. The reset event case is
still mandatory. Conditional header inclusion lets the compiler report
missing event and path interfaces together without inventing an event ID.
Never install the experimental objects. Real integration still needs
a synchronized reset contract and packet path conversion.

## Linux 6.12 wired path and reset experiment after 51361475422

The SDK module and adapter now share port.h. The module translates
dev_fill_forward_path results under RCU and accepts direct wired DSA
egress. Bridge FDB checks require a known untagged LAN destination.
Other virtual paths, MAP-E port rewrite and unsupported tunnel traffic
must stay in software. No vendor net_device_ops slots are added.
Mark-based HQoS remains. Per-port queue mode returns EOPNOTSUPP because
the native MAC has no vendor queue ranks. V1.1 lacks per-flow MIBs.

The experimental kernel publishes a blocking FE reset notification under
RTNL before reset and after successful hardware reinitialization, before
DMA restart. The SDK listener quiesces hooks and invokes warm init.
The stock PPE ownership veto remains mandatory. No SDK probe, datapath
or reset sequence has been validated on hardware. Do not deploy this
kernel or its modules. RX metadata transfer is still a separate test.

## Passive RX to postrouting diagnostic

Run 51378187064 linked adapter.ko and mtkhnat.ko for MIPS32r2. The new
r3g_watch.ko is an independent, opt-in observer. CI only compiles it.
It never registers an SDK hardware owner, writes FOE entries, changes
firewall verdicts or enables flow offload. The native owner stays active.

The experimental kernel adds an skb extension and must be rebuilt with
all dependent modules. Never mix these objects with a stock kernel.
The RX tap is gated by observer registration, V1 DSA metadata and the
unbind rate threshold. RXD4 describes the GMAC, the stripped DSA tag
identifies the physical ingress port. The module reads SDK V1 fields
individually and never overlays skb headroom. Reset marks the epoch odd
until FE and notifier recovery succeed. A missing snapshot or changed
epoch cannot qualify. No flow index is dereferenced.

At IPv4 postrouting the observer counts a restricted set of confirmed,
assured flows between WAN and LAN using existing ARP records and the
kernel forwarding path. All outcomes return NF_ACCEPT to the next hook.
The counts can include clones and cannot authorize binding or establish
firewall compatibility. Untagged hardware metadata, GRO behavior and
reset races still require hardware testing. Future binding requires
explicit firewall authorization, revocation, and exclusive PPE ownership.

## Native flow lifetime audit

Run 51390384864 linked adapter, mtkhnat and r3g_watch for MIPS32r2.
It exported the RX epoch, user count and blocking reset chain. No
runtime events were observed on a router.

The next diagnostic adds r3g_lifecycle.ko. Under the native flow mutex,
a passive event follows successful IPv4 TCP/UDP installation for one
MTK DSA port. The event excludes Wi-Fi, VLAN and PPPoE actions. Revoke
precedes native removal. Classifier events may originate from tc as
well as nftables and cannot independently authorize SDK forwarding.

The listener checks the two IPv4 tuples against the SDK V1.1 layout.
No pointers survive the callback. A bounded cookie table rejects
duplicates and collisions. Link changes invalidate the generation,
retaining its reset bit. Reset and module removal flush all slots.
No packet is redirected and no SDK table is programmed. The diagnostic
does not assert that a hardware bind happened. Only build logs ship.

Before switching ownership, use isolated R3G hardware to verify the
ingress port, direction, postrouting NAT tuples, cookie revocation on
firewall reload, link changes, reset under load and module unload.
Check blocked flows stay blocked and counters balance across all events.
The observer counters alone cannot correlate packets to authorized flows.
A production handoff still needs explicit rule provenance, exclusive
PPE initialization and tested failure recovery.

## V1 index validation and hardware gate

Only the native PPE owns DMA. No SDK platform device or firmware is produced.
The native flow hash table resolves the cookie to a live entry. Under ppe_lock,
the actual RX commit stamps that entry with a 64-bit serial. An RX extension
is required for tracking. A missing snapshot never changes native decisions.
The observer records the index, cookie, serial and reset epoch. The lock order
is native flow mutex (where applicable), ppe_lock, then observer slot_lock.
Callbacks cannot sleep, enter the driver, or write the PPE. CLEAR counts a
native invalidation and cache-clear request, never a hardware acknowledgement.
LOST covers disassociation without such a request. Reset and link events
invalidate observations. This map cannot authorize writes into a vendor table.

SDK V1 wired candidate selection takes index and reason from SKB_EXT_R3G_RX.
Other SDK flags, alternate paths and callbacks still assume vendor headroom.
The probe veto is mandatory. The quarantine patch blocks forwarding re-enable
and retains coherent memory after a reported busy/cache failure. It cannot
prove the timing of a successful CAH_X_MODE pulse or make SDK activation safe.

### Reproduction and stop criteria

1. In a fresh pinned OpenWrt tree with feeds resolved, run early.py with an
   empty cache directory and the resolved .config as arguments. Apply
   compile-order.patch and the four 999 patches as in OP251207-MTK.yaml.
   Inspect preflight.log, target-linux-compile.log, kbuild.log and both
   symbol logs. Require a single clean toolchain and kernel build.
2. On a separately authorized recovery-capable R3G, use serial console and
   RAM boot with the matching kernel and passive modules only. Establish
   software forwarding and firewall deny baselines before native offload.
   Compare WAN port 1 against LAN 2 and 3 in each direction with TCP and UDP.
3. Correlate conntrack destruction and nft flowtable removal with the native
   clear path and capture packets on both sides. Reuse tuples and indices
   under load. Check observer unload counters. Exercise link flap, bridge
   membership changes and FE reset. Reject stale epochs and wrong serials.
   PPPoE, VLAN and Wi-Fi remain outside SDK scope.
4. Superseded for bench use by the section below. For any image meant for
   daily use it still holds: no SDK ownership until the V1 cache-drain
   completion condition and DMA quiescence have been measured. An
   exclusive backend must receive native-equivalent flowtable
   replace/destroy/stats operations and own its own mapping. Never replay
   a native slot into that backend. Test busy timeout with learning stopped,
   GMAC back on PDMA, no DMA reuse and no packets forwarded after revocation.

## Vendor-owned plain IPv4 path

Status: first run on an R3G on 2026-12-24, image from commit c0f6192 (run
51429153252). Bench use only.

- WAN DHCP, LAN lan1, plain IPv4: TCP and UDP flows bound in both directions and
  their hardware timestamps advanced. During a download the switch port sent
  about 77 MiB/s while the CPU sent less than 1 KiB/s on it.
- `revoke-test.sh`, 5 rounds: after an nftables drop rule for the client, 530 to
  636 packets per round reached the rule and 0 unicast packets left the port
  outside the CPU path in the following 2 s. No quarantine.
- The same with 100 rounds: 100 valid, 0 suspicious, no quarantine. The counters
  agree: 105 rounds of 3 commits are 315 flushes and epoch 632, and 761 bound
  minus 758 revoked leaves the 3 active entries.
- One module unload and reload during a download: unloaded, forwarding ran on the
  CPU at 25 to 27 % sirq; reloaded, 6 flows bound again at 0 % sirq, GDM1 back on
  the PPE, no hold or quarantine, no kernel error. Throughput was not noted.

Not covered yet: the 1000 rounds of the plan, a packet capture, constant-rate UDP (TCP backs off
after the drop), the instant between commit and the first counter read, link
changes, conntrack deletion, FE reset, repeated module reloads and long runs.

### Ownership

`dts-owner.patch` adds one `mediatek,mtk-hnat_v1` node. `mtk_probe()` sees it
before it maps a register and leaves the PPE alone for the whole boot
(`offload_version = 0`, `ppe_num = 0`, `r3g_vendor_ppe = true`). The vendor
probe requires that flag. There is no runtime switch. Without the module,
GMAC1 stays on PDMA and all traffic is routed in software. Native hardware
flow offload returns EOPNOTSUPP on this kernel, so leave the firewall4
flow offloading options off.

### Datapath

The vendor hooks, debugfs, API, roaming and teardown paths expect skb headroom
metadata that this Ethernet driver never writes. They are not registered.
`r3g_bind.c` adds one IPv4 POSTROUTING hook at the last priority. It binds only
TCP/UDP between WAN (port 1) and LAN (ports 2, 3), untagged, no PPPoE, with

- an RX snapshot of the current epoch and reason "unbind rate reached",
- an assured, established conntrack without helper, mark, zone, sequence
  adjustment or software offload, and headers equal to its reverse tuple,
- a unicast route without xfrm or tunnel, sufficient MTU, a valid neighbour,
- a DSA egress port, and an UNBIND slot whose five-tuple is the same flow.

Everything else keeps the software path. The entry encoding is compared bit by
bit with the native 6.12 V1 encoder. The one difference is the port accounting
group: 0x3f as in the MT7621 vendor driver, 0x1f in the native one.

### WAN to Wi-Fi (not run on hardware yet)

MT7621 has no DMA path from the PPE to the radios (`whnat` is false in the SDK),
so the CPU still sends every Wi-Fi frame. What moves to the PPE is NAT, routing
and the firewall lookup. No vendor Wi-Fi driver is involved: the radios run mt76.

A flow from WAN to a "wlan" netdev, bridged on br-lan or routed, binds with PSE
port 0 (PDMA) and VLAN 2, the encoding the SDK uses for one GMAC without WDMA.
`999-zzzzz-r3g-wifi.patch` hands frames with reason "bound, forced to CPU" to
`r3g_wifi_rx()` before `eth_type_trans()`. The frame goes to the AP only if its
slot has a live binding and its MAC, addresses, protocol and ports are what that
binding translates to. Anything else is dropped. A revoked Wi-Fi flow therefore
stops even if a cache pulse had no effect, unlike a wired one.

Unproven assumptions: the PPE translates frames for port 0, reports reason 0x16
with the slot index, and RX DMA removes the VLAN (an in-line tag is handled too).
`status` shows the first returned frame as `wifi_first` (rxd2, rxd3, rxd4, 24
bytes). If no usable frame ever returns, the module clears its `wifi` parameter
and Wi-Fi goes back to software. The switch also works by hand, within a second:
`echo 0 > /sys/module/mtkhnat/parameters/wifi`.

Frames skip GRO on this path, so the gain has to be measured, not assumed.

### Wi-Fi to WAN (not run on hardware yet)

Only TCP and UDP flows whose download direction is already bound to an AP. Once
a second one packet per flow is marked in prerouting and passes the ruleset.
Postrouting then writes the bound entry itself, because the PPE never saw the
flow. `r3g_hash()` finds the slot; `v1_test.c` checks it against six slots read
on an R3G, one of which sat in the second way.

Later frames of that flow leave the stack in prerouting. They go to eth0 with
VLAN tag 0x1008, and `mtk_tx_set_dma_desc_v1()` sends frames with that tag to PSE
port 4 (PPE), as the MT7621 vendor driver does. Until the PPE stamped a hit it
gets copies only, at most ten a second, and the originals stay in software.
Fraglist GSO packets cannot be copied and are neither probed nor counted. Four
flows without any hit clear `wifi_up`. TCP segments and ACKs seen before always
take the software path, so frames lost behind the PPE slow a connection down but
do not stall it. UDP has no such check.

GMAC1 on PDMA does not stop these frames. Revocation therefore first stops
feeding the flow. If a frame still in the ring refreshes the entry, wired input
stays off (`hold` 8) and the entry is erased again 20 ms later.

Unproven assumptions: PSE port 4 accepts QDMA frames with this tag, a bound entry
removes the tag, and checksum offload and TSO work through the PPE. Off by
default: on hardware it did not speed up downloads. Switch:
`echo 1 > /sys/module/mtkhnat/parameters/wifi_up`.

### PPPoE on wan (not run on hardware yet)

IPv4 over one PPPoE session directly on `wan`, no VLAN and no multilink. The
entry carries the session ID and the peer MAC from `dev_fill_forward_path()`, as
the native driver encodes it. PPP scrubs skb extensions, so
`999-zzzzzz-r3g-ppp.patch` keeps the PPE slot of a received frame. The one second
scan compares session, peer and wan MAC; taking the PPP netdev down revokes at
once.

The PPE counts the DSA tag and the PPPoE header as two layers. The two layer
limit is set to 1492 bytes of IP, the native driver would let 1500 pass. Longer
frames go to the CPU. Sessions with a smaller MTU stay in software. The PPE does
not check the session ID of received frames.

### IPv6 (not run on hardware yet)

Routed TCP and UDP without extension headers, as IPV6_5T_ROUTE entries. V1 cannot
translate IPv6, so any NAT66 or prefix translation stays in software. Same hooks,
revocation and Wi-Fi handling as IPv4, also over PPPoE. `v1_test.c` compares
entries and slot hash with the native encoder; no IPv6 slot has been read on an
R3G yet. Link-local and multicast addresses are never bound.

### L2TP

Not possible on MT7621. A V1 entry has fields for DS-Lite and 6RD tunnels only, no
L2TP header, session or outer UDP port, and neither the LEDE MT7621 driver nor
the SDK mentions L2TP. These flows stay in software.

### Revocation

A binding pins its conntrack, route and neighbour. nftables commits and link,
bridge, address or MTU changes revoke all bindings before they return. The RX
epoch advances first, so packets that passed the old ruleset cannot bind.
Conntrack, route, neighbour and bridge FDB changes are found by a one second
scan. `r3g_erase()` moves GMAC1 to PDMA, stops the table scan, waits for idle,
invalidates, pulses the cache, waits again and reads the entries back. Any
timeout or surviving entry leaves GMAC1 on PDMA until reboot and keeps the
DMA table allocated.

FE reset has three stages: 0 stops the feed and revokes everything, 1
reinitialises the engine, 2 restores the feed after DMA restarted, only if
stage 1 succeeded.

Register values that differ between the SDK and the MT7621 drivers follow the
MT7621 ones (LEDE c6e446b1 `mt7621-vendor/mtk_hnat` and native `mtk_ppe.c`):
FLOW_CFG bits 0-2 clear, IP_PROT_CHK all ones, no keepalive, no multicast
table, no CAH_DBG reads or line locking, no FE_GLO_CFG writes.

### Known limits

- V1 has no completion status for the cache pulse. `v1_test.c` shows that a
  pulse that silently does nothing cannot be detected. Bench test 5 decides.
- Rules changed through xtables-legacy, or removed because an nftables table
  owner exited, do not revoke. Use firewall4 only.
- Every nftables commit revokes everything, including dnsmasq or proxy nftset
  updates. Frequent updates cost throughput, not correctness.
- A deleted conntrack can keep forwarding for up to about one second.
- Conntrack accounting misses hardware packets. NAT66, VLAN and L2TP are
  not accelerated.

### Bench images

The workflow assembles `R3G-MTK-HNAT-BENCH` in the same clean build, after
the preflight, the targeted compile, the kernel and the module checks passed:

| File | Use |
| --- | --- |
| `initramfs-kernel.bin` | RAM boot only. Larger than the 4 MiB kernel partition, never write it to flash. |
| `squashfs-sysupgrade.bin` | `sysupgrade -n` from an OpenWrt with the same board name and layout. |
| `squashfs-kernel1.bin`, `squashfs-rootfs0.bin` | Both together from a recovery bootloader. |

The flash images exist for a bench router with a working recovery bootloader.
Recovery covers a bad flash, not the unproven V1 cache erase: until bench test 5
passed, do not use them as a gateway on a public network. Back up the factory
partition (radio calibration, MAC addresses) and the full flash first.

LAN is 192.168.5.1/24 with SSH, stock firewall with WAN rejecting input, iperf3,
tcpdump, conntrack and ethtool, plus Chinese LuCI including its firmware
upgrade page. No Full Cone or proxies. Both radios start as open APs "OpenWrt" on
LAN with country CN (`99-r3g-wifi`): set a key at once. The
initial root password comes from the `R3G_PASSWORD` secret. Change it after the
first login. `mtkhnat` is included but never loaded at boot, so a reboot always
returns to software forwarding.

### Bench plan (serial console and recovery at hand)

1. Boot. `lsmod` must not list mtkhnat. dmesg shows "PPE left to the vendor HNAT driver".
   Routing works, `flow_offloading` and `flow_offloading_hw` are 0.
2. `modprobe mtkhnat`. `/sys/kernel/debug/r3g_hnat/status` shows owner vendor, hold 0,
   quarantined 0, gdm1 low half 4444. Record all register values.
3. One TCP and one UDP flow per direction, LAN 2 and LAN 3. `bindings` lists
   them. During iperf3, softirq load drops and `rate_reached` stops growing.
   Capture on both sides: addresses, ports, checksums, TTL minus one, MACs.
4. Same with software routing only (module absent) as the reference.
5. `revoke-test.sh` automates the counter part of this. Under load, add an nft drop rule for the bound flow. Forwarding must stop
   at once and stay stopped. Repeat 1000 times with changing flows, and with
   `conntrack -D` (limit one second). One forwarded packet afterwards fails V1
   erasure, and this design with it.
6. Under load: pull each cable, move a client between LAN 2 and 3, take eth0
   down and up, change an IP address. No stale forwarding, traffic recovers.
7. Trigger an FE reset under load. The epoch ends even, the feed returns, new
   flows bind, no stall.
8. Wi-Fi client on 5 GHz, then 2.4 GHz: compare throughput and CPU with `wifi` 0
   and 1. With 1, `wifi_tx` grows, `wifi_bad` stays 0, `bindings` names the AP.
   Then `revoke-test.sh <client> 100 <AP netdev>`, and roam between the bands.
   First with `wifi_up` 0, then with 1: during an upload `bindings` shows
   from-wifi-probing, then from-wifi, and `wifi_up_tx` grows. Capture on the WAN
   side: no VLAN tag, correct checksums, segments within the MTU. A
   `wifi_up_repeat` near `wifi_up_tx` means the PPE loses frames.
9. PPPoE on wan, TCP and UDP both ways: `bindings` shows the session as `sid`.
   Record `mtu_drop`, `mtu_0_1` and `mtu_2_3`. Full size TCP must not raise
   softirq load; if it does, the PPE counts the frame length differently. From a
   LAN host `ping -M do -s 1472` must report "frag needed", and a bound UDP flow
   with 1500 byte packets must still arrive (fragmented). Redial: the old session
   ID never appears on the wire again.
10. IPv6 on wan and on PPPoE, LAN 2, LAN 3 and Wi-Fi: `bindings` lists the
   addresses, softirq load drops. Hop limit minus one, checksum unchanged. Then
   `revoke-test.sh <IPv6 address>`, and change the delegated prefix.
11. Unload and reload the module under load. Then 24 h mixed traffic.
   `quarantined` must stay 0. Any "PPE disabled until reboot" is a stop.

## Overclocked images (never run on hardware)

Each run builds three images from one source: stock 880 MHz (`BENCH`) and, as
separate artifacts with the frequency in every file name, 1000 MHz (`OC1000`) and
1100 MHz (`OC1100`). Only `cpu-overclock.patch` differs.

- Before any clock is registered, the boot CPU changes the PLL feedback divider
  43 -> 49 or 54 and waits 100 us. Anything but the stock setup (40 MHz crystal,
  prediv 1, fbdiv 43) is left alone and logged. Check with
  `dmesg | grep 'r3g: CPU'`.
- 1000 MHz is Padavan's K2P template value (0x312) and the value in older R3G
  patches. 1100 MHz (0x362) has less evidence. Not every chip reaches either.
- The bus clock is a quarter of the CPU clock, so SPI and GDMA speed up too. The
  voltage is not raised. Risks: no boot, hangs under load, silent data or flash
  corruption, more heat. Back up EEPROM and flash first.
- Going back: the bootloader is not changed and sets the PLL itself. Cut the power,
  enter Breed and flash the stock kernel1 and rootfs0. If the system is stable,
  sysupgrade to the stock image without keeping settings also works.
- Test HNAT on the stock image first. Then start at 1000 MHz and run an hour of
  traffic and CPU load before trusting it.

## Full firmware and forwarding acceleration

The workflow builds the package set of the 25.12.7 firmware (`bbd54d1`), with
Full Cone NAT (IPv4, and IPv6 with NAT66) available and off, iPhone pairing tools, and the HNAT module. Two
images: 880 MHz and 1100 MHz. No 1000 MHz image and no initramfs any more.

LuCI, Network > Firewall, "Forwarding acceleration" replaces the flow offloading
selector. `/etc/config/r3g_accel` stores it and `/etc/init.d/r3g-accel` applies it:

| `mode` | Forwarding |
|---|---|
| `standard` | plain software path |
| `software` (default) | nftables flowtable |
| `mtk` | `mtkhnat`; options `wifi` (on) and `wifi_up` (off) |
| `official` | the native driver, hardware flowtable; after a reboot, wired only |

- The service owns `flow_offloading` and `flow_offloading_hw` in the firewall
  config. Both are 0 before `mtkhnat` loads, because it skips connections that a
  flowtable took over.
- It loads `mtkhnat` once eth0 is up, also at boot. Before that it writes
  `/etc/r3g-accel.pending`, and removes it after five minutes or an orderly
  shutdown. A boot that finds the file switches to `software` and LuCI says so.
  Cutting the power within those five minutes looks the same. A crash later than
  that is not caught.
- `ubus call r3g_accel status` reports what forwards packets now.
- There is one PPE. Each boot starts with it reserved for `mtkhnat`. For `official`,
  the service closes eth0 before the network starts and writes `native` to
  `/sys/devices/platform/1e100000.ethernet/r3g_ppe` (`999-zzzzzzz-r3g-native.patch`).
  The Ethernet driver then sets the PPE up as its probe would have. It refuses
  while a port is open or after `mtkhnat` was loaded, and `mtkhnat` refuses
  afterwards. Neither side gives it back before a reboot. If the takeover fails,
  forwarding stays in software. The bootloader and flash layout are not involved.

On hardware so far (1100 MHz bench image, module loaded by hand): wired download
about 900 Mbit/s with an idle CPU; 5 GHz download about 390 to 470 Mbit/s with
less CPU load than without. Not tested: upload, PPPoE, long runs, the service
and the native takeover above, and HNAT together with Full Cone NAT or the proxies.
