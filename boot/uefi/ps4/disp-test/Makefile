# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 display bring-up test (ps4/disp: DCE8 + DP + HDMI bridge); load with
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
D       := ../disp
DSRCS   := $(D)/isr.S $(D)/idt.c $(D)/icc.c $(D)/icc_i2c.c $(D)/util.c $(D)/atom.c \
	$(D)/gpu.c $(D)/atomdisp.c $(D)/dce8.c $(D)/dp.c $(D)/disp.c $(D)/bridge.c $(D)/uart.c \
	../common/report.c ../common/disprun.c
SRCS    := $(HEAD) $(DSRCS) disp-test.c
DEPS    := $(SRCS) $(wildcard $(D)/*.h ../common/*.h) ../../acpi.h ../hdmi/hdmi.c ../hdmi/font8x8.h $(LD) Makefile

all: $(B)/disp-test.bin

$(B)/disp-test.bin: $(DEPS)
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DMAIN=disptest_main -Wl,-T,$(LD) -o $(B)/disp-test.elf $(SRCS)
	$(OBJCOPY) -O binary $(B)/disp-test.elf $@
	$(CHECK) $@ $(B)/disp-test.elf

# QEMU (test/run.sh + ps4sim): no GPU and no ICC there, must end cleanly.
test: all
	$(RUN) -t -p $(CURDIR)/$(B)/disp-test.bin -n -s 60 -q -e 'DISPTEST done' -f 'EXCEPTION'
	$(RUN) -t -p $(CURDIR)/$(B)/disp-test.bin -n -s 120 -q -a icctest -e 'DISPTEST done' -f 'EXCEPTION'
	$(RUN) -t -p $(CURDIR)/$(B)/disp-test.bin -n -s 60 -q -a fault -e 'DISPTEST stopped after a CPU exception'

clean:
	rm -rf $(B)
.PHONY: all test clean
