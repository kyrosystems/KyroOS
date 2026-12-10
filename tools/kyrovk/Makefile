OUT := ../../build/kyrovk
CFLAGS ?= -O2 -Wall -Wextra
all: $(OUT)/renderer

$(OUT)/%.h: scene.%
	@mkdir -p $(OUT)
	glslangValidator -V --vn $*_code $< -o $@

$(OUT)/renderer: renderer.c ../../src/include/kyro_gpu.h $(OUT)/vert.h $(OUT)/frag.h
	$(CC) $(CFLAGS) -std=gnu11 -I$(OUT) $< -lvulkan -o $@
