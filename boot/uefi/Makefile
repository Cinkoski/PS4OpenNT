# SPDX-License-Identifier: GPL-3.0-or-later
# PS4 fake-UEFI stub: build, harness and parallel test matrix (WSL/Linux).
#
#   make              stub (build/stub.bin) + harness + cpio images
#   make ps4-usb      direct-USB PS4 bundle in build/ps4-usb/ (bzImage, tiny initramfs.cpio.gz,
#                     plain-text bootargs.txt, XPRESS boot.wim, debugfix/)
#   make ps4-usb-lite adds lite XPRESS boot.wim in build/ps4-usb/lite/boot.wim
#   make ps4          legacy scatter PS4 bundle in build/ps4/ (bzImage, initramfs.cpio.gz, bootargs.txt)
#   make unit         host unit tests (ASan/UBSan, tests/emulator/unit/, parallel)
#   make -j24 test    unit tests, parallel QEMU matrix (tests/emulator/cases.txt)
#                     and on-screen console test (QMP screendumps)
#   make test-screen  on-screen console test only
#   make test-wim     long test with boot.wim (full LiberNT ramdisk)
#   make test-desktop PS4 bundle booted to the LiberNT desktop (TCG, screendump check)
#   make check-gcc    extra warning pass of the stub sources with gcc
#   make gdb          QEMU paused with gdbstub on :1234 + gdb with stub symbols
#   make clean

SHELL    := /bin/bash
ISO      ?= $(HOME)/ps4-iso
B        := build
CC       := clang
LD       := ld.lld
OBJCOPY  := llvm-objcopy
JOBS     ?= $(shell nproc)
TESTS    := $(abspath $(CURDIR)/../../tests/emulator)
LIBERNT_SRC ?= $(HOME)/libernt-ps4
LIBERNT_BUILD ?= $(LIBERNT_SRC)/output-Clang-amd64-release
PS4_HAL ?= $(LIBERNT_BUILD)/hal/halx86/hal.dll

# ---------------------------------------------------------------- stub -----
STUB_C   := $(wildcard *.c)
STUB_S   := $(wildcard *.S)
# PS4 display + UART drivers (ps4/disp), used at run time only on a PS4 (ps4.c).
DISP_C   := icc.c icc_i2c.c util.c atom.c gpu.c atomdisp.c dce8.c dp.c disp.c bridge.c uart.c
# xz-compressed initramfs (unxz.c): Linux lib/xz decoder.
XZ_C     := xz_crc32.c xz_dec_stream.c xz_dec_lzma2.c xz_dec_bcj.c
STUB_OBJ := $(strip $(patsubst %.c,$(B)/obj/%.o,$(STUB_C)) $(patsubst %.S,$(B)/obj/%.o,$(STUB_S)) \
	$(patsubst %.c,$(B)/obj/disp/%.o,$(DISP_C)) \
	$(patsubst %.c,$(B)/obj/xz/%.o,$(XZ_C)))
STUB_CFLAGS := --target=x86_64-unknown-none-elf -ffreestanding -fno-stack-protector \
	-mno-red-zone -mgeneral-regs-only -fPIE -fno-builtin -nostdlib -Os \
	-ffunction-sections -fdata-sections -g \
	-fno-asynchronous-unwind-tables -fno-unwind-tables -fvisibility=hidden \
	-Wall -Wextra -Werror -std=gnu11 -MMD -MP
STUB_ASFLAGS := --target=x86_64-unknown-none-elf -fPIE -g -Wall -Werror -MMD -MP
STUB_LDFLAGS := -T linker.ld --no-pie -static --build-id=none -z noexecstack --gc-sections

.PHONY: all stub harness images ps4 ps4-usb ps4-usb-lite ps4-usb-ramimg ps4-usb-persist unit unit-images test test-screen test-wim test-desktop test-usb test-power test-efi-usb test-efi-usb-fallback test-efi-usb-corrupt check-gcc gdb clean FORCE
all: stub harness images

stub: $(B)/stub.bin
ifneq ($(STUB_OBJ),)
# Relink when a source file is added or removed (the object list changes).
$(B)/obj/objlist: FORCE | $(B)/obj
	@echo '$(STUB_OBJ)' | cmp -s - $@ || echo '$(STUB_OBJ)' > $@
$(B)/stub.elf: $(STUB_OBJ) linker.ld $(B)/obj/objlist
	$(LD) $(STUB_LDFLAGS) -o $@ $(STUB_OBJ)
$(B)/stub.bin: $(B)/stub.elf tools/check-bzimage.sh
	$(OBJCOPY) -O binary $< $@
	tools/check-bzimage.sh $@ $<
else
$(B)/stub.bin:
	@echo "stub: no sources yet"
endif

$(B)/obj/%.o: %.c | $(B)/obj
	$(CC) $(STUB_CFLAGS) -c -o $@ $<
$(B)/obj/%.o: %.S | $(B)/obj
	$(CC) $(STUB_ASFLAGS) -c -o $@ $<
$(B)/obj/xz/%.o: xz/%.c $(wildcard xz/*.h) | $(B)/obj/xz
	$(CC) $(STUB_CFLAGS) -c -o $@ $<

# ps4disp.h renames the ps4/disp UART symbols that clash with uart.c.
$(B)/obj/disp/%.o: ps4/disp/%.c ps4disp.h | $(B)/obj/disp
	$(CC) $(STUB_CFLAGS) -include ps4disp.h -c -o $@ $<

check-gcc:
	@for f in $(STUB_C); do gcc -fsyntax-only -ffreestanding -fno-stack-protector -mno-red-zone \
		-mgeneral-regs-only -fPIE -fno-builtin -nostdlib -std=gnu11 -O2 -Wall -Wextra -Werror $$f || exit 1; done
	@echo "gcc: no warnings"

# ------------------------------------------------------------- harness -----
HARNESS_CFLAGS := --target=i686-unknown-none-elf -march=i686 -ffreestanding -fno-stack-protector \
	-mno-sse -mno-sse2 -mno-mmx -fno-pic -fno-pie -O2 -fno-builtin \
	-fno-delete-null-pointer-checks -Wall -Wextra -Werror -nostdlib -static -fuse-ld=lld \
	-Wl,--build-id=none -Wl,--entry=_start

harness: $(B)/ps4sim.elf $(B)/hello.bin

$(B)/ps4sim.elf: $(TESTS)/ps4sim.S $(TESTS)/ps4sim.c $(TESTS)/ps4sim.h $(TESTS)/ps4sim.ld | $(B)
	$(CC) $(HARNESS_CFLAGS) -Wl,-T,$(TESTS)/ps4sim.ld -o $@ $(TESTS)/ps4sim.S $(TESTS)/ps4sim.c
	@od -An -tx4 -N8192 -w4 $@ | grep -q 1badb002 || { echo "no multiboot header"; exit 1; }

$(B)/hello.bin: $(TESTS)/hello.S $(TESTS)/hello.ld | $(B)/obj
	$(CC) --target=x86_64-unknown-none-elf -nostdlib -static -fno-pic -fno-pie -fuse-ld=lld \
		-Wl,-T,$(TESTS)/hello.ld -Wl,--build-id=none -Wl,--entry=startup_64 -o $(B)/obj/hello.elf $<
	$(OBJCOPY) -O binary $(B)/obj/hello.elf $@
	tools/check-bzimage.sh $@

# --------------------------------------------------------------- images ----
# newc, uncompressed, root-owned, sorted, parents first (what the stub's SFS reads).
BOOT_FILES := efi/boot/bootx64.efi:EFI/BOOT/BOOTX64.EFI \
	efi/LiberNT/Boot/BCD:EFI/LiberNT/Boot/BCD \
	efi/LiberNT/Boot/winload.efi:EFI/LiberNT/Boot/winload.efi
mkcpio = cd $(1) && find . -mindepth 1 -printf '%P\n' | LC_ALL=C sort | \
	cpio -o -H newc -R 0:0 --reproducible --quiet

images: $(B)/boot.cpio $(B)/boot_fw.cpio $(B)/boot_fw_xz.cpio $(B)/boot.cpio.gz $(B)/boot_mgfw.cpio

# The sources are prerequisites, so a rebuilt LiberNT refreshes the loader and BCD.
$(B)/root.stamp: $(foreach p,$(BOOT_FILES),$(ISO)/$(firstword $(subst :, ,$(p)))) | $(B)
	rm -rf $(B)/root && mkdir -p $(B)/root
	for p in $(BOOT_FILES); do install -D -m644 "$(ISO)/$${p%%:*}" "$(B)/root/$${p#*:}"; done
	find $(B)/root -type d -exec chmod 755 {} +
	touch $@

$(B)/boot.cpio: $(B)/root.stamp
	($(call mkcpio,$(B)/root)) > $@

# kexec prepends the GPU firmware as a separate cpio; emulate with a dummy one.
$(B)/boot_fw.cpio: $(B)/boot.cpio
	rm -rf $(B)/fwroot && mkdir -p $(B)/fwroot/lib/firmware/radeon
	head -c 1200 /dev/urandom > $(B)/fwroot/lib/firmware/radeon/dummy.bin
	($(call mkcpio,$(B)/fwroot)) > $(B)/fw.cpio
	cat $(B)/fw.cpio $< > $@

# The PS4 bundle format: firmware cpio + xz(cpio), decompressed by the stub (unxz.c).
# xz-embedded: CRC32 check, LZMA2, x86 BCJ; one block per 192 MiB with -T0.
XZ := xz -T0 --check=crc32 --x86 --lzma2=preset=9e,dict=64MiB
$(B)/boot_fw_xz.cpio: $(B)/boot_fw.cpio $(B)/boot.cpio
	$(XZ) -c $(B)/boot.cpio | cat $(B)/fw.cpio - > $@

# Error case: compressed initramfs (the stub must say so, not crash).
$(B)/boot.cpio.gz: $(B)/boot.cpio
	gzip -9n -c $< > $@

# Boot manager only at its LiberNT path (the stub must prefer it over BOOTX64.EFI).
$(B)/boot_mgfw.cpio: $(B)/root.stamp
	rm -rf $(B)/mgfwroot && mkdir -p $(B)/mgfwroot && cp -al $(B)/root/EFI $(B)/mgfwroot/
	mv $(B)/mgfwroot/EFI/BOOT/BOOTX64.EFI $(B)/mgfwroot/EFI/LiberNT/Boot/bootmgfw.efi
	rmdir $(B)/mgfwroot/EFI/BOOT
	($(call mkcpio,$(B)/mgfwroot)) > $@

$(B)/boot_wim.cpio: $(B)/root.stamp $(ISO)/boot.wim
	rm -rf $(B)/wimroot && cp -al $(B)/root $(B)/wimroot && ln -f $(ISO)/boot.wim $(B)/wimroot/boot.wim
	($(call mkcpio,$(B)/wimroot)) > $@

# PS4 bundle: ps4-kexec cannot pass a ~220 MB initramfs (one contiguous Orbis
# kernel allocation), so boot.wim goes uncompressed (XPRESS chunks hardly
# compress further) into a cpio that is xz-compressed as a whole: ~3x smaller.
# It holds boot.wim only: the boot files (and the BCD, debugfix/ changes it) come
# from initramfs.cpio.gz, and a later archive would override them.
$(B)/boot_none.wim: $(ISO)/boot.wim | $(B)
	rm -f $@ && wimlib-imagex export $< 1 $@ --compress=none --boot > /dev/null
# lite: without the 32-bit subsystem (SysWOW64) and the CJK fonts, for when even
# the full one is too big for ps4-kexec. Reaches the desktop in QEMU too.
LITE_DEL := /Windows/SysWOW64 "/Program Files (x86)" /Windows/Fonts/NotoSansSC-Regular.otf \
	/Windows/Fonts/NotoSansTC-Regular.otf /Windows/Fonts/NotoSansKR-Regular.otf /Windows/Fonts/NotoSansJP-Regular.otf
$(B)/boot_lite.wim: $(B)/boot_none.wim
	rm -f $@ && cp $< $@.tmp
	for p in $(LITE_DEL); do printf 'delete --recursive "%s"\n' "$$p"; done | wimlib-imagex update $@.tmp 1 > /dev/null
	wimlib-imagex optimize $@.tmp > /dev/null && mv $@.tmp $@
# Normal XPRESS-compressed WIMs for direct USB 3.0 loading (no unxz / mkscatter).
$(B)/boot_xpress.wim: $(ISO)/boot.wim | $(B)
	rm -f $@ && cp $< $@
$(B)/boot_xpress_lite.wim: $(ISO)/boot.wim | $(B)
	rm -f $@ && cp $< $@.tmp
	for p in $(LITE_DEL); do printf 'delete --recursive "%s"\n' "$$p"; done | wimlib-imagex update $@.tmp 1 > /dev/null
	wimlib-imagex optimize $@.tmp > /dev/null && mv $@.tmp $@

.PRECIOUS: $(B)/boot_%_fix.wim $(B)/boot_%_fix.cpio.xz

# The PS4 HAL comes from the residual LiberNT base build: bounded waits,
# APIC timer clock and TSC from the PS4 EMC timer or AMD P-state MSR.
# boot_none_fix.wim (full) and boot_lite_fix.wim (lite).
$(B)/boot_%_fix.wim: $(B)/boot_%.wim $(PS4_HAL)
	rm -f $@ && cp $< $@.tmp
	printf 'add %s /Windows/system32/hal.dll\n' "$(PS4_HAL)" | wimlib-imagex update $@.tmp 1 > /dev/null
	mv $@.tmp $@
$(B)/boot_%_fix.cpio.xz: $(B)/root.stamp $(B)/boot_%_fix.wim
	rm -rf $(B)/$*fixxzroot && mkdir -p $(B)/$*fixxzroot && ln -f $(B)/boot_$*_fix.wim $(B)/$*fixxzroot/boot.wim
	($(call mkcpio,$(B)/$*fixxzroot)) | $(XZ) > $@

# ------------------------------------------------------- screen test ----
# test/fault.c as \EFI\BOOT\BOOTX64.EFI: crashes before / after ExitBootServices.
EFI_APP := $(CC) --target=x86_64-unknown-windows -ffreestanding -fno-stack-protector -mno-red-zone \
	-mgeneral-regs-only -nostdlib -O2 -Wall -Wextra -Werror -fuse-ld=lld \
	-Wl,-subsystem:efi_application -Wl,-entry:efi_main
define fault_app
$(B)/$(1).efi: $(TESTS)/fault.c | $(B)/obj
	$(EFI_APP) $(2) -o $$@ $(TESTS)/fault.c
	rm -f $(B)/$(1).lib
$(B)/$(1).cpio: $(B)/$(1).efi
	rm -rf $(B)/$(1)root && install -D -m644 $$< $(B)/$(1)root/EFI/BOOT/BOOTX64.EFI
	($$(call mkcpio,$(B)/$(1)root)) > $$@
endef
$(eval $(call fault_app,fault,))
$(eval $(call fault_app,fault_ebs,-DAFTER_EBS))

$(B)/screentext: $(TESTS)/screentext.c ps4/hdmi/font8x8.h | $(B)
	$(CC) -O2 -Wall -Wextra -Werror -o $@ $<

$(B)/warmboot-test.efi: $(TESTS)/warmboot.c | $(B)/obj
	$(EFI_APP) -o $@ $<

$(B)/warmboot-test.cpio: $(B)/warmboot-test.efi
	install -D -m644 $< $(B)/warmboot-test-root/EFI/BOOT/BOOTX64.EFI
	($(call mkcpio,$(B)/warmboot-test-root)) > $@

.PHONY: test-warmboot
test-warmboot: stub harness $(B)/warmboot-test.cpio
	../../tests/emulator/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-test.cpio \
		-a 'uart=io tsc=1600 nogop usbroot' -s 10 -l ../$(B)/warmboot-test.log \
		-e 'warmboot test: capability absent' -f 'warmboot test: failed|PANIC'
	../../tests/emulator/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-test.cpio \
		-a 'uart=io nogop usbroot warmboot' -s 3 -l ../$(B)/warmboot-test.log \
		-f 'warmboot test: failed|; resetting the console|PANIC' -- -smp 4
	awk '/warmboot test: refused invalid reset status/ { expected = 1 } \
	     /warmboot: entered the stub without a hardware reset/ { if (expected) boots++; expected = 0 } \
	     END { if (boots < 2) exit 1; print "Warm handoffs through virtual EFI runtime: " boots }' $(B)/warmboot-test.log
	grep -aq 'TSC: .* (previous boot)' $(B)/warmboot-test.log

$(B)/warmboot-corrupt.efi: $(TESTS)/warmboot.c | $(B)/obj
	$(EFI_APP) -DCORRUPT -o $@ $<

$(B)/warmboot-corrupt.cpio: $(B)/warmboot-corrupt.efi
	install -D -m644 $< $(B)/warmboot-corrupt-root/EFI/BOOT/BOOTX64.EFI
	($(call mkcpio,$(B)/warmboot-corrupt-root)) > $@

# A damaged staged environment must reset the console instead of booting.
.PHONY: test-warmboot-corrupt
test-warmboot-corrupt: stub harness $(B)/warmboot-corrupt.cpio
	$(TESTS)/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-corrupt.cpio \
		-a 'uart=io tsc=1600 nogop usbroot warmboot' -s 20 -l ../$(B)/warmboot-corrupt.log \
		-e 'warmboot: damaged boot environment; resetting the console' \
		-f 'warmboot test: failed|PANIC' -- -smp 4

# The next warm entry stops scanning when the disks of the previous boot are back.
.PHONY: test-warmboot-usb
test-warmboot-usb: stub harness $(B)/warmboot-test.cpio
	truncate -s 64M $(B)/warmboot-usb.img
	$(TESTS)/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-test.cpio \
		-a 'uart=io tsc=1600 nogop usbroot warmboot' -s 15 -l ../$(B)/warmboot-usb.log \
		-f 'warmboot test: failed|; resetting the console|PANIC' \
		-- -smp 4 -device qemu-xhci,id=ps4xhci \
		-drive if=none,id=ps4usb,file=$(abspath $(B)/warmboot-usb.img),format=raw \
		-device usb-storage,bus=ps4xhci.0,drive=ps4usb
	awk '/warmboot: entered the stub without a hardware reset/ { boots++; disk = 0 } \
	     /exposed EFI_BLOCK_IO disk #0/ { disk = 1 } \
	     /^Timing/ && boots { if (!disk) exit 1; found++ } \
	     END { if (found < 2) exit 1; print "Warm entries that found the USB disk: " found }' $(B)/warmboot-usb.log

# scatter= data is gathered on the cold entry only: the staged initramfs must not grow.
$(B)/warmboot-scatter.txt: $(TESTS)/mkscatter.py $(B)/warmboot-test.cpio
	python3 $< 'uart=io tsc=1600 nogop usbroot warmboot' $(B)/warmboot-test.cpio $@

.PHONY: test-warmboot-scatter
test-warmboot-scatter: stub harness $(B)/warmboot-test.cpio $(B)/warmboot-scatter.txt
	../../tests/emulator/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-test.cpio \
		-b ../$(B)/warmboot-scatter.txt -m 4G -s 15 -l ../$(B)/warmboot-scatter.log \
		-f 'warmboot test: failed|; resetting the console|PANIC' -- -smp 4
	awk '/^scatter: .* bytes appended/ { gathered++ } \
	     /^initramfs: 0x/ { if (n++ == 1) size = $$3; if (n > 2 && $$3 != size) exit bad = 1 } \
	     /warmboot: entered the stub without a hardware reset/ { boots++ } \
	     END { if (bad || boots < 2 || gathered != 1) exit 1; \
	           print "Warm handoffs with scatter data: " boots }' $(B)/warmboot-scatter.log

.PHONY: test-quiet-uart
test-quiet-uart: stub harness $(B)/warmboot-test.cpio
	../../tests/emulator/run.sh -q -p ../$(B)/stub.bin -c ../$(B)/warmboot-test.cpio \
		-a 'uart=io tsc=1600 nogop usbroot warmboot quietuart' -s 10 -l ../$(B)/quiet-uart.log \
		-e 'warmboot: entered the stub without a hardware reset' -f 'warmboot test: failed|PANIC'
	! grep -Eq '^RAM:|^TSC:|^Loading |^initramfs:|^fs: [0-9]' $(B)/quiet-uart.log
	../../tests/emulator/run.sh -q -p ../$(B)/stub.bin -n -a 'uart=io quietuart' -s 10 -l ../$(B)/quiet-uart-fatal.log \
		-e 'System halted'
	grep -q 'No initramfs passed' $(B)/quiet-uart-fatal.log

SCREEN_DEPS := $(B)/screentext $(B)/fault.cpio $(B)/fault_ebs.cpio

$(B)/efi-probe.efi: $(TESTS)/efi_probe.c | $(B)/obj
	$(EFI_APP) -o $@ $<
	rm -f $(B)/efi-probe.lib

$(B)/efi-probe.cpio: $(B)/efi-probe.efi
	rm -rf $(B)/efi-proberoot && install -D -m644 $< $(B)/efi-proberoot/EFI/BOOT/BOOTX64.EFI
	($(call mkcpio,$(B)/efi-proberoot)) > $@

$(B)/efi-probe-usb.img: $(B)/efi-probe.efi | $(B)
	truncate -s 64M $@
	parted -s $@ mklabel msdos mkpart primary fat16 1MiB 100%
	truncate -s 63M $@.part
	mkfs.fat -F 16 -n EFI-TEST $@.part
	printf USB > $(B)/probe.txt
	mcopy -i $@.part $(B)/probe.txt ::probe.txt
	mmd -i $@.part ::EFI ::EFI/BOOT
	mcopy -i $@.part $< ::EFI/BOOT/BOOTX64.EFI
	dd if=$@.part of=$@ bs=1M seek=1 conv=notrunc status=none
	rm -f $@.part $(B)/probe.txt

test-efi-usb: stub harness $(B)/efi-probe.cpio $(B)/efi-probe-usb.img
	$(TESTS)/run.sh -q -t -c ../$(B)/efi-probe.cpio \
		-a 'uart=io tsc=1600 nogop usbroot bootopts=qemu-probe' -s 60 \
		-l ../$(B)/efi-usb.log -e 'generic EFI probe: USB FAT SFS write ok' \
		-f 'generic EFI probe: (load options missing|USB FAT SFS not found)|EXCEPTION|PANIC' \
		-- -device qemu-xhci,id=ps4xhci \
		-drive if=none,id=ps4usb,file=$(abspath $(B)/efi-probe-usb.img),format=raw \
		-device usb-storage,bus=ps4xhci.0,drive=ps4usb

$(B)/efi-empty.cpio: | $(B)
		rm -rf $(B)/efi-emptyroot && mkdir -p $(B)/efi-emptyroot
		printf EFI-free > $(B)/efi-emptyroot/marker.txt
		($(call mkcpio,$(B)/efi-emptyroot)) > $@

$(B)/efi-corrupt.cpio: | $(B)
		rm -rf $(B)/efi-corruptroot
		install -D -m644 /dev/null $(B)/efi-corruptroot/EFI/BOOT/BOOTX64.EFI
		printf 'not an EFI image' >> $(B)/efi-corruptroot/EFI/BOOT/BOOTX64.EFI
		($(call mkcpio,$(B)/efi-corruptroot)) > $@

test-efi-usb-fallback: stub harness $(B)/efi-empty.cpio $(B)/efi-probe-usb.img
		$(TESTS)/run.sh -q -t -c ../$(B)/efi-empty.cpio \
			-a 'uart=io tsc=1600 nogop bootopts=qemu-probe' -s 60 \
			-l ../$(B)/efi-usb-fallback.log -e 'generic EFI probe: USB FAT SFS write ok' \
			-f 'generic EFI probe: (load options missing|USB FAT SFS not found)|EXCEPTION|PANIC' \
			-- -device qemu-xhci,id=ps4xhci \
			-drive if=none,id=ps4usb,file=$(abspath $(B)/efi-probe-usb.img),format=raw \
			-device usb-storage,bus=ps4xhci.0,drive=ps4usb

test-efi-usb-corrupt: stub harness $(B)/efi-corrupt.cpio $(B)/efi-probe-usb.img
	$(TESTS)/run.sh -q -t -c ../$(B)/efi-corrupt.cpio \
			-a 'uart=io tsc=1600 nogop bootopts=qemu-probe' -s 60 \
			-l ../$(B)/efi-usb-corrupt.log -e 'generic EFI probe: USB FAT SFS write ok' \
			-f 'generic EFI probe: (load options missing|USB FAT SFS not found)|EXCEPTION|PANIC' \
			-- -device qemu-xhci,id=ps4xhci \
			-drive if=none,id=ps4usb,file=$(abspath $(B)/efi-probe-usb.img),format=raw \
			-device usb-storage,bus=ps4xhci.0,drive=ps4usb

# ------------------------------------------------------- PS4 bundle -----
# build/ps4/: the files for the USB stick of a ps4-kexec Linux loader.
# ps4-kexec copies the initramfs into one physically contiguous Orbis kernel
# buffer and waits forever for one bigger than a few MiB, so initramfs.cpio.gz
# is the small cpio (bootmgr + winload, uncompressed) and boot.wim goes as an
# xz-compressed cpio in 4 KiB pages after the first line of bootargs.txt: the
# loaders read the whole file into RAM, the stub collects the pages (scatter.c).
# The .gz name is only the one the loaders look for. Every variant has the PS4
# HAL (see boot_%_fix.wim) and the polled USB drivers (see boot_%usb.wim):
#   build/ps4/            full boot.wim
#   build/ps4/lite/       smaller boot.wim (see boot_lite.wim)
#   build/ps4/debugfix/   lite + the LiberNT "Debugging" startup profile as the
#                         BCD default (see bundle/bcd-debug.sh), for diagnostics
PS4 := $(B)/ps4
PS4_CMDLINE := amdgpu.dc=0 console=uart8250,mmio32,0xC890E000 console=tty0
ps4: $(PS4)/bzImage $(PS4)/initramfs.cpio.gz $(PS4)/bootargs.txt \
	$(PS4)/lite/initramfs.cpio.gz $(PS4)/lite/bootargs.txt $(PS4)/README.txt \
	$(PS4)/debugfix/initramfs.cpio.gz $(PS4)/debugfix/bootargs.txt

$(PS4)/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(B)/boot_ps4.cpio: $(B)/root.stamp bundle/bcd-timeout0.sh
	rm -rf $(B)/root_ps4 && cp -a $(B)/root $(B)/root_ps4
	bash bundle/bcd-timeout0.sh $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_ps4/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_ps4)) > $@
$(PS4)/initramfs.cpio.gz $(PS4)/lite/initramfs.cpio.gz: $(B)/boot_ps4.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4)/bootargs.txt: $(B)/boot_noneusb_fix.cpio.xz $(B)/mkscatter
	mkdir -p $(@D) && $(B)/mkscatter "$(PS4_CMDLINE)" $< $@
$(PS4)/lite/bootargs.txt: $(B)/boot_liteusb_fix.cpio.xz $(B)/mkscatter
	mkdir -p $(@D) && $(B)/mkscatter "$(PS4_CMDLINE)" $< $@
$(B)/mkscatter: bundle/mkscatter.c | $(B)
	$(CC) -O2 -Wall -Wextra -Werror -o $@ $<
$(B)/boot_debug.cpio: $(B)/root.stamp bundle/bcd-debug.sh
	rm -rf $(B)/root_debug && cp -a $(B)/root $(B)/root_debug
	bash bundle/bcd-debug.sh $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_debug/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_debug)) > $@
$(PS4)/debugfix/initramfs.cpio.gz: $(B)/boot_debug.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4)/debugfix/bootargs.txt: $(PS4)/lite/bootargs.txt
	mkdir -p $(@D) && cp $< $@
$(PS4)/README.txt: bundle/README.txt
	mkdir -p $(@D) && sed 's/$$/\r/' $< > $@

# Direct-USB PS4 bundle (build/ps4-usb/): tiny initramfs (EFI boot files +
# timeout=0 BCD, no boot.wim), tiny plain-text bootargs.txt, and normal
# XPRESS-compressed boot.wim loaded directly from FAT32/exFAT USB by usbboot.c.
PS4_USB := $(B)/ps4-usb
ps4-usb: $(PS4_USB)/bzImage $(PS4_USB)/initramfs.cpio.gz $(PS4_USB)/bootargs.txt \
	$(PS4_USB)/boot.wim $(PS4_USB)/debugfix/initramfs.cpio.gz $(PS4_USB)/debugfix/bootargs.txt
ps4-usb-lite: ps4-usb $(PS4_USB)/lite/boot.wim

$(PS4_USB)/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4_USB)/initramfs.cpio.gz: $(B)/boot_ps4.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB)/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s\n' "$(PS4_CMDLINE)" > $@
$(PS4_USB)/boot.wim: $(B)/boot_xpressusb_fix.wim
	mkdir -p $(@D) && cp $< $@
$(PS4_USB)/lite/boot.wim: $(B)/boot_xpress_liteusb_fix.wim
	mkdir -p $(@D) && cp $< $@
$(PS4_USB)/debugfix/initramfs.cpio.gz: $(B)/boot_debug.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB)/debugfix/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s\n' "$(PS4_CMDLINE)" > $@

# Every PS4 variant consumes binaries and INF files from the standalone package.
# ps4sb.inf binds 90DA to sdbus.sys and names the other Baikal functions and
# IOMMU; ps4gpu.inf names the GPU while the GOP framebuffer remains active.
# build/ps4/usbtest/ (make test-usb): debugfix with pci-qemutest.sys, which
# treats qemu-xhci like the PS4 xHCI and QEMU sdhci-pci like the 90DA host.
PS4_PACKAGE ?= $(abspath $(CURDIR)/../../out/package)
PS4_SYS_DIR := $(PS4_PACKAGE)/Windows/System32/drivers
PS4_BIN_DIR := $(PS4_PACKAGE)/Windows/System32
PS4_BIN32_DIR := $(PS4_PACKAGE)/Windows/SysWOW64
PS4_INF_DIR := $(PS4_PACKAGE)/Windows/INF
USB_SYS := $(addprefix $(PS4_SYS_DIR)/,pci.sys usbport.sys usbxhci.sys usbhub.sys usbstor.sys sdbus.sys mt7668.sys btmtksdio.sys storport.sys storahci.sys ps4gbe.sys ps4icc.sys ps4gpu.sys dxgmms2.sys dxgkrnl.sys hdaudbus.sys hdaudio.sys)
PS4_BIN := $(addprefix $(PS4_BIN_DIR)/,ps4ctl.exe ps4ogl.dll ps4d3d9.dll ps4d3d11.dll ps4mft.dll) $(LIBERNT_BUILD)/dll/directx/wine/wined3d/d3dwine.dll
PS4_BIN32 := $(addprefix $(PS4_BIN32_DIR)/,ps4ogl.dll ps4d3d9.dll ps4d3d11.dll ps4mft.dll)
PS4_INF := $(abspath ../../platform/ps4/ps4sb.inf) $(addprefix $(PS4_INF_DIR)/,ps4gpu.inf netmt7668.inf btmtksdio.inf hdaudbus.inf ps4gbe.inf ps4icc.inf)
MT7668_FW ?= $(HOME)/fw-ps4
MT7668_BT_FW ?= $(HOME)/linux/extra_firmware/mediatek
MT7668_BIN := $(wildcard $(addprefix $(MT7668_FW)/,mt7668_patch_e1_hdr.bin mt7668_patch_e2_hdr.bin WIFI_RAM_CODE_MT7668.bin WIFI_RAM_CODE2_SDIO_MT7668.bin EEPROM_MT7668_e1.bin EEPROM_MT7668.bin)) $(wildcard $(MT7668_BT_FW)/mt7668pr2h.bin)
AMDGPU_FW ?= $(HOME)/linux/extra_firmware/amdgpu
AMDGPU_BIN := $(wildcard $(addprefix $(AMDGPU_FW)/,liverpool_pfp.bin liverpool_me.bin liverpool_ce.bin liverpool_mec.bin liverpool_mec2.bin liverpool_rlc.bin liverpool_sdma.bin liverpool_sdma1.bin gladius_a_pfp.bin gladius_a_me.bin gladius_a_ce.bin gladius_a_mec.bin gladius_a_mec2.bin gladius_b_pfp.bin gladius_b_me.bin gladius_b_ce.bin gladius_b_mec.bin gladius_b_mec2.bin gladius_rlc.bin gladius_sdma.bin gladius_sdma1.bin liverpool_refresh_uvd.bin))
FW_README := bundle/FW-README.txt
SYSTEM_HIVE := /Windows/system32/config/system
# Without ps4gpu in the image, use --native-drvdb: BasicDisplay then keeps the GPU.
USBIMG_DRVDB ?= --drvdb bundle/ps4gpu-drvdb.hivexsh

# Pre-installed NTFS RAM disk bundle (build/ps4-usb-ramimg/): boots LiberNT
# directly into a full installed OS (no MININT / WinPE, writable NTFS X: in RAM)
# using boot.wim image 2 + PS4 overlays packaged into LiberNT-ram.img.
FATTEN ?= $(LIBERNT_BUILD)/host-tools/bin/fatten
NTFSIMG ?= $(LIBERNT_BUILD)/host-tools/bin/ntfsimg
MKDISKIMG ?= $(LIBERNT_BUILD)/host-tools/bin/mkdiskimg
FILESECURITY ?= $(LIBERNT_SRC)/image/data/filesecurity.txt
RAMIMG_FREE_MB ?= 256
USBIMG_FREE_MB ?= 1024
PS4_USB_RAMIMG := $(B)/ps4-usb-ramimg
ps4-usb-ramimg: $(PS4_USB_RAMIMG)/bzImage $(PS4_USB_RAMIMG)/initramfs.cpio.gz \
	$(PS4_USB_RAMIMG)/bootargs.txt $(PS4_USB_RAMIMG)/LiberNT-ram.img \
	$(PS4_USB_RAMIMG)/debugfix/bzImage \
	$(PS4_USB_RAMIMG)/debugfix/initramfs.cpio.gz $(PS4_USB_RAMIMG)/debugfix/bootargs.txt

$(B)/boot_ramimg.cpio: $(B)/root.stamp bundle/bcd-ramimg.sh
	rm -rf $(B)/root_ramimg && cp -a $(B)/root $(B)/root_ramimg
	bash bundle/bcd-ramimg.sh $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_ramimg/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_ramimg)) > $@
$(B)/boot_ramimg_debug.cpio: $(B)/root.stamp bundle/bcd-ramimg.sh
	rm -rf $(B)/root_ramimg_debug && cp -a $(B)/root $(B)/root_ramimg_debug
	bash bundle/bcd-ramimg.sh --debug $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_ramimg_debug/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_ramimg_debug)) > $@
$(B)/LiberNT-ram.img: $(ISO)/boot.wim $(PS4_HAL) $(USB_SYS) $(PS4_BIN) $(PS4_BIN32) $(PS4_INF) \
		bundle/ps4gpu-drvdb.hivexsh $(MT7668_BIN) $(AMDGPU_BIN) $(FW_README) bundle/build-ramimg.sh | $(B)
	bash bundle/build-ramimg.sh \
		--wim $(ISO)/boot.wim --out $@ \
		--ntfsimg $(NTFSIMG) --mkdiskimg $(MKDISKIMG) --security $(FILESECURITY) \
		--hal $(PS4_HAL) --drvdb bundle/ps4gpu-drvdb.hivexsh \
		--free-mb $(RAMIMG_FREE_MB) \
		--sys "$(USB_SYS)" --bin "$(PS4_BIN)" --bin32 "$(PS4_BIN32)" --inf "$(PS4_INF)" \
		--mt7668 "$(MT7668_BIN)" --amdgpu "$(AMDGPU_BIN)"
$(PS4_USB_RAMIMG)/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_RAMIMG)/initramfs.cpio.gz: $(B)/boot_ramimg.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_RAMIMG)/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s ramimg\n' "$(PS4_CMDLINE)" > $@
$(PS4_USB_RAMIMG)/LiberNT-ram.img: $(B)/LiberNT-ram.img
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_RAMIMG)/debugfix/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_RAMIMG)/debugfix/initramfs.cpio.gz: $(B)/boot_ramimg_debug.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_RAMIMG)/debugfix/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s ramimg\n' "$(PS4_CMDLINE)" > $@

# Persistent USB LiberNT installation (build/ps4-usb-persist/): flashable 2-partition
# MBR disk image (64 MiB FAT32 boot partition + persistent NTFS C: partition) booted
# via EFI_BLOCK_IO_PROTOCOL (usbroot) so drivers/DLLs can be swapped directly on USB.
PS4_USB_PERSIST := $(B)/ps4-usb-persist
ps4-usb-persist: $(PS4_USB_PERSIST)/bzImage $(PS4_USB_PERSIST)/initramfs.cpio.gz \
	$(PS4_USB_PERSIST)/bootargs.txt $(PS4_USB_PERSIST)/LiberNT-usb.img \
	$(PS4_USB_PERSIST)/debugfix/bzImage \
	$(PS4_USB_PERSIST)/debugfix/initramfs.cpio.gz $(PS4_USB_PERSIST)/debugfix/bootargs.txt

$(B)/boot_usbroot.cpio: $(B)/root.stamp bundle/bcd-usbroot.sh
	rm -rf $(B)/root_usbroot && cp -a $(B)/root $(B)/root_usbroot
	bash bundle/bcd-usbroot.sh $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_usbroot/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_usbroot)) > $@
$(B)/boot_usbroot_debug.cpio: $(B)/root.stamp bundle/bcd-usbroot.sh
	rm -rf $(B)/root_usbroot_debug && cp -a $(B)/root $(B)/root_usbroot_debug
	bash bundle/bcd-usbroot.sh --debug $(B)/root/EFI/LiberNT/Boot/BCD $(B)/root_usbroot_debug/EFI/LiberNT/Boot/BCD
	($(call mkcpio,$(B)/root_usbroot_debug)) > $@
$(B)/LiberNT-usb.img: $(ISO)/boot.wim $(B)/stub.bin $(B)/boot_usbroot.cpio $(B)/boot_usbroot_debug.cpio \
		$(PS4_HAL) $(USB_SYS) $(PS4_BIN) $(PS4_BIN32) $(PS4_INF) \
		bundle/ps4gpu-drvdb.hivexsh $(MT7668_BIN) $(AMDGPU_BIN) $(FW_README) bundle/build-usbimg.sh | $(B)
	bash bundle/build-usbimg.sh \
		--wim $(ISO)/boot.wim --out $@ \
		--fatten $(FATTEN) --ntfsimg $(NTFSIMG) --mkdiskimg $(MKDISKIMG) --security $(FILESECURITY) \
		--hal $(PS4_HAL) $(USBIMG_DRVDB) \
		--bzimage $(B)/stub.bin --initramfs $(B)/boot_usbroot.cpio \
		--initramfs-dbg $(B)/boot_usbroot_debug.cpio \
		--cmdline "$(PS4_CMDLINE) usbroot" --efi-root $(B)/root_usbroot \
		--free-mb $(USBIMG_FREE_MB) \
		--sys "$(USB_SYS)" --bin "$(PS4_BIN)" --bin32 "$(PS4_BIN32)" --inf "$(PS4_INF)" \
		--mt7668 "$(MT7668_BIN)" --amdgpu "$(AMDGPU_BIN)"
$(PS4_USB_PERSIST)/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_PERSIST)/initramfs.cpio.gz: $(B)/boot_usbroot.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_PERSIST)/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s usbroot\n' "$(PS4_CMDLINE)" > $@
$(PS4_USB_PERSIST)/LiberNT-usb.img: $(B)/LiberNT-usb.img
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_PERSIST)/debugfix/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_PERSIST)/debugfix/initramfs.cpio.gz: $(B)/boot_usbroot_debug.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4_USB_PERSIST)/debugfix/bootargs.txt: FORCE
	mkdir -p $(@D) && printf '%s usbroot\n' "$(PS4_CMDLINE)" > $@
.PRECIOUS: $(B)/boot_%usb.wim $(B)/boot_%usbtest.wim
$(B)/boot_%usb.wim: $(B)/boot_%.wim $(USB_SYS) $(PS4_BIN) $(PS4_BIN32) $(PS4_INF) bundle/ps4gpu-drvdb.hivexsh $(MT7668_BIN) $(AMDGPU_BIN) $(FW_README)
	rm -rf $@ $@.hv && cp $< $@.tmp && mkdir -p $@.hv
	wimlib-imagex extract $@.tmp 1 $(SYSTEM_HIVE) --dest-dir=$@.hv --no-acls > /dev/null
	hivexsh -w $@.hv/system < bundle/ps4gpu-drvdb.hivexsh
	{ for f in $(USB_SYS); do printf 'add %s /Windows/system32/drivers/%s\n' $$f $${f##*/}; done; \
		for f in $(PS4_BIN); do printf 'add %s /Windows/system32/%s\n' $$f $${f##*/}; done; \
		for f in $(PS4_BIN32); do printf 'add %s /Windows/SysWOW64/%s\n' $$f $${f##*/}; done; \
		for f in $(PS4_INF); do printf 'add %s /Windows/inf/%s\n' $$f $${f##*/}; done; \
		for f in $(MT7668_BIN) $(AMDGPU_BIN); do printf 'add %s /FW/%s\n' $$f $${f##*/}; done; \
		printf 'add %s /FW/README.txt\n' $(FW_README); \
		printf 'add %s %s\n' $@.hv/system $(SYSTEM_HIVE); } | wimlib-imagex update $@.tmp 1 > /dev/null
	rm -rf $@.hv && mv $@.tmp $@
PS4_PCI_QEMU ?= $(abspath $(CURDIR)/../../out/components/ps4pci-qemutest-amd64/pci-qemutest.sys)
$(B)/boot_%usbtest.wim: $(B)/boot_%usb.wim $(PS4_PCI_QEMU)
	rm -f $@ && cp $< $@.tmp
	printf 'add %s /Windows/system32/drivers/pci.sys\n' "$(PS4_PCI_QEMU)" | wimlib-imagex update $@.tmp 1 > /dev/null
	mv $@.tmp $@
$(PS4)/usbtest/bzImage: $(B)/stub.bin
	mkdir -p $(@D) && cp $< $@
$(PS4)/usbtest/initramfs.cpio.gz: $(B)/boot_debug.cpio
	mkdir -p $(@D) && cp $< $@
$(PS4)/usbtest/bootargs.txt: $(B)/boot_liteusbtest_fix.cpio.xz $(B)/mkscatter
	mkdir -p $(@D) && $(B)/mkscatter "$(PS4_CMDLINE)" $< $@

# ---------------------------------------------------------------- tests ----
unit:
	$(TESTS)/unit.sh $(UNIT)

unit-images: images
	REQUIRE_UNIT_IMAGES=1 $(TESTS)/unit.sh

test: all unit $(SCREEN_DEPS)
	$(TESTS)/matrix.sh -j $(JOBS) $(TESTS)/cases.txt
	$(TESTS)/screen.sh

# On-screen console only: text read back from QMP screendumps.
test-screen: all $(SCREEN_DEPS)
	$(TESTS)/screen.sh

test-wim: all $(B)/boot_wim.cpio
	$(TESTS)/matrix.sh -j 1 $(TESTS)/cases-wim.txt

# Full boot of the PS4 bundle to the LiberNT desktop under TCG, checked with a QMP screendump.
test-desktop: all ps4
	$(TESTS)/desktop.sh

# Desktop, then power-off (ACPI power button) and restart (shutdown -r) from
# LiberNT; QEMU is no PS4, so these are the PC paths of the HAL and the stub.
test-power: all ps4
	$(TESTS)/desktop.sh -o $(B)/test/power-off -P off & p=$$!; \
	$(TESTS)/desktop.sh -o $(B)/test/power-reboot -P reboot; r=$$?; wait $$p && exit $$r

# The USB bundle with qemu-xhci shown as the PS4 xHCI: desktop, then input on the USB keyboard/mouse.
test-usb: all $(PS4)/usbtest/bzImage $(PS4)/usbtest/initramfs.cpio.gz $(PS4)/usbtest/bootargs.txt
	$(TESTS)/desktop.sh -u -d ../build/ps4/usbtest -- -vga none -device bochs-display \
		-device qemu-xhci,id=xhci -device usb-kbd,id=ukbd -device usb-mouse,id=umouse

gdb: all
	../../tests/emulator/run.sh -g -p ../$(B)/stub.bin -c ../$(B)/boot.cpio -a debug -s 3600 -l ../$(B)/gdb-serial.log & \
	sleep 1; gdb -q $(B)/stub.elf -ex 'target remote :1234' -ex 'hbreak *0x6000200'; kill %1 2>/dev/null

$(B) $(B)/obj $(B)/obj/disp $(B)/obj/xz:
	mkdir -p $@

clean:
	rm -rf $(B)

-include $(wildcard $(B)/obj/*.d $(B)/obj/disp/*.d $(B)/obj/xz/*.d)
