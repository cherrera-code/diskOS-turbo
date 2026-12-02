# SPDX-License-Identifier: GPL-3.0-or-later
# make          target/writer/writer.bin with the Buildroot cross gcc (CROSS)
# make install  copy it to crates/core/payload/writer.bin
# make test     run the writer against the simulated NAND (host cc)
CROSS ?= $(abspath ../../output/host/bin)/mipsel-linux-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
NM := $(CROSS)nm
HOSTCC ?= cc
B := ../target/writer
SRC := start.S writer.c sfc.c sha256.c
HDR := proto.h plan.h nand.h sha256.h
CFLAGS := -O2 -march=mips32r2 -EL -msoft-float -mno-abicalls -fno-pic -G0 -ffreestanding -nostdlib -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie -no-pie -static -mno-check-zero-division -Wall -Wextra -Werror

.PHONY: all install test clean
all: $(B)/writer.bin

$(B)/writer.elf: $(SRC) $(HDR) writer.ld
	mkdir -p $(B)
	$(CC) $(CFLAGS) -T writer.ld -Wl,--build-id=none -o $@ $(SRC)
	@if $(NM) -u $@ | grep -q .; then echo "undefined symbols in $@" >&2; $(NM) -u $@; exit 1; fi

$(B)/writer.bin: $(B)/writer.elf
	$(OBJCOPY) -O binary $< $@
	@echo "$$(sha256sum < $@ | cut -d' ' -f1)  $$(stat -c %s $@)  $@"

install: $(B)/writer.bin
	cp $< ../crates/core/payload/writer.bin

test: $(B)/sim
	$(B)/sim

$(B)/sim: sim/nandsim.c writer.c sha256.c $(HDR)
	mkdir -p $(B)
	$(HOSTCC) -std=c11 -DHOST_SIM -O1 -g -Wall -Wextra -Wno-int-to-pointer-cast -fsanitize=address,undefined -I. -o $@ sim/nandsim.c writer.c sha256.c

clean:
	rm -f $(B)/writer.elf $(B)/writer.bin $(B)/sim
