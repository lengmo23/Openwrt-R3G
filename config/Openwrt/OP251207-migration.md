# OpenWrt 25.12.7 R3G 迁移验证

- 基于官方 `v25.12.7`，目标 `ramips/mt7621/xiaomi_mi-router-3g`（第一代）。保留官方 release feeds 的固定提交，不套用旧 23.05 kernel、vermagic 或防火墙补丁。
- 使用 25.12 自带 APK 包管理、Firewall4、内核驱动与 Go 1.26/1.27 多版本工具链。官方 feeds 的 Xray-core、AdGuardHome 和 sing-box 优先于第三方同名包；仅缺失的插件和网络工具来自固定的 small-package feed。
- 原始配置中明确选择的主要 LuCI 应用、DNS、代理协议、WireGuard、USB 驱动等迁移至新的 seed 配置，依赖和 ABI 由 25.12 的 `make defconfig` 重新计算。实际固件以 manifest 为准；每次构建保留未解析的配置和日志，不将缺失选项视作成功迁移。
- `luci-app-opkg` 替换为 `luci-app-package-manager`，阿里云 DDNS 使用官方 `ddns-scripts-aliyun`。原 TurboACC/Fullcone 私有内核补丁暂不移植；保留官方 nftables flow offload 与 BBR 内核模块（不预设启用，以避免与其他网络服务冲突）。
- 旧 UU 加速器插件的安装脚本依赖 ipk 时代流程且按运行主机架构拷贝二进制，本次暂不打包，需另行验证 APK 和 mipsel 兼容性。
- 保留全新安装的 LAN 默认 192.168.5.1/24 和上海时区、简体中文翻译。不要移植旧固件的固定 root 密码、自动开启未配置的 Wi-Fi、删除 AdGuardHome 配置或替换安全补丁。
- 测试 Actions 只上传日志和固件 artifact，不发布 Release，不清理历史。
- 官方不支持直接从 23.05 跳升到 25.12；编译通过不等于刷机验证。先备份设置并准备恢复路径，不保留旧系统设置直接套用，完成针对 R3G 的实际启动、网络和插件验证后才考虑正式发布。
- AdGuardHome 的 LuCI 页面改用 [MinimaxFlora/luci-app-adguardhome](https://github.com/MinimaxFlora/luci-app-adguardhome) 1.1.3，固定 1f4aeb655ec865c1c1ba6757d9bf396c2861aec1，由 adguardhome/apply.sh 接入。按维护者要求保留原版功能和在线更新方式，仅把 AdGuardHome 的默认用户名和密码设为 root / root。主程序仍来自官方 feed，去掉官方包自带的服务，避免两个服务争用。默认不启用，首次使用应立即修改密码。
