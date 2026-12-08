################################################################################
#
# discui
#
################################################################################

DISCUI_VERSION = 0.1
DISCUI_SITE = $(BR2_EXTERNAL_DISC_PATH)/src/discui
DISCUI_SITE_METHOD = local
DISCUI_LICENSE = GPL-3.0+
DISCUI_DEPENDENCIES = host-pkgconf lvgl libmpdclient libdisc jpeg libpng zlib $(if $(BR2_PACKAGE_LIBICONV),libiconv)
DISCUI_ICONV = $(if $(BR2_PACKAGE_LIBICONV),ICONV_LIBS=-liconv)

define DISCUI_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D) clean
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) EXTRA_CFLAGS="-O3" PKG_CONFIG=$(PKG_CONFIG_HOST_BINARY) $(DISCUI_ICONV) -C $(@D)
endef

define DISCUI_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D) DESTDIR=$(TARGET_DIR) install
endef

$(eval $(generic-package))
