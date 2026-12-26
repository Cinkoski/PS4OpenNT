# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 HDMI smoke test payload (load with ps4-kexec like a bzImage).
B       := build
CC      := clang
OBJCOPY := llvm-objcopy
CFLAGS  := --target=x86_64-unknown-none-elf -ffreestanding -fno-builtin -fno-stack-protector \
	-fno-pic -fno-pie -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mno-avx -mcmodel=small \
	-O2 -Wall -Wextra -Werror -nostdlib -static -fuse-ld=lld -Wl,--build-id=none

all: $(B)/hdmi.bin

$(B)/hdmi.bin: head.S hdmi.c hdmi.ld Makefile ../disp/uart.c ../disp/uart.h ../disp/util.c ../disp/dint.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -Wl,-T,hdmi.ld -o $(B)/hdmi.elf head.S hdmi.c ../disp/uart.c ../disp/util.c
	$(OBJCOPY) -O binary $(B)/hdmi.elf $@
	../../tools/check-bzimage.sh $@

clean:
	rm -rf $(B)
.PHONY: all clean
