# Invoke inside build/ports/mesa after prepare.py.
ROOT := ../../..
PORT := $(ROOT)/ports/mesa
USER := $(ROOT)/userspace
BASH_PORT := $(ROOT)/ports/bash
include sources.mk
G := $(MESA)/src/gallium
BASE := -O2 -mno-red-zone -fno-stack-protector -fno-pie -ffunction-sections -fdata-sections
SDK_CFLAGS := $(BASE) -nostdinc -isystem sdk/include -isystem $(shell gcc -print-file-name=include)
PIPE_FLAGS := -DNDEBUG -D_GNU_SOURCE -D__kyroos__ -DHAVE_PTHREAD -I$(MESA)/include \
	-I$(MESA)/src -I$(MESA)/src/mesa -I$(MESA)/src/mapi -I$(G)/include -I$(G)/auxiliary \
	-I$(G)/drivers -I$(G)/winsys/sw
KFLAGS := $(BASE) -std=c11 -ffreestanding -I$(USER)/lib/libc -I$(ROOT)/src/include -I$(ROOT)/limine \
	-I$(USER)/lib/libgl -I$(USER)/lib/libvulkan -I$(USER)/lib/kyroos_gfx
SDK_OBJECTS := $(shell $(MAKE) -s -C $(USER) --no-print-directory sdk-objects)
GFX := $(addprefix $(USER)/,$(filter lib/kyroos_gfx/% lib/libvulkan/% lib/libgl/glu.o lib/libc/print.o,$(SDK_OBJECTS)))
MESA_JOBS ?= 8
SDK_DEPS := $(PORT)/build-sdk.py $(PORT)/screen.c $(PORT)/cxx/new $(PORT)/cxx/runtime.cpp \
	$(BASH_PORT)/prepare-musl.py $(BASH_PORT)/start.inc $(BASH_PORT)/syscalls.c $(ROOT)/src/include/sysnum.h

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.PHONY: all
all: ../galliumcheck ../galliumgears

sdk/ready: sources.mk $(SDK_DEPS)
	python3 $(PORT)/build-sdk.py $(MESA) $(MUSL) sdk --jobs $(MESA_JOBS)

triangle.o: $(PORT)/triangle.c $(PORT)/Makefile sdk/ready
	gcc $(SDK_CFLAGS) $(PIPE_FLAGS) -MMD -MP -c $< -o $@
check-gl.o: $(PORT)/check-gl.c $(PORT)/Makefile sdk/ready
	gcc $(SDK_CFLAGS) -MMD -MP -c $< -o $@
framebuffer.o: $(PORT)/framebuffer.c $(PORT)/Makefile sdk/ready
	gcc $(SDK_CFLAGS) -I$(USER)/lib/kyroos_gfx -MMD -MP -c $< -o $@
gears.o: $(USER)/gears/main.c $(PORT)/Makefile
	gcc $(KFLAGS) -DKYRO_MESA_SOFTPIPE -MMD -MP -c $< -o $@

../galliumcheck: triangle.o sdk/ready $(PORT)/link.py
	python3 $(PORT)/link.py sdk $@ triangle.o
../galliumgears: gears.o framebuffer.o check-gl.o $(GFX) sdk/ready $(PORT)/link.py
	python3 $(PORT)/link.py sdk $@ gears.o framebuffer.o check-gl.o $(GFX)

-include triangle.d framebuffer.d check-gl.d gears.d
