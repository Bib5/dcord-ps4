# Builds voice_inject.prx, the plugin loaded into the game
# Usage: make -f ps4/prx/Makefile
OO      := $(HOME)/.local/openorbis
LLVM    := /opt/homebrew/opt/llvm@18/bin
CC      := $(LLVM)/clang
LD      := $(LLVM)/ld.lld
FSELF   := $(OO)/bin/macos/create-fself-macos

CFLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c \
           --no-default-config \
           -isysroot $(OO) -isystem $(OO)/include \
           -Ips4/prx -std=gnu11 -O2 -msse4.1 -Wall
LDFLAGS := -m elf_x86_64 -pie --script $(OO)/link.x -e _init --eh-frame-hdr \
           -L$(OO)/lib -lSceLibcInternal -lkernel -lSceAudioOut -lScePad

BDIR    := build/prx
OBJS    := $(BDIR)/crtprx.o $(BDIR)/voice_inject.o

.PHONY: all tests clean

all: $(BDIR)/voice_inject.prx
tests: $(BDIR)/hook_test $(BDIR)/keys_test $(BDIR)/screen_test $(BDIR)/shot_test

$(BDIR):
	mkdir -p $(BDIR)

$(BDIR)/crtprx.o: ps4/prx/crtprx.c | $(BDIR)
	$(CC) --target=x86_64-pc-linux-gnu -ffreestanding -nostdlib -fno-builtin \
	    -fPIC --no-default-config \
	    -isysroot $(OO) -isystem $(OO)/include -c $< -o $@

# The hooks, tried on the Mac through Rosetta: four threads call the function while it is hooked.
$(BDIR)/hook_test: ps4/tests/hook.c ps4/prx/hook.h | $(BDIR)
	cc -arch x86_64 -O2 -Wall -Wextra -o $@ $<
	$@
$(BDIR)/keys_test: ps4/tests/keys.c ps4/prx/keys.h | $(BDIR)
	cc -Wall -Wextra -fsanitize=address,undefined -o $@ $<
	$@
# The probe on the screen: what it remembers and the lines it writes, without a console.
$(BDIR)/screen_test: ps4/tests/screen.c ps4/prx/screen.h | $(BDIR)
	cc -Wall -Wextra -fsanitize=address,undefined -o $@ $<
	$@
# The picture out of the graphics chip's memory: the console's own instructions, through Rosetta.
$(BDIR)/shot_test: ps4/tests/shot.c ps4/prx/shot.h | $(BDIR)
	cc -arch x86_64 -msse4.1 -O1 -Wall -Wextra -fsanitize=address,undefined -o $@ $<
	$@
# What the probe kept (/data/ps4-discord-shot-N.bin), as a picture: shot_view <file> <pitch> <height> [bgr] > picture.ppm
$(BDIR)/shot_view: ps4/tests/shot_view.c ps4/prx/shot.h | $(BDIR)
	cc -O2 -Wall -Wextra -o $@ $<
$(BDIR)/voice_inject.o: ps4/prx/voice_inject.c ps4/prx/hook.h ps4/prx/keys.h ps4/prx/screen.h ps4/prx/shot.h $(BDIR)/hook_test $(BDIR)/keys_test $(BDIR)/screen_test $(BDIR)/shot_test | $(BDIR)
	$(CC) $(CFLAGS) -o $@ $<

$(BDIR)/voice_inject.elf: $(OBJS)
	$(LD) $(BDIR)/voice_inject.o $(BDIR)/crtprx.o -o $@ $(LDFLAGS)

$(BDIR)/voice_inject.prx: $(BDIR)/voice_inject.elf
	OO_PS4_TOOLCHAIN=$(OO) $(FSELF) -in=$< -out=$(BDIR)/voice_inject.oelf --lib=$@ --paid 0x3800000000000011

clean:
	rm -rf $(BDIR)
