CFLAGS ?= -O2
override CFLAGS += -Wall -Wextra -std=gnu11 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -fPIC -Iinclude
DESTDIR ?=
SRCS := charset.c charset_tab.c conn.c doc.c dop.c eq.c history.c kv.c lrc.c lyrics.c mix.c mpddb.c paths.c radio.c settings.c settings_schema.c strpool.c tagread.c text.c
HDRS := $(wildcard include/disc/*.h) charset_tab.h
ICONV_LIBS ?=
OBJS := $(SRCS:.c=.o)
TESTS := test/test_text test/test_kv test/test_settings test/test_eq test/test_dop test/test_mpddb test/test_charset test/test_lrc test/test_doc test/test_tagread test/test_lyrics test/test_strpool test/test_history test/test_radio test/test_mix

all: libdisc.a

libdisc.a: $(OBJS)
	$(AR) rcs $@ $^

%.o: %.c $(HDRS)
	$(CC) $(CFLAGS) -c -o $@ $<

test/%: test/%.c libdisc.a
	$(CC) $(CFLAGS) -o $@ $< libdisc.a -lm -lpthread $(ICONV_LIBS)

test: $(TESTS)
	@for t in $(TESTS); do ./$$t || exit 1; done

install-staging: libdisc.a
	install -D -m 0644 libdisc.a $(DESTDIR)/usr/lib/libdisc.a
	for h in $(HDRS); do install -D -m 0644 $$h $(DESTDIR)/usr/$$h; done

clean:
	rm -f $(OBJS) libdisc.a $(TESTS)

.PHONY: all test install-staging clean
