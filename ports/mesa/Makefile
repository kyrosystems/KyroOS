# Invoke inside build/ports/mesa after prepare.py.
ROOT := ../../..
PORT := $(ROOT)/ports/mesa
USER := $(ROOT)/userspace
include sources.mk
G := $(MESA)/src/gallium
AUX := $(G)/auxiliary
SDK := $(MUSL)/stage/usr/include
BASE := -O2 -ffreestanding -fno-stack-protector -fno-pie -mno-red-zone -ffunction-sections -fdata-sections
MFLAGS := $(BASE) -std=gnu99 -fno-strict-aliasing -fno-math-errno -U__linux__ -U__linux -Ulinux \
	-D__kyroos__ -D_GNU_SOURCE -DNDEBUG -DHAVE_STRUCT_TIMESPEC -Dprintf=mesa_printf \
	-Dsprintf=mesa_sprintf -Dfprintf=mesa_fprintf -nostdinc -isystem $(SDK) \
	-isystem $(shell gcc -print-file-name=include) -I$(PORT)/compat -I$(MESA)/include \
	-I$(MESA)/src -I$(MESA)/src/mesa -I$(MESA)/src/mapi -I$(G)/include -I$(AUX) \
	-I$(G)/drivers -I$(G)/winsys/sw
KFLAGS := $(BASE) -std=c11 -I$(USER)/lib/libc -I$(ROOT)/src/include -I$(ROOT)/limine \
	-I$(USER)/lib/libgl -I$(USER)/lib/libvulkan -I$(USER)/lib/kyroos_gfx -I$(PORT)
LDFLAGS := -m elf_x86_64 -nostdlib --gc-sections -T $(USER)/linker.ld

.DEFAULT_GOAL := all
.DELETE_ON_ERROR:
.PHONY: all
all: ../galliumcheck ../galliumgears

include $(AUX)/Makefile.sources
# GNU make patterns have one wildcard. Filter by directory first and then by extension.
DRAW := $(filter %.c,$(filter draw/% tgsi/% cso_cache/% translate/%,$(C_SOURCES)))
UTIL := $(addprefix util/u_,bitmask blitter cpu_detect debug dl draw draw_quad \
	format format_etc format_fake format_latc format_other format_rgtc format_s3tc \
	format_table format_yuv format_zs framebuffer helpers math pstipple sampler \
	simple_shaders surface texture tile transfer upload_mgr vbuf)
AUX_FILES := $(addprefix $(AUX)/,$(DRAW) $(addsuffix .c,$(UTIL)) vl/vl_stubs.c)
include $(G)/drivers/softpipe/Makefile.sources
DRIVER_FILES := $(addprefix $(G)/drivers/softpipe/,$(filter %.c,$(C_SOURCES)))
SOURCES := $(AUX_FILES) $(DRIVER_FILES) $(G)/winsys/sw/null/null_sw_winsys.c \
	$(MESA)/src/util/format_srgb.c $(MESA)/src/util/rgtc.c
OBJECTS := $(patsubst $(MESA)/%.c,obj/%.o,$(SOURCES))
SDK_OBJECTS := $(shell $(MAKE) -s -C $(USER) --no-print-directory sdk-objects)
LIBC := $(addprefix $(USER)/,$(filter-out lib/libc/math.o,$(filter lib/libc/%,$(SDK_OBJECTS))))
GFX := $(addprefix $(USER)/,$(filter lib/kyroos_gfx/% lib/libvulkan/% lib/libgl/glu.o,$(SDK_OBJECTS)))
MATH := $(MUSL)/lib/kyromath.a
GROUP := --start-group libgallium.a $(LIBC) $(MATH) --end-group

$(MUSL)/config.mak: $(PORT)/Makefile $(PORT)/musl.mk
	cd $(MUSL) && ./configure --disable-shared CFLAGS='$(BASE)'
$(SDK)/.ready: $(MUSL)/config.mak
	+$(MAKE) -s -C $(MUSL) install-headers prefix=/usr DESTDIR=stage
	touch $@
$(MATH): $(MUSL)/config.mak $(PORT)/musl.mk | $(SDK)/.ready
	+$(MAKE) -s -C $(MUSL) -f ../../../../ports/mesa/musl.mk lib/kyromath.a

obj/%.o: $(MESA)/%.c $(PORT)/Makefile sources.mk | $(SDK)/.ready
	@mkdir -p $(@D)
	@gcc $(MFLAGS) -MMD -MP -c $< -o $@
libgallium.a: $(OBJECTS)
	ar rcs $@ $^

# Gallium sees target-sized math declarations; the native bridge and the GL
# frontend use KyroOS headers and its existing crt0 and framebuffer library.
triangle.o: $(PORT)/triangle.c $(PORT)/Makefile sources.mk | $(SDK)/.ready
	gcc $(MFLAGS) -MMD -MP -c $< -o $@
target.o: $(PORT)/target.c $(PORT)/Makefile sources.mk | $(SDK)/.ready
	gcc $(MFLAGS) -I$(USER)/lib/libgl -I$(PORT) -MMD -MP -c $< -o $@
os.o: $(PORT)/os.c $(PORT)/Makefile
	gcc $(KFLAGS) -MMD -MP -c $< -o $@
gears.o: $(USER)/gears/main.c $(PORT)/Makefile
	gcc $(KFLAGS) -DKYRO_MESA_SOFTPIPE -MMD -MP -c $< -o $@
gl.o: $(USER)/lib/libgl/gl.c $(PORT)/Makefile
	gcc $(KFLAGS) -DKYRO_MESA_SOFTPIPE -MMD -MP -c $< -o $@
crt0.o: $(USER)/crt0.asm
	nasm -f elf64 $< -o $@

../galliumcheck: crt0.o triangle.o os.o libgallium.a $(LIBC) $(MATH) $(USER)/linker.ld
	ld $(LDFLAGS) -o $@ crt0.o triangle.o os.o $(GROUP)
../galliumgears: crt0.o gears.o gl.o target.o os.o libgallium.a $(GFX) $(LIBC) $(MATH) $(USER)/linker.ld
	ld $(LDFLAGS) -o $@ crt0.o gears.o gl.o target.o os.o $(GFX) $(GROUP)

-include $(OBJECTS:.o=.d) triangle.d target.d os.d gears.d gl.d
