# Vendor HNAT V1.1 for the first generation R3G. Bench use only: it is
# deliberately not loaded at boot, run "modprobe mtkhnat".
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=r3g-hnat
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

# Staged into the kernel tree by stage.sh, because it includes ../mtk_eth_soc.h.
HNAT_DIR:=$(LINUX_DIR)/drivers/net/ethernet/mediatek/mtk_hnat

define KernelPackage/r3g-hnat
  SUBMENU:=Network Devices
  TITLE:=MediaTek HNAT V1.1, plain IPv4 (R3G bench)
  DEPENDS:=@TARGET_ramips_mt7621 +kmod-nf-conntrack
  FILES:=$(HNAT_DIR)/mtkhnat.ko
endef

define Build/Compile
	+$(KERNEL_MAKE) M="$(HNAT_DIR)" CONFIG_NET_MEDIATEK_HNAT=m modules
endef

$(eval $(call KernelPackage,r3g-hnat))
