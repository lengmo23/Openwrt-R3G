# One switch for every forwarding path of the first generation R3G.
include $(TOPDIR)/rules.mk

PKG_NAME:=r3g-accel
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/package.mk

define Package/r3g-accel
  SECTION:=net
  CATEGORY:=Network
  TITLE:=Forwarding acceleration switch (R3G)
  DEPENDS:=+kmod-r3g-hnat +firewall4 +rpcd
  PKGARCH:=all
endef

define Package/r3g-accel/conffiles
/etc/config/r3g_accel
endef

define Build/Compile
endef

define Package/r3g-accel/install
	$(INSTALL_DIR) $(1)/etc/config $(1)/etc/init.d $(1)/usr/libexec/rpcd $(1)/usr/share/rpcd/acl.d
	$(INSTALL_CONF) ./files/r3g_accel.config $(1)/etc/config/r3g_accel
	$(INSTALL_BIN) ./files/r3g-accel.init $(1)/etc/init.d/r3g-accel
	$(INSTALL_BIN) ./files/r3g-accel-load $(1)/usr/libexec/r3g-accel-load
	$(INSTALL_BIN) ./files/r3g_accel.rpcd $(1)/usr/libexec/rpcd/r3g_accel
	$(INSTALL_DATA) ./files/r3g-accel.acl.json $(1)/usr/share/rpcd/acl.d/r3g-accel.json
endef

$(eval $(call BuildPackage,r3g-accel))
