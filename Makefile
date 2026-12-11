TOOLCHAIN_PREFIX ?= x86_64-linux-gnu-
CC = $(TOOLCHAIN_PREFIX)gcc
LD = ld
AS = nasm

ifneq ($(filter mesa textutils,$(MAKECMDGOALS)),)
ifeq ($(filter-out mesa textutils,$(MAKECMDGOALS)),)
KEEP_BUILD := 1
endif
endif

# skip inc on run/clean
ifeq ($(filter run run-gpu run-cpu run-virgl clean,$(MAKECMDGOALS))$(KEEP_BUILD),)
_BUILD_INC := $(shell \
	current_build=$$(grep "#define KYROOS_VERSION_BUILD" src/include/version.h | sed 's/[^0-9]//g'); \
	new_build=$$((current_build + 1)); \
	sed "s/#define KYROOS_VERSION_BUILD \".*\"/#define KYROOS_VERSION_BUILD \"$$new_build\"/" src/include/version.h > src/include/version.h.tmp && \
	mv src/include/version.h.tmp src/include/version.h \
)
endif

LDFLAGS = -T linker.ld -nostdlib -z noexecstack -z separate-code
BUILD_DIR = build
KPM_REPO ?= packages/manifests
OUTPUT_DIR = isofiles
VERSION_TAG = $(shell grep "#define KYROOS_VERSION_MAJOR" src/include/version.h | sed 's/[^0-9]//g').$(shell grep "#define KYROOS_VERSION_MINOR" src/include/version.h | sed 's/[^0-9]//g').$(shell grep "#define KYROOS_VERSION_PATCH" src/include/version.h | sed 's/[^0-9]//g')
CODENAME = $(shell grep "#define KYROOS_CODENAME" src/include/version.h | sed 's/.*"\(.*\)".*/\1/')
BUILD_NUM = $(shell grep "#define KYROOS_VERSION_BUILD" src/include/version.h | sed 's/[^0-9]//g')
OS_VERSION = $(VERSION_TAG)-$(CODENAME)
# cflags
K_CFLAGS = -Wall -Wextra -std=c11 -ffreestanding -O2 -Isrc/include \
           -mcmodel=kernel -mno-red-zone -m64 -nostdlib -fno-stack-protector \
           -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -fno-builtin \
           -mno-sse -mno-sse2 -mno-mmx -mno-80387 -fno-pic -fno-pie \
           -DOS_VERSION="\"$(OS_VERSION)\""
ISO_FILENAME = KyroOS-$(VERSION_TAG)-$(BUILD_NUM).iso

# boot objs
K_BOOT_OBJS = $(BUILD_DIR)/boot/boot.o $(BUILD_DIR)/boot/gdt_flush.o $(BUILD_DIR)/boot/isr_stubs.o \
              $(BUILD_DIR)/boot/long_mode_entry.o $(BUILD_DIR)/boot/switch.o $(BUILD_DIR)/boot/userspace_exit_stub.o

K_SRCS = $(wildcard src/kernel/*.c)
K_OBJS = $(patsubst src/kernel/%.c, $(BUILD_DIR)/kernel/%.o, $(K_SRCS))

# qemu flags
QEMU_BASE_FLAGS = -machine accel=kvm:tcg -cdrom $(ISO_FILENAME) -serial stdio -no-reboot \
             -device e1000,netdev=net0 \
             -netdev user,id=net0,hostname=kyroos,dns=8.8.8.8,ipv6-net=fd42:4b79:726f::/64 \
             -device virtio-rng-pci,disable-modern=on,disable-legacy=off
QEMU_FLAGS = $(QEMU_BASE_FLAGS) -display sdl

.PHONY: all clean run run-gpu run-cpu run-virgl iso userspace modules

all: iso

userspace:
	+@$(MAKE) -C userspace all

modules:
	+@set -e; for dir in $(dir $(wildcard modules/*/Makefile)); do $(MAKE) -C "$$dir"; done

run:
	@python3 tools/kyrovk/run.py --auto -m 512M $(QEMU_FLAGS)

run-gpu:
	@python3 tools/kyrovk/run.py -m 512M $(QEMU_FLAGS)

run-virgl:
	@qemu-system-x86_64 -m 512M $(QEMU_BASE_FLAGS) -vga none -device virtio-vga-gl -display sdl,gl=on

run-cpu:
	@qemu-system-x86_64 -m 512M $(QEMU_FLAGS)

.PHONY: mesa
mesa: userspace
	@mkdir -p build/ports/mesa
	@cd build/ports/mesa && python3 ../../../ports/mesa/prepare.py $(MESA_PREPARE_FLAGS)
	+@$(MAKE) -C build/ports/mesa -f ../../../ports/mesa/Makefile
	@mkdir -p build/isodir/bin
	@cp build/ports/galliumcheck build/ports/galliumgears build/isodir/bin/

.PHONY: textutils
textutils: mesa
	@python3 ports/textutils/build.py $(TEXTUTILS_FLAGS)

iso: textutils modules $(BUILD_DIR)/kernel/kyroos.elf
	@printf "NAME=KyroOS\nVERSION=%s\nCODENAME=%s\nBUILD=%s\nPRETTY_NAME=KyroOS %s %s\n" \
		"$(VERSION_TAG)" "$(CODENAME)" "$(BUILD_NUM)" "$(VERSION_TAG)" "$(CODENAME)" > etc/os-version
	@mkdir -p $(BUILD_DIR)/isodir/boot/limine $(BUILD_DIR)/isodir/EFI/BOOT $(BUILD_DIR)/isodir/etc $(BUILD_DIR)/isodir/lib/modules
	@cp $(BUILD_DIR)/kernel/kyroos.elf $(BUILD_DIR)/isodir/boot/kernel.elf
	@cp limine.conf $(BUILD_DIR)/isodir/boot/limine/
	@cp etc/* $(BUILD_DIR)/isodir/etc/
	@mkdir -p $(BUILD_DIR)/isodir/etc/kpm
	@python3 tools/kpm_repo.py "$(KPM_REPO)" --stage $(BUILD_DIR)/isodir/etc/kpm >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@cp modules/*/*.ko $(BUILD_DIR)/isodir/lib/modules/
	@for f in $(BUILD_DIR)/isodir/bin/*; do \
		echo "    module_path: boot():/bin/$$(basename $$f)" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf; \
	done
	@for f in etc/*; do \
		echo "    module_path: boot():/etc/$$(basename $$f)" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf; \
	done
	@for f in modules/*/*.ko; do \
		echo "    module_path: boot():/lib/modules/$$(basename $$f)" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf; \
	done
	@echo "    module_path: boot():/boot/kernel.elf" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@echo "    module_path: boot():/boot/limine/limine.conf" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@echo "    module_path: boot():/boot/limine/BOOTX64.EFI" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@echo "    module_path: boot():/boot/limine/limine-bios.sys" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@echo "    module_path: boot():/boot/limine/limine-bios-cd.bin" >> $(BUILD_DIR)/isodir/boot/limine/limine.conf
	@cp limine/BOOTX64.EFI limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin $(BUILD_DIR)/isodir/boot/limine/
	@cp limine/BOOTX64.EFI $(BUILD_DIR)/isodir/EFI/BOOT/BOOTX64.EFI
	@xorriso -as mkisofs -R -J -iso-level 3 -volid "KYROOS" \
		-b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(BUILD_DIR)/isodir -o $(ISO_FILENAME)
	@limine/limine bios-install $(ISO_FILENAME) 2>/dev/null || true
	@echo "ISO created: $(ISO_FILENAME)"

$(BUILD_DIR)/kernel/kyroos.elf: $(K_BOOT_OBJS) $(K_OBJS)
	@$(LD) -T linker.ld -o $@ $^ -m elf_x86_64

$(BUILD_DIR)/kernel/kyrofs.o: src/kernel/kyrofs_root.inc

$(BUILD_DIR)/kernel/%.o: src/kernel/%.c $(wildcard src/include/*.h)
	@mkdir -p $(@D)
	@$(CC) $(K_CFLAGS) -c $< -o $@

$(BUILD_DIR)/boot/%.o: src/boot/%.asm
	@mkdir -p $(@D)
	@$(AS) -f elf64 $< -o $@

clean:
	@rm -rf $(BUILD_DIR) $(OUTPUT_DIR)
	@make -C userspace clean