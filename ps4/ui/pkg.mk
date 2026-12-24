# Packaging the app, apart: a change here does not rebuild everything.
# create-gp4 always writes the same folders under assets; we replace them with ours (fonts, art).
# Signed as a game (paid ...11). As a system process (...35, like the Piglet sample), the console no
# longer loads libSceVideoOut by itself and the app crashes at its first call.
# TEST=1: the second app, which installs beside the first one (another title) and shares its account.
TITLE_ID := DCPS0000$(if $(TEST),2,1)
TITLE_NAME := Dcord PS4$(if $(TEST), (test))
CONTENT_ID := IV0000-$(TITLE_ID)_00-DCORDPS4PORT0000
VERSION := 01.00
# A new folder for each package: nothing is deleted and no old files stay in the package.
PKG := build/pkg-$(shell date +%m%d-%H%M%S)
TOOL := $(OO)/bin/macos
APP_OBJ := $(DAVE_LIBS) $(OBJ) $(CORE_OBJ) $(B)/core/ps4/ui/core_link.c.o $(addprefix $(B)/,ps4/ui/main.cpp.o ps4/ui/bench.cpp.o ps4/ui/capture_probe.cpp.o ps4/ui/remote_art.cpp.o ps4/ui/video.cpp.o ps4/ui/video_dec.cpp.o ps4/ui/stream_view.cpp.o ps4/ui/clip.cpp.o ps4/ui/mp4.cpp.o $(FAAD_SRC:%=%.o) ps4/ui/system.cpp.o ps4/ui/mic.cpp.o ps4/ui/ogg_opus.cpp.o ps4/ui/voice_note.cpp.o app/src/platform/ps5/pad.cpp.o app/src/platform/ps5/voice_audio.cpp.o app/src/platform/ps5/audio_out.cpp.o)
SFO := $(TOOL)/PkgTool.Core sfo_setentry $(PKG)/sce_sys/param.sfo

.PHONY: elf pkg
elf: $(B)/app.elf
# OpenOrbis's script keeps every table of functions, and so the unused libraries too.
$(B)/link.x: $(OO)/link.x
	sed 's/KEEP(\(\*(.data.rel.ro[^)]*)\))/\1/' $< > $@
$(B)/app.elf: $(APP_OBJ) | $(B)/link.x
	@echo "LD $@"; $(LLVM)/ld.lld -m elf_x86_64 -pie --script $(B)/link.x --gc-sections --eh-frame-hdr -L$(OO)/lib $(filter-out %.a,$^) \
		--start-group $(DAVE_LIBS) --end-group -lc -lkernel -lc++ -lSceVideoOut -lScePad -lSceUserService -lSceSystemService -lSceNet -lSceAudioIn -lSceAudioOut --wrap=clock_gettime $(OO)/lib/crt1.o -o $@
	@python3 ps4/ui/scrub.py $@
pkg: $(B)/app.elf
	python3 ps4/ui/check_libs.py $(LLVM)/llvm-readelf $<
	mkdir -p $(PKG)/sce_sys/about $(PKG)/sce_module $(PKG)/assets/fonts $(PKG)/assets/art $(PKG)/assets/audio/sfx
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
	cp app/assets/fonts/nunito-*.huifont app/assets/fonts/dejavu-sans-mono.huifont app/assets/fonts/*.ttf $(PKG)/assets/fonts/
	$(MAKE) -f ps4/ui/Makefile TITLE= PS4= TEST= build/ui-mac/emoji.pack
	cp build/ui-mac/emoji.pack $(PKG)/assets/art/
	$(MAKE) -f ps4/ui/Makefile TITLE= PS4=1 TEST= build/ui-ps4/ingame.elf
	python3 -c "import sys, zlib; open(sys.argv[2], 'wb').write(zlib.compress(open(sys.argv[1], 'rb').read(), 9))" build/ui-ps4/ingame.elf $(PKG)/assets/ingame.z
	strings - build/ui-ps4/ingame.elf | sed -n 's/^DCORD-BUILD //p' | tr -d '\n' > $(PKG)/assets/ingame.txt && test -s $(PKG)/assets/ingame.txt
	cp -R app/assets/audio/sfx/glass app/assets/audio/sfx/paper $(PKG)/assets/audio/sfx/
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
