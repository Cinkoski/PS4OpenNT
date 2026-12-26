# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 all-in-one UART test payload (diag + bridge + display variant sweep),
# plain text over the UART only; load with ps4-kexec like a bzImage.
# See README.txt.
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
C       := ../common
DSRCS   := $(D)/isr.S $(D)/idt.c $(D)/icc.c $(D)/icc_i2c.c $(D)/util.c $(D)/atom.c \
	$(D)/gpu.c $(D)/atomdisp.c $(D)/dce8.c $(D)/dp.c $(D)/disp.c $(D)/bridge.c $(D)/uart.c \
	$(C)/report.c $(C)/pcichk.c $(C)/bridgechk.c $(C)/disprun.c
SRCS    := $(HEAD) $(DSRCS) uart-test.c
DEPS    := $(SRCS) $(wildcard $(D)/*.h $(C)/*.h) ../../acpi.h ../hdmi/hdmi.c ../hdmi/font8x8.h $(LD) Makefile

all: $(B)/uart-test.bin

$(B)/uart-test.bin: $(DEPS)
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DMAIN=uarttest_main -Wl,-T,$(LD) -o $(B)/uart-test.elf $(SRCS)
	$(OBJCOPY) -O binary $(B)/uart-test.elf $@
	$(CHECK) $@ $(B)/uart-test.elf

# QEMU (test/run.sh + ps4sim): no GPU and no ICC there. 1: default sweep
# ends in the summary; 2: a faulting and a hanging variant are recovered;
# 3: shell commands fed into COM1.
$(B)/shell.in: Makefile
	@mkdir -p $(B)
	printf '\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\rhelp\rpci\rcfg 0 0 0 0\rcfg 0 99\rrd 0xfd000000 6\rrd zz\rwr 0x1000000000000 1\rgpu\ri2c rd 0x7005\rbogus 1 2\rdisp mode=720\ropts\rhalt\r' > $@

test: all $(B)/shell.in
	$(RUN) -t -p $(CURDIR)/$(B)/uart-test.bin -n -s 120 -q -e 'VARIANTS .*1 of 1 run, 0 OK' -f 'stopped after'
	$(RUN) -t -p $(CURDIR)/$(B)/uart-test.bin -n -s 120 -q \
		-a 'variants=base;testfault;testhang;mode=720,rate=270000 stagetimeout=2000' \
		-e 'VARIANTS .*4 of 4 run, 0 OK .*, 2 FAIL, 1 EXCEPTION, 1 TIMEOUT' -f 'stopped after'
	$(RUN) -t -p $(CURDIR)/$(B)/uart-test.bin -n -s 120 -q -a 'variants=base' -I $(CURDIR)/$(B)/shell.in \
		-e 'SHELL halt' -f 'stopped after'

clean:
	rm -rf $(B)
.PHONY: all test clean