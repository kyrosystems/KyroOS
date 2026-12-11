CC = gcc
AS = nasm
LD = ld

CFLAGS = -ffunction-sections -fdata-sections -O2 -mno-red-zone -Wall -Wextra -std=c11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
         -Ilib/libc -Ilib/kyroos_gfx -Ilib/tui -Ilib/libgl -Ilib/libgl/include -Ilib/libvulkan -Ilib/libtls -Ilib -I../src/include -I../limine
LDFLAGS = --gc-sections -T linker.ld -nostdlib

# Find all app directories
APPS = $(patsubst %/main.c,%,$(wildcard */main.c))
BIN_DIR = ../build/isodir/bin

# Library objects
LIBC_OBJS = lib/libc/dirent.o lib/libc/utc.o lib/libc/account.o lib/monocypher/monocypher.o lib/libc/posix.o lib/libc/chk.o lib/libc/errno.o lib/libc/print.o lib/libc/puts.o \
            lib/libc/stdlib.o lib/libc/string.o lib/libc/strlen.o lib/libc/dns.o lib/libc/inet.o lib/libc/math.o lib/libc/stdio.o
GFX_OBJS  = $(patsubst %.c,%.o,$(wildcard lib/kyroos_gfx/*.c))
TUI_OBJS  = $(patsubst %.c,%.o,$(wildcard lib/tui/*.c))
GL_OBJS   = $(patsubst %.c,%.o,$(wildcard lib/libgl/*.c))
VK_OBJS   = $(patsubst %.c,%.o,$(wildcard lib/libvulkan/*.c))
TLS_OBJS  = $(patsubst %.c,%.o,$(wildcard lib/libtls/*.c))
MBED_DIR := lib/mbedtls
MBED_OBJS := $(patsubst %.c,%.o,$(wildcard $(MBED_DIR)/library/*.c))
MBED_FLAGS := -I../build/tls $(filter-out -I%,$(CFLAGS)) -I$(MBED_DIR)/include -I$(MBED_DIR) -I$(MBED_DIR)/library -DMBEDTLS_CONFIG_FILE='"kyro_config.h"'
LIB_OBJS  = $(LIBC_OBJS) $(GFX_OBJS) $(TUI_OBJS) $(GL_OBJS) $(VK_OBJS) $(TLS_OBJS) $(MBED_OBJS)

.PHONY: all clean $(APPS) libs

all: libs $(APPS) bash-port

.PHONY: bash-port
bash-port:
	@python3 ../ports/bash/build.py --output "$(BIN_DIR)/bash"

libs: $(LIB_OBJS)

.PHONY: sdk-objects
sdk-objects:
	@echo $(LIB_OBJS)

TLS_ROOTS := $(MBED_DIR)/roots/isrg1.der $(MBED_DIR)/roots/isrg2.der $(MBED_DIR)/roots/sectigo-e46.der
../build/tls/trust_roots.h: Makefile ../tools/tls_roots.py $(MBED_DIR)/distrust.sha256 $(TLS_ROOTS)
	@python3 ../tools/tls_roots.py $@ $(MBED_DIR)/distrust.sha256 $(TLS_ROOTS)

lib/libtls/verify.o: ../build/tls/trust_roots.h

$(MBED_OBJS) lib/libtls/verify.o: %.o: %.c Makefile $(MBED_DIR)/kyro_config.h $(wildcard $(MBED_DIR)/include/mbedtls/*.h $(MBED_DIR)/library/*.h)
	@$(CC) $(MBED_FLAGS) -c $< -o $@

$(TLS_OBJS): $(wildcard lib/libtls/*.h)

%.o: %.c Makefile $(wildcard lib/monocypher/*.h lib/libc/*.h lib/libc/arpa/*.h lib/libc/netinet/*.h lib/kyroos_gfx/*.h lib/libvulkan/*.h lib/libvulkan/vulkan/*.h lib/libgl/GL/*.h ../src/include/*.h)
	@echo "Compiling $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(APPS): $(LIB_OBJS)
	@mkdir -p $(BIN_DIR)
	@echo "Building userspace app: $@"
	@$(AS) -f elf64 crt0.asm -o $@_crt0.o
	@set -e; for f in $@/*.c; do \
		$(CC) $(CFLAGS) -c $$f -o $${f%.c}.o; \
	done
	@$(LD) $(LDFLAGS) -o $(BIN_DIR)/$@ $@_crt0.o $@/*.o $(LIB_OBJS)
	@rm -f $@/*.o $@_crt0.o

clean:
	@rm -rf $(BIN_DIR)/*
	@rm -f $(LIB_OBJS) *.o */*.o lib/*/*.o
