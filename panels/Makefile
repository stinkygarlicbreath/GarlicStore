# Panels. `make host` builds a desktop test version; `./build.sh` cross-compiles for the Miyoo.
SRC = src/main.c src/draw.c src/book.c src/cache.c third_party/dmc_unrar_impl.c
WEBP_SRC = $(wildcard third_party/libwebp/src/dec/*.c third_party/libwebp/src/dsp/*.c third_party/libwebp/src/utils/*.c)
CFLAGS_COMMON = -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-misleading-indentation -Isrc

host: build/panels-host
build/libwebp-host.a: $(WEBP_SRC)
	@mkdir -p build/webp-host
	cd build/webp-host && for f in $(WEBP_SRC); do $(CC) -O2 -I../../third_party/libwebp -c ../../$$f -o $$(basename $$f .c).o || exit 1; done
	ar rcs $@ build/webp-host/*.o
build/panels-host: $(SRC) src/*.h build/libwebp-host.a
	$(CC) -O2 -g $(CFLAGS_COMMON) $(SRC) build/libwebp-host.a -o $@ $$(sdl2-config --cflags --libs) -lpthread -lm

# Cross build. CROSS_COMPILE and SDL2_INCLUDE are set by build.sh.
MIYOO_CC = $(CROSS_COMPILE)gcc
MIYOO_FLAGS = -O2 -marm -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffunction-sections -fdata-sections
miyoo: package/Panels/panels
build/libwebp-miyoo.a: $(WEBP_SRC)
	@mkdir -p build/webp-miyoo
	cd build/webp-miyoo && for f in $(WEBP_SRC); do $(MIYOO_CC) $(MIYOO_FLAGS) -I../../third_party/libwebp -c ../../$$f -o $$(basename $$f .c).o || exit 1; done
	$(CROSS_COMPILE)ar rcs $@ build/webp-miyoo/*.o
package/Panels/panels: $(SRC) src/*.h build/libwebp-miyoo.a
	$(MIYOO_CC) $(MIYOO_FLAGS) $(CFLAGS_COMMON) -I$(SDL2_INCLUDE) -D_REENTRANT -DSDL_DISABLE_IMMINTRIN_H -DSDL_DISABLE_MMINTRIN_H -DSDL_DISABLE_XMMINTRIN_H -DSDL_DISABLE_EMMINTRIN_H -DSDL_DISABLE_PMMINTRIN_H $(SRC) build/libwebp-miyoo.a -o $@ \
	  -Lpackage/Panels/lib -l:libSDL2-2.0.so.0 -Wl,--gc-sections \
	  -Wl,--unresolved-symbols=ignore-in-shared-libs -lpthread -lm
	$(CROSS_COMPILE)strip $@

.PHONY: host miyoo
