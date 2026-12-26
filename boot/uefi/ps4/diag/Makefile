# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 diagnostic payload (plain text over UART) and timing beacons; load with
# ps4-kexec like a bzImage. See README.txt.
B       := build
CC      := clang
OBJCOPY := llvm-objcopy
CFLAGS  := --target=x86_64-unknown-none-elf -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-pic -fno-pie -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mno-avx -mcmodel=small \
	-O2 -Wall -Wextra -Werror -nostdlib -static -fuse-ld=lld -Wl,--build-id=none
HEAD    := ../hdmi/head.S
LD      := ../hdmi/hdmi.ld
CHECK   := ../../tools/check-bzimage.sh
RUN     := ../../../../tests/emulator/run.sh
BEACONS := halt fault fault20

all: $(B)/diag.bin $(BEACONS:%=$(B)/beacon-%.bin)

COMMON  := ../common/report.c ../common/pcichk.c ../common/bridgechk.c
DISP    := ../disp/isr.S ../disp/idt.c ../disp/icc.c ../disp/util.c ../disp/uart.c

$(B)/diag.bin: $(HEAD) $(LD) $(DISP) $(COMMON) $(wildcard ../disp/*.h ../common/*.h) diag.c ../hdmi/hdmi.c ../hdmi/font8x8.h Makefile
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DMAIN=diag_main -Wl,-T,$(LD) -o $(B)/diag.elf $(HEAD) $(DISP) ../common/report.c ../common/pcichk.c diag.c
	$(OBJCOPY) -O binary $(B)/diag.elf $@
	$(CHECK) $@ $(B)/diag.elf

beacon_halt := 1
beacon_fault := 2
beacon_fault20 := 3

$(B)/beacon-%.bin: $(HEAD) $(LD) Makefile
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DBEACON=$(beacon_$*) -Wl,-T,$(LD) -o $(B)/beacon-$*.elf $(HEAD)
	$(OBJCOPY) -O binary $(B)/beacon-$*.elf $@
	$(CHECK) $@ $(B)/beacon-$*.elf

# QEMU (test/run.sh + ps4sim): no ICC there, everything must end cleanly.
test: all
	$(RUN) -t -p $(CURDIR)/$(B)/diag.bin -n -s 60 -q -e 'DIAG done' -f 'EXCEPTION'
	$(RUN) -t -p $(CURDIR)/$(B)/diag.bin -n -s 60 -q -a icctest -e 'DIAG done' -f 'EXCEPTION'
	$(RUN) -t -p $(CURDIR)/$(B)/diag.bin -n -s 60 -q -a fault -e 'DIAG stopped after a CPU exception'
	$(RUN) -t -p $(CURDIR)/$(B)/beacon-halt.bin -n -s 5 -q
	$(RUN) -t -p $(CURDIR)/$(B)/beacon-fault.bin -n -s 10 -q
	$(RUN) -t -p $(CURDIR)/$(B)/beacon-fault20.bin -n -s 60 -q

clean:
	rm -rf $(B)
.PHONY: all test clean
