# SPDX-License-Identifier: MIT
# OpenWrt package skeleton for the PPU C toolchain.

include $(TOPDIR)/rules.mk

PKG_NAME:=ppu-tools
PKG_VERSION:=0.2.0
PKG_RELEASE:=1
LICENSE:=MIT
PKG_BUILD_DIR:=$(BUILD_DIR)/$(PKG_NAME)-$(PKG_VERSION)
PPU_SOURCE_DIR ?= $(CURDIR)/../..

include $(INCLUDE_DIR)/package.mk

define Package/ppu
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=ZX279133 PPU microcode tools
  DEPENDS:=+openssh-client +gzip
endef

define Package/ppu/description
  Offline assembler, compiler, liveness, trace viewer, and PPU Lab SDK.
endef

define Build/Prepare
	$(RM) -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) -L $(PPU_SOURCE_DIR)/. $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) \
		CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS)" \
		LDFLAGS="$(TARGET_LDFLAGS)" \
		PREFIX=/usr
endef

define Build/InstallDev
endef

define Package/ppu/install
	$(INSTALL_DIR) $(1)/usr/bin $(1)/usr/share/ppu
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/ppu $(1)/usr/bin/ppu
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/data/*.json $(1)/usr/share/ppu/
endef

$(eval $(call BuildPackage,ppu))
