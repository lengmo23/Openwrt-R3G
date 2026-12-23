# R3G 初代 LEDE 实验构建

本分支基于 migration/openwrt-25.12.7 的 c6696e05647ca87ab92797301df5d5b9467a5012。仅使用 .github/workflows/lede.yaml 和 config/lede。继承的 Openwrt 和 ImmortalWrt 文件不参与编译。推送触发全新构建，仅上传 Actions artifact。

[LEDE 源码](https://github.com/coolsnowwolf/lede/tree/c6e446b1748d505114cf51b7d734ffcb81a0bc18) 使用 Linux 6.18。四个 feed 见 feeds.conf。为保留 iPhone 配对和 USB 热插拔，替换为 openwrt/packages 68f46d5b72031fee03fb43cce1ec09899c4e7dc2 的 usbmuxd、libimobiledevice、glue、libusbmuxd、libplist。Android 和 iPhone 接入后手动配置 DHCP WAN。required.txt 列出强制要求，另查 unresolved.txt 与 manifest 核对其他包，尤其是 luci-app-socat、trojan-plus 及代理选项。

同一官方提交提供 libtatsu 1.0.5、libplist 2.7.0、libimobiledevice-glue 1.3.2 和 libusbmuxd 2.1.1。libimobiledevice-utils 依赖 libtatsu，后者使用 libplist 和 LEDE 的 libcurl。构建前检查这些依赖是否已选中。

AdGuardHome 单独选择主程序和 LuCI。socat 命令行不含 LuCI 管理页。当前 feeds 没有 trojan-plus。iptables 和 ip6tables 为 legacy 版本，不能代替两个 nft 前端，firewall4 独立使用 nftables。

## 硬件和网络

仅 ramips/mt7621 的 xiaomi_mi-router-3g。ramips-switch.sh 和 02_network 将 LAN1、LAN2 接到 3、2，WAN 接到 1，CPU 为 6t@eth0。DTS 的 HNAT 接口为 eth0.1 和 eth0.2。mt76 使用 factory 偏移 0 和 0x8000。保留 NAND 128 MiB 原布局，kernel_stock 位于 0x200000，kernel 位于 0x600000，各 4 MiB，UBI 从 0xa00000 开始，长度 0x7580000。上游 nand 模板继承 dsa-migration 兼容提示，保持原有检查。不要跨拓扑保留配置或强刷。

原生 kmod-mediatek-hnat 自动探测 mtkhnat，驱动 probe 启动 HNAT V1 和 hooks。此路径独立于 nft flowtable。上游 firewall4 补丁默认打开软件和硬件流卸载及 IPv4 fullcone，IPv6 fullcone 关闭。模式 1 为启用伪装的区域生成 nft fullcone 规则，运行检查失败时回退。实验构建将这些开关全部置零，保留 nft-fullcone 模块。模块存在不证明加速命中或 NAT1 成立。

上游 30-mt7621-hnat.conf 对整个网络命名空间设置 tcp_be_liberal=1，放宽 TCP 窗口检查。实验恢复为 0，减少接受异常报文的风险。硬件转发使 conntrack 可能漏看报文，严格检查可能导致 TCP 吞吐下降，见上游 README.tx180x-uboot-mod.md 的其他机型记录。R3G 尚需独立验证。

## 首次使用

出厂 LAN 192.168.5.1，root 来自 Actions Secret R3G_PASSWORD。沿用 mac80211 的双频 LAN 开放 AP 生成逻辑，仅修改出厂 LAN 回退值，不写入已有无线配置。WAN 输入保持拒绝。仅在隔离环境调试，立即修改 root 密码并为双频设置加密密码。固件含初始密码哈希，谨慎保管。

CI 检查内核、模块、配对组件、manifest、uImage、UBI、sysupgrade tar、SquashFS 及 SHA256SUMS。initramfs 只供 RAM 启动。未经实机验证，不发布 Release。
