# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 bridge test payload: ICC-i2c reads of the DP->HDMI bridge, result as text
# on the UART; load with ps4-kexec like a bzImage. See README.txt.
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
D       := ../disp
SRCS    := $(HEAD) $(D)/isr.S $(D)/idt.c $(D)/icc.c $(D)/icc_i2c.c $(D)/bridge.c $(D)/util.c $(D)/uart.c ../common/report.c ../common/bridgechk.c bridge_test.c
HDRS    := $(D)/dint.h $(D)/icc.h $(D)/icc_i2c.h $(D)/bridge.h $(D)/disp.h $(D)/idt.h $(D)/uart.h ../common/report.h ../common/checks.h

all: $(B)/bridge-test.bin

$(B)/bridge-test.bin: $(SRCS) $(HDRS) $(LD) Makefile
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DMAIN=bridge_test_main -Wl,-T,$(LD) -o $(B)/bridge-test.elf $(SRCS)
	$(OBJCOPY) -O binary $(B)/bridge-test.elf $@
	$(CHECK) $@ $(B)/bridge-test.elf

# QEMU (test/run.sh + ps4sim): no ICC there, everything must end cleanly.
test: all
	$(RUN) -t -p $(CURDIR)/$(B)/bridge-test.bin -n -s 60 -q -e 'BTEST done' -f 'EXCEPTION'
	$(RUN) -t -p $(CURDIR)/$(B)/bridge-test.bin -n -s 120 -q -a 'icctest devid=0x9923' -e 'BTEST done' -f 'EXCEPTION'

clean:
	rm -rf $(B)
.PHONY: all test clean
