################################################################################
#
# aawg-admin
#
################################################################################

AAWG_ADMIN_VERSION = 1.0
AAWG_ADMIN_SITE = $(BR2_EXTERNAL_AA_WIRELESS_DONGLE_PATH)/package/aawg-admin/src
AAWG_ADMIN_SITE_METHOD = local
AAWG_ADMIN_LICENSE = MIT
AAWG_ADMIN_DEPENDENCIES = openssl

define AAWG_ADMIN_BUILD_CMDS
	$(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D)
endef

define AAWG_ADMIN_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/aawg-admin $(TARGET_DIR)/usr/bin/aawg-admin
	$(INSTALL) -D -m 0644 $(BR2_EXTERNAL_AA_WIRELESS_DONGLE_PATH)/../tools/admin/index.html \
		$(TARGET_DIR)/usr/share/aawg-admin/index.html
endef

define AAWG_ADMIN_INSTALL_INIT_SYSV
	$(INSTALL) -D -m 0755 $(AAWG_ADMIN_PKGDIR)/S94aawg-admin $(TARGET_DIR)/etc/init.d/S94aawg-admin
endef

$(eval $(generic-package))
