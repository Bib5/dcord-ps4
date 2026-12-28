# Packaging the app, apart: a change here does not rebuild everything.
# create-gp4 always writes the same folders under assets; we replace them with ours (fonts, art).
# Signed as a game (paid ...11). As a system process (...35, like the Piglet sample), the console no
# longer loads libSceVideoOut by itself and the app crashes at its first call.
# TEST=1: the second app, which installs beside the first one (another title); see dcord_test.h.
TITLE_ID := DCPS0000$(if $(TEST),2,1)
TITLE_NAME := Dcord PS4$(if $(TEST), (test))
CONTENT_ID := IV0000-$(TITLE_ID)_00-DCORDPS4PORT0000
VERSION := 01.20
# A new folder for each package: nothing is deleted and no old files stay in the package.
PKG := build/pkg-$(shell date +%m%d-%H%M%S)
TOOL := $(OO)/bin/macos
APP_OBJ := $(DAVE_LIBS) $(OBJ) $(CORE_OBJ) $(B)/core/ps4/ui/core_link.c.o $(B)/core/ps4/ui/realloc.c.o $(addprefix $(B)/,ps4/ui/main.cpp.o ps4/ui/once.cpp.o ps4/ui/bench.cpp.o ps4/ui/remote_art.cpp.o ps4/ui/video.cpp.o ps4/ui/video_dec.cpp.o ps4/ui/stream_view.cpp.o ps4/ui/clip.cpp.o ps4/ui/mp4.cpp.o $(FAAD_SRC:%=%.o) ps4/ui/system.cpp.o ps4/ui/mic.cpp.o ps4/ui/ogg_opus.cpp.o ps4/ui/voice_note.cpp.o app/src/platform/ps5/pad.cpp.o app/src/platform/ps5/voice_audio.cpp.o app/src/platform/ps5/audio_out.cpp.o)
# The background program: the second app has one of its own.
PROGRAM := build/ui-ps4$(if $(TEST),-test)/ingame.elf
SFO := $(TOOL)/PkgTool.Core sfo_setentry $(PKG)/sce_sys/param.sfo

.PHONY: elf pkg inside assets
elf: $(B)/app.elf
# OpenOrbis's script keeps every table of functions, and so the unused libraries too.
$(B)/link.x: $(OO)/link.x
	sed 's/KEEP(\(\*(.data.rel.ro[^)]*)\))/\1/' $< > $@
$(B)/app.elf: $(APP_OBJ) | $(B)/link.x
	@echo "LD $@"; $(LLVM)/ld.lld -m elf_x86_64 -pie --script $(B)/link.x --gc-sections --eh-frame-hdr -L$(OO)/lib $(filter-out %.a,$^) \
		--start-group $(DAVE_LIBS) --end-group -lc -lkernel -lc++ -lSceVideoOut -lScePad -lSceUserService -lSceSystemService -lSceNet -lSceAudioIn -lSceAudioOut --wrap=clock_gettime --wrap=realloc $(OO)/lib/crt1.o -o $@
	@python3 ps4/ui/scrub.py $@
pkg: $(B)/app.elf
	python3 ps4/ui/check_libs.py $(LLVM)/llvm-readelf $<
	mkdir -p $(PKG)/sce_sys/about $(PKG)/sce_module
	$(TOOL)/create-fself-macos -in=$(B)/app.elf -out=$(B)/app.oelf --eboot $(PKG)/eboot.bin --paid 0x3800000000000011
	cp $(OO)/samples/graphics/sce_module/*.prx $(PKG)/sce_module/
	cp $(OO)/samples/graphics/sce_sys/about/right.sprx $(PKG)/sce_sys/about/
ifdef TEST
	# The two stand side by side in the console's menu, so this one is grey with a band under it: nobody starts
	# the wrong app. (Homebrew's ffmpeg has no drawtext, hence no word on it; the console writes the title below.)
	ffmpeg -v error -y -i app/sce_sys/icon0.png -vf "hue=s=0.15,drawbox=y=ih-104:h=104:color=0xff7a59@0.95:t=fill" $(PKG)/sce_sys/icon0.png
else
	cp app/sce_sys/icon0.png $(PKG)/sce_sys/
endif
	$(MAKE) -f ps4/ui/Makefile TITLE=1 TEST=$(TEST) assets ASSETS=$(PKG)/assets
	$(TOOL)/PkgTool.Core sfo_new $(PKG)/sce_sys/param.sfo
	$(SFO) APP_TYPE --type Integer --maxsize 4 --value 1
	$(SFO) APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(SFO) ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(SFO) CATEGORY --type Utf8 --maxsize 4 --value gde
	$(SFO) CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(SFO) DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(SFO) FORMAT --type Utf8 --maxsize 4 --value obs
	$(SFO) SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(SFO) TITLE --type Utf8 --maxsize 128 --value '$(TITLE_NAME)'
	$(SFO) TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(SFO) VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'
	cd $(PKG) && $(TOOL)/create-gp4 -out app.gp4 --content-id=$(CONTENT_ID) --files "$$(find eboot.bin sce_sys sce_module assets -type f | tr '\n' ' ')" && \
		sed -i '' -e 's/<dir targ_name="images" \/>/<dir targ_name="art" \/>/' -e 's/<dir targ_name="audio" \/>/<dir targ_name="audio"><dir targ_name="sfx"><dir targ_name="glass" \/><dir targ_name="paper" \/><\/dir><\/dir>/' -e '/targ_name="videos"/d' -e '/targ_name="misc"/d' app.gp4 && \
		$(TOOL)/PkgTool.Core pkg_build app.gp4 .
	@ls -l $(PKG)/*.pkg

# What the app reads while it runs, the background program included.
assets:
	mkdir -p $(ASSETS)/fonts $(ASSETS)/art $(ASSETS)/audio/sfx
	cp app/assets/fonts/nunito-*.huifont app/assets/fonts/dejavu-sans-mono.huifont app/assets/fonts/*.ttf $(ASSETS)/fonts/
	$(MAKE) -f ps4/ui/Makefile TITLE= PS4= TEST= build/ui-mac/emoji.pack
	cp build/ui-mac/emoji.pack $(ASSETS)/art/
	$(MAKE) -f ps4/ui/Makefile TITLE= PS4=1 TEST=$(TEST) $(PROGRAM)
	python3 -c "import sys, zlib; open(sys.argv[2], 'wb').write(zlib.compress(open(sys.argv[1], 'rb').read(), 9))" $(PROGRAM) $(ASSETS)/ingame.z
	strings - $(PROGRAM) | sed -n 's/^DCORD-BUILD //p' | tr -d '\n' > $(ASSETS)/ingame.txt && test -s $(ASSETS)/ingame.txt
	cp -R app/assets/audio/sfx/glass app/assets/audio/sfx/paper $(ASSETS)/audio/sfx/

# For another app (ps4/ui/inside.hpp): build/inside/dcord.o and build/inside/assets. Only the names in
# inside.hpp can be seen from outside, so nothing here meets a name of the other app. Its link needs
# --wrap=clock_gettime, the libraries of app.elf above, and check_libs.py.
INSIDE_OBJ := $(filter-out %/main.cpp.o %/system.cpp.o %/bench.cpp.o,$(filter %.o,$(APP_OBJ))) $(B)/inside/main.o $(B)/inside/system.o
$(B)/inside/%.o: ps4/ui/%.cpp ps4/ui/pkg.mk
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Wno-deprecated-declarations $(FLAGS) -DDCORD_INSIDE -c $< -o $@
-include $(wildcard $(B)/inside/*.d)
build/inside/dcord.o: $(DAVE_LIBS) $(INSIDE_OBJ)
	@mkdir -p $(@D)
	@echo "LD $@"; $(LLVM)/ld.lld -m elf_x86_64 -r -o $(B)/inside/all.o $(INSIDE_OBJ) --start-group $(DAVE_LIBS) --end-group
	@$(LLVM)/llvm-nm -g $(B)/inside/all.o | awk '$$(NF-1) == "C" || ($$(NF-1) != "U" && $$NF ~ /^(_ZN5dcord|__wrap_(clock_gettime|realloc)$$)/) {print $$NF}' > $(B)/inside/names # C: without a place yet
	@$(LLVM)/llvm-objcopy --redefine-sym realloc=__wrap_realloc $(B)/inside/all.o # as --wrap does; the other app keeps its own realloc
	@$(LLVM)/llvm-objcopy -R .group --keep-global-symbols=$(B)/inside/names $(B)/inside/all.o $@
	@python3 ps4/ui/scrub.py $@
inside: build/inside/dcord.o
	$(MAKE) -f ps4/ui/Makefile TITLE=1 assets ASSETS=build/inside/assets
