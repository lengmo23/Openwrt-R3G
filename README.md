# R3G 初代 LEDE 实验构建

本分支基于 migration/openwrt-25.12.7 的 c6696e05647ca87ab92797301df5d5b9467a5012。仅使用 .github/workflows/lede.yaml 和 config/lede。继承的 Openwrt 和 ImmortalWrt 文件不参与编译。推送触发全新构建，仅上传 Actions artifact。

[LEDE 源码](https://github.com/coolsnowwolf/lede/tree/c6e446b1748d505114cf51b7d734ffcb81a0bc18) 使用 Linux 6.18。四个 feed 见 feeds.conf。为保留 iPhone 配对和 USB 热插拔，替换为 openwrt/packages 68f46d5b72031fee03fb43cce1ec09899c4e7dc2 的 usbmuxd、libimobiledevice、glue、libusbmuxd、libplist。Android 和 iPhone 接入后手动配置 DHCP WAN。required.txt 列出强制要求，另查 unresolved.txt 与 manifest 核对其他包，尤其是 luci-app-socat、trojan-plus 及代理选项。

同一官方提交提供 libtatsu 1.0.5、libplist 2.7.0、libimobiledevice-glue 1.3.2 和 libusbmuxd 2.1.1。libimobiledevice-utils 依赖 libtatsu，后者使用 libplist 和 LEDE 的 libcurl。构建前检查这些依赖是否已选中。

AdGuardHome 的 LuCI 页面改用 [MinimaxFlora/luci-app-adguardhome](https://github.com/MinimaxFlora/luci-app-adguardhome) 1.1.3，固定 1f4aeb655ec865c1c1ba6757d9bf396c2861aec1，由 adguardhome/apply.sh 接入。按维护者要求保留原版功能和在线更新方式，仅把 AdGuardHome 的默认用户名和密码设为 root / root。主程序仍来自 feed，去掉其自带的服务，避免两个服务争用。默认不启用，首次使用应立即修改密码。HTTPS 统一用 luci-ssl-openssl，避免两个 libustream 后端争用同一文件。仅从 kenzok8/small-package 的 2d75cb64aafb9ccd9ceba424d9aea3021255af83 引入 luci-app-socat 和 trojan-plus。LEDE 的 Boost 1.81 提供 boost-system。为 LEDE 自带的 iptables 1.8.7 补回 IPTABLES_NFTABLES 开关，添加两个带 -nft 后缀的命令和 kmod-nft-compat，保留原有命令。firewall4 独立使用 nftables。

CI 检查 defconfig、缺失依赖和 TLS 冲突，再下载源码、准备内核并核对实际配置和 HNAT 模块。先应用 firewall4、iptables 补丁并交叉编译配对组件、iptables 和 trojan-plus，通过后在同一个工作目录继续 world。未通过预检的任务不上传固件。

## 硬件和网络

仅 ramips/mt7621 的 xiaomi_mi-router-3g。ramips-switch.sh 和 02_network 将 LAN1、LAN2 接到 3、2，WAN 接到 1，CPU 为 6t@eth0。DTS 的 HNAT 接口为 eth0.1 和 eth0.2。mt76 使用 factory 偏移 0 和 0x8000。保留 NAND 128 MiB 原布局，kernel_stock 位于 0x200000，kernel 位于 0x600000，各 4 MiB，UBI 从 0xa00000 开始，长度 0x7580000。上游 nand 模板继承 dsa-migration 兼容提示，保持原有检查。不要跨拓扑保留配置或强刷。

原生 kmod-mediatek-hnat 自动探测 mtkhnat，驱动 probe 启动 HNAT V1 和 hooks。此路径独立于 nft flowtable。上游 firewall4 补丁默认打开软件和硬件流卸载及 IPv4 fullcone，IPv6 fullcone 关闭。模式 1 为启用伪装的区域生成 nft fullcone 规则，运行检查失败时回退。实验构建将这些开关全部置零，保留 nft-fullcone 模块。模块存在不证明加速命中或 NAT1 成立。

厂商 Wi-Fi 的上行包原本由 HNAT 经 mtketh-ppd（eth0）送入 PPE 再收回。R3G 使用 swconfig，桥中只有 eth0.1，这些包收不回来，手机能连上但打不开网页。2026-12-24 实机对比：原设置 10 秒只向手机发出 29 个包，跳过后 18 秒发出 8077 个包，下行仍有 BIND 条目。prepare.sh 在 R3G 设备树中把 mtketh-ppd 设为不存在的 none，上行改由 CPU 转发。

HNAT 固定开启，防火墙页面的“路由/NAT 卸载”只读显示 MediaTek HNAT，不写入配置。上游页面的 MediaTek HNAT 选项写入 flow_offloading=3，而 firewall4 只接受 0 和 1，会导致规则全部不加载。99-r3g-hnat 在刷机后首次启动时将该值归零。

Argon 主题固定为 3.2.3，替换 LEDE feed 中 2025-07 的 2.4.3，后者与现行 LuCI 版面不匹配。新版自带设置页，因此移除 luci-app-argon-config。全新安装默认使用 Argon，保留配置升级时沿用原来的主题。

保留上游 30-mt7621-hnat.conf 的 tcp_be_liberal=1。2026-12-24 在 R3G 上实测，设为 0 时 HNAT 连接的后续报文被判为 INVALID 并丢弃，网页卡顿，改为 1 后丢弃停止。

厂商以太网驱动未取到 factory 中的 MAC，每次启动随机生成。99-r3g-hnat 从 factory 0xe006 和 0xe000 读取地址，写入 br-lan 和 eth0.2。

本分支固件将 CPU 从 880 MHz 超频到 1100 MHz，overclock.patch 与 experimental/lede-mt7621-oc 相同。内核在注册时钟前改写 CPU PLL，仅当引导程序留下标准的 880 MHz 设置时生效，否则保持原频并打印警告。不改引导程序，刷回 880 MHz 固件即恢复。880 MHz 版见提交 7260424。1100 MHz 与厂商 Wi-Fi 的组合未经实机验证，不稳定时先换回 880 MHz 排查。

## 首次使用

出厂 LAN 192.168.5.1，root 来自 Actions Secret R3G_PASSWORD。沿用 mac80211 的双频 LAN 开放 AP 生成逻辑，仅修改出厂 LAN 回退值，不写入已有无线配置。WAN 输入保持拒绝。仅在隔离环境调试，立即修改 root 密码并为双频设置加密密码。固件含初始密码哈希，谨慎保管。

verify.sh 一次执行全部检查并汇总失败项，任一失败都不上传固件。检查范围包括内核配置语义、内核模块、可执行文件、r3g.config 与 required.txt 的全部软件包、默认设置、DTB 分区、uImage CRC、UBI 卷、sysupgrade tar 和 SHA256SUMS。

生成 initramfs 时，LEDE 的 Kernel/Configure/Initramfs 会改写内核 .config 中的 INITRAMFS_*、RD_*，并连带选中 DECOMPRESS_*。kconfig.py 只允许预检快照与最终配置存在这些差异。

完整版 initramfs 约 65 MiB。lzma-loader 仅向高地址搬移 24 MiB，搬移时会覆盖自身尚未读取的数据，无法启动，因此不随固件交付。RAM 启动使用独立的救援分支。未经实机验证，不发布 Release。
