# R3G 初代 LEDE RAM 救援镜像

仅用于小米路由器 3G 第一代（ramips/mt7621，xiaomi_mi-router-3g），不适用于 R3G v2。仅使用 .github/workflows/lede-rescue.yaml 和 config/lede，推送触发全新构建，只上传 Actions artifact。

## 用途和限制

`*-initramfs-kernel.bin` 只能通过 U-Boot 加载到 RAM 启动，再在 LuCI 中刷入正式的 sysupgrade 固件。**不要把它当作 sysupgrade 使用，也不要写入 4 MiB 的 kernel 分区。** 重启后所有设置丢失。刷入正式固件时不要保留救援配置。

## 内容

[LEDE 源码](https://github.com/coolsnowwolf/lede/tree/c6e446b1748d505114cf51b7d734ffcb81a0bc18) 使用 Linux 6.18.69，交换机采用 SWCONFIG，端口 3、2 为 LAN，端口 1 为 WAN。保留有线以太网、NAND/UBI、sysupgrade、uboot-envtools、LuCI、HTTPS、dnsmasq 和 firewall4。不包含 Wi-Fi、HNAT 模块、代理、PPPoE 和 USB 软件包。

默认简体中文，LAN 192.168.5.1，用户 root，初始密码来自 Actions Secret R3G_PASSWORD。WAN 输入保持拒绝，仅从有线 LAN 管理。镜像含初始密码哈希，谨慎保管。

## 验收

prepare.sh 核对软件包选择，preflight.sh 先编译内核并检查有线驱动，verify.sh 汇总全部检查，任一失败都不上传镜像。image.py 解包最终镜像，核对 uImage CRC、设备树、initramfs 文件和密码哈希，并确认镜像与解压后的内核都不会与 0x81800000 处的 lzma-loader 重叠。

编译和静态检查通过不代表已实机验证。首次使用先确认 RAM 启动、LuCI 和 NAND 分区正常，再刷写。
