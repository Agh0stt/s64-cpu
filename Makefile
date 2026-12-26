CC      = gcc
CFLAGS  = -Wall -Wextra -std=c99 -O2 -I include
LDFLAGS = -lm

LIB_SRC = lib/cpu.c lib/memory.c lib/loader.c lib/disasm.c lib/mmio.c
LIB_OBJ = $(LIB_SRC:.c=.o)
LIB     = libS64.a

EMU_SRC = emu/main.c
EMU     = s64emu

SDL_SRC = emu/sdl_main.c
SDL_EMU = s64emu-sdl
SDL_CFLAGS = $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   = $(shell pkg-config --libs sdl2 2>/dev/null)

AS_SRC  = as64/main.c as64/lexer.c as64/parser.c as64/encoder.c as64/symbols.c
AS      = as

LD_SRC  = ld64/main.c ld64/obj.c ld64/resolve.c ld64/reloc.c ld64/emit.c
LD_BIN  = ld

.PHONY: all lib emu as64 ld64 sdl boot-demo clean

all: lib emu as64 ld64

lib: $(LIB)

$(LIB): $(LIB_OBJ)
	ar rcs $@ $^

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

emu: lib $(EMU_SRC)
	$(CC) $(CFLAGS) $(EMU_SRC) -L. -lS64 $(LDFLAGS) -o $(EMU)

sdl: lib $(SDL_SRC)
	$(CC) $(CFLAGS) $(SDL_CFLAGS) $(SDL_SRC) -L. -lS64 $(SDL_LIBS) $(LDFLAGS) -o $(SDL_EMU)

as64: lib $(AS_SRC)
	$(CC) $(CFLAGS) $(AS_SRC) -L. -lS64 $(LDFLAGS) -o $(AS)

ld64: $(LD_SRC)
	$(CC) $(CFLAGS) $(LD_SRC) -o $(LD_BIN)

# End-to-end cold-boot smoke test: reset vector -> ROM firmware -> disk
# LBA 0 -> raw bootloader at 0x1000. The harness verifies the handoff
# without preloading a program into RAM.
boot-demo: lib as64 ld64
	python3 tools/gen_fw_diskboot.py
	./$(AS) tests/asm/fw_diskboot.s64 -o tests/asm/fw_diskboot.o64
	./$(LD_BIN) --base 0xFFFFFFFFFFFE0000 tests/asm/fw_diskboot.o64 -o tests/asm/fw_diskboot.x64
	./$(AS) tests/asm/bootloader_smoke.s64 --flat -o tests/asm/bootloader_smoke.bin
	python3 tools/mkbootdisk.py tests/asm/bootloader_smoke.bin tests/asm/bootloader_smoke.img
	$(CC) $(CFLAGS) demo/disk_boot_dump.c -L. -lS64 $(LDFLAGS) -o demo/disk_boot_dump
	./demo/disk_boot_dump tests/asm/fw_diskboot.x64 tests/asm/bootloader_smoke.img

clean:
	rm -f $(LIB_OBJ) $(LIB) $(EMU) $(SDL_EMU) $(AS) $(LD_BIN)
