################################################################################
#
# libldac
#
################################################################################

LIBLDAC_VERSION = 2.0.2.6
LIBLDAC_SITE = https://github.com/EHfive/ldacBT/releases/download/v$(LIBLDAC_VERSION)
LIBLDAC_SOURCE = ldacBT-$(LIBLDAC_VERSION).tar.gz
LIBLDAC_LICENSE = Apache-2.0
LIBLDAC_LICENSE_FILES = LICENSE
LIBLDAC_INSTALL_STAGING = YES

$(eval $(cmake-package))
