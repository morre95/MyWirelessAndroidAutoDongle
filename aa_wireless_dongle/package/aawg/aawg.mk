AAWG_VERSION = 1.0
AAWG_SITE = $(BR2_EXTERNAL_AA_WIRELESS_DONGLE_PATH)/package/aawg/src
AAWG_SITE_METHOD = local
AAWG_DEPENDENCIES = dbus-cxx-custom protobuf

define AAWG_BUILD_CMDS
    $(MAKE) $(TARGET_CONFIGURE_OPTS) PROTOC=$(HOST_DIR)/bin/protoc -C $(@D)
endef

define AAWG_INSTALL_TARGET_CMDS
    $(INSTALL) -D -m 0755 $(@D)/aawgd  $(TARGET_DIR)/usr/bin
    $(INSTALL) -D -m 0755 $(@D)/aawgd-diagnostics $(TARGET_DIR)/usr/bin/aawgd-diagnostics
	$(INSTALL) -D -m 0644 $(@D)/aawgd-report.awk $(TARGET_DIR)/usr/share/aawg/aawgd-report.awk
endef

$(eval $(generic-package))
