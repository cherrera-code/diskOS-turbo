PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2
HOST_LVGL ?=
LV_CONF_DIR ?=
ICONV_LIBS ?=
override CFLAGS += -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -I.. -I../../common/test -I$(HOST_LVGL)/include -I$(LV_CONF_DIR) -DLV_KCONFIG_IGNORE -DLV_CONF_INCLUDE_SIMPLE $(shell $(PKG_CONFIG) --cflags libmpdclient) $(EXTRA_CFLAGS)
override LDFLAGS += $(EXTRA_LDFLAGS)
TESTS := test_sort test_pager test_groups test_fsdir

all: $(TESTS)

test_sort: ../sort.c
test_pager: ../pager.c fake_mpd.c
test_groups: ../groups.c ../pager.c fake_mpd.c
test_fsdir: ../fsdir.c

$(TESTS): %: %.c fake_mpd.h $(wildcard ../*.h) $(wildcard ../../../libsan/libdisc.a)
	$(CC) $(CFLAGS) -o $@ $(filter %.c,$^) $(LDFLAGS) -ldisc $(ICONV_LIBS) -lm -lpthread

test: $(TESTS)
	@for t in $(TESTS); do UBSAN_OPTIONS=$${UBSAN_OPTIONS:-halt_on_error=1:print_stacktrace=1} ./$$t || exit 1; done

clean:
	rm -f $(TESTS)

.PHONY: all test clean
