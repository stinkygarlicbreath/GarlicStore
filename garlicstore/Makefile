# Garlic Store. `make host` builds a desktop test version; `./build.sh` cross-compiles for the Miyoo.
SRC = src/main.c src/draw.c src/json.c src/image.c
CFLAGS_COMMON = -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Isrc

host: build/garlicstore-host
build/garlicstore-host: $(SRC) src/*.h
	@mkdir -p build
	$(CC) -O2 -g $(CFLAGS_COMMON) $(SRC) -o $@ $$(sdl2-config --cflags --libs) -lm

# Cross build. CROSS_COMPILE and SDL2_INCLUDE are set by build.sh.
MIYOO_CC = $(CROSS_COMPILE)gcc
MIYOO_FLAGS = -Os -marm -mtune=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard -ffunction-sections -fdata-sections
miyoo: package/GarlicStore/garlicstore
package/GarlicStore/garlicstore: $(SRC) src/*.h
	$(MIYOO_CC) $(MIYOO_FLAGS) $(CFLAGS_COMMON) -I$(SDL2_INCLUDE) -D_REENTRANT -DSDL_DISABLE_IMMINTRIN_H -DSDL_DISABLE_MMINTRIN_H -DSDL_DISABLE_XMMINTRIN_H -DSDL_DISABLE_EMMINTRIN_H -DSDL_DISABLE_PMMINTRIN_H $(SRC) -o $@ \
	  -Lpackage/GarlicStore/lib -l:libSDL2-2.0.so.0 -Wl,--gc-sections \
	  -Wl,--unresolved-symbols=ignore-in-shared-libs -lpthread -lm
	$(CROSS_COMPILE)strip $@

.PHONY: host miyoo
