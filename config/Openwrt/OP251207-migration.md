# OpenWrt 25.12.7 R3G 迁移验证

- 基于官方 `v25.12.7`，目标 `ramips/mt7621/xiaomi_mi-router-3g`（第一代）。保留官方 release feeds 的固定提交，不套用旧 23.05 kernel、vermagic 或防火墙补丁。
- 使用 25.12 自带 APK 包管理、Firewall4、内核驱动与 Go 1.26/1.27 多版本工具链。官方 feeds 的 Xray-core、AdGuardHome 和 sing-box 优先于第三方同名包；仅缺失的插件和网络工具来自固定的 small-package feed。
- 原始配置中明确选择的主要 LuCI 应用、DNS、代理协议、WireGuard、USB 驱动等迁移至新的 seed 配置，依赖和 ABI 由 25.12 的 `make defconfig` 重新计算。实际固件以 manifest 为准；每次构建保留未解析的配置和日志，不将缺失选项视作成功迁移。
- `luci-app-opkg` 替换为 `luci-app-package-manager`，阿里云 DDNS 使用官方 `ddns-scripts-aliyun`。不整体移植旧 TurboACC；恢复可编译的可选 IPv4 UDP Full Cone NAT，保留 firewall4、官方 nftables flow offload 与 BBR 内核模块，NAT1 默认关闭。
- 旧 UU 加速器插件的安装脚本依赖 ipk 时代流程且按运行主机架构拷贝二进制，本次暂不打包，需另行验证 APK 和 mipsel 兼容性。
- 保留全新安装的 LAN 默认 192.168.5.1/24 和上海时区、简体中文翻译。按维护者明确要求，完整固件的 root 初始密码由 GitHub Actions `R3G_PASSWORD` Secret 注入，双频出厂 LAN AP 默认开启并且不设无线密码。仅用于初始化，附近设备可连接；首次使用立即设置无线加密及管理密码，不对 WAN 开放管理，不覆盖已有自定义无线配置，不删除 AdGuardHome 配置或替换安全补丁。
- 测试 Actions 只上传日志和固件 artifact，不发布 Release，不清理历史。
- 官方不支持直接从 23.05 跳升到 25.12；编译通过不等于刷机验证。先备份设置并准备恢复路径，不保留旧系统设置直接套用，完成针对 R3G 的实际启动、网络和插件验证后才考虑正式发布。

## iPhone USB 热点

内置 ipheth 驱动、官方 packages feed 的 usbmuxd、libimobiledevice、libimobiledevice-utils、libusbmuxd、libplist 及自动依赖。构建检查实际包清单、usbmuxd 服务、hotplug 脚本和 idevicepair 工具。

连接支持数据传输的 USB 线，iPhone 解锁、开启个人热点并信任设备；必要时 SSH 中执行 `idevicepair pair`，在 LuCI 新增 DHCP 客户端接口并选择实际 ipheth 网卡，归入 WAN 防火墙区域。默认不强制切换现有上行路由。iOS 版本和手机运营商策略可能影响共享，需 R3G 实测。救援固件不集成这些附加包。
