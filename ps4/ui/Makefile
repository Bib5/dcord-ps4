# dcord's interface drawn on the CPU. From the root of the repository: make -f ps4/ui/Makefile snapshots
LLVM := /opt/homebrew/opt/llvm@18/bin
HOST_CXX ?= c++
HOST_CC ?= cc
# PS4=1: built with ps4-payload-sdk (payload), not for the Mac.
ifdef PS4
export PS4_PAYLOAD_SDK ?= $(HOME)/.local/ps4-payload-sdk
export LLVM_CONFIG ?= /opt/homebrew/opt/llvm@18/bin/llvm-config
override HOST_CXX := $(PS4_PAYLOAD_SDK)/bin/orbis-clang++
override HOST_CC := $(PS4_PAYLOAD_SDK)/bin/orbis-clang
ARCH := -march=btver2 -D__unix__
endif
# TITLE=1: the installable app, built with OpenOrbis.
ifdef TITLE
export OO_PS4_TOOLCHAIN ?= $(HOME)/.local/openorbis
OO := $(OO_PS4_TOOLCHAIN)
# --no-default-config: otherwise Homebrew's clang takes the headers OpenOrbis lacks from macOS.
OOFLAGS := --no-default-config --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -isysroot $(OO)
override HOST_CXX := $(LLVM)/clang++ $(OOFLAGS) -nostdinc++ -isystem $(OO)/include/c++/v1 -isystem $(OO)/include
override HOST_CC := $(LLVM)/clang $(OOFLAGS) -isystem $(OO)/include
ARCH := -march=btver2 -D__ORBIS__ -D_GNU_SOURCE -include ps4/shim/orbis_compat.h
endif
# On the console, unused code stays out of the program: it is read and sent faster.
ifneq ($(TITLE)$(PS4),)
ARCH += -ffunction-sections
endif
comma := ,
X264 := .deps/x264/install/$(if $(PS4),payload,mac)
B := build/ui-$(if $(TITLE),app,$(if $(PS4),ps4,mac))$(if $(TEST),-test)
HB := .deps/src/harfbuzz-11.2.1/src
WEBP := .deps/src/libwebp-1.4.0
FAAD := .deps/src/faad2-2.11.4
FAAD_SRC := $(wildcard $(FAAD)/libfaad/*.c)
APP := $(shell find app/src -name '*.cpp' ! -path '*/platform/*')
UI := $(APP) ps4/ui/gfx/gl_batch.cpp ps4/ui/gfx/renderer.cpp
STB := $(wildcard app/src/third_party/stb/*.c)
WEBP_SRC := $(wildcard $(WEBP)/src/dec/*.c $(WEBP)/src/demux/*.c $(WEBP)/src/dsp/*.c $(WEBP)/src/utils/*.c)
# ps4/ui comes first: its gfx/ headers replace the OpenGL ones.
# TEST=1 (with TITLE=1 or PS4=1): a second app, installed beside the first one, for trying things out, with a
# background program, a plugin and files of its own (dcord_test.h).
FLAGS := -O2 -DDCORD_PS4 $(if $(TEST),-DDCORD_TEST=1) $(ARCH) -MMD -MP -Ips4/ui -Iapp/src -Iapp/host -isystem $(HB) -isystem $(WEBP)/src -isystem .deps/src
include ps4/ui/core.mk
OBJ := $(UI:%=$(B)/%.o) $(STB:%=$(B)/%.o) $(WEBP_SRC:%=$(B)/%.o) $(B)/$(HB)/harfbuzz.cc.o

# The account as events change it, against the account read again.
$(B)/changes_test: $(DAVE_LIBS) $(OBJ) $(filter-out %/src/http.c.o,$(CORE_OBJ)) $(B)/ps4/tests/changes.cpp.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter-out %.a,$^) $(DAVE_LIBS)
$(B)/app_link: $(DAVE_LIBS) $(OBJ) $(filter-out %/src/http.c.o,$(CORE_OBJ)) $(B)/ps4/tests/app_link.cpp.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter-out %.a,$^) $(DAVE_LIBS)
APP_MAIN_OBJ = $(addprefix $(B)/,ps4/tests/app_main.cpp.o ps4/ui/video.cpp.o ps4/ui/video_dec.cpp.o ps4/ui/stream_view.cpp.o ps4/ui/clip.cpp.o ps4/ui/mp4.cpp.o $(FAAD_SRC:%=%.o) ps4/ui/remote_art.cpp.o ps4/ui/ogg_opus.cpp.o ps4/ui/voice_note.cpp.o app/src/platform/ps5/pad.cpp.o \
	app/src/platform/ps5/voice_audio.cpp.o app/src/platform/ps5/audio_out.cpp.o)
$(B)/app_main_test: $(DAVE_LIBS) $(OBJ) $(filter-out %/src/http.c.o,$(CORE_OBJ)) $(APP_MAIN_OBJ) $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter-out %.a,$^) $(DAVE_LIBS)
# The same as a part of another app.
$(B)/inside_test: $(DAVE_LIBS) $(OBJ) $(filter-out %/src/http.c.o,$(CORE_OBJ)) $(subst app_main.cpp,inside.cpp,$(APP_MAIN_OBJ)) $(B)/real_link.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o app/assets/ingame.z
	@echo "LD $@"; $(HOST_CXX) $(ARCH) -o $@ $(filter-out %.a %.z,$^) $(DAVE_LIBS)
$(B)/real_link.o: ps4/ui/core_link.c
	@$(HOST_CC) $(CORE_FLAGS) -DPAYLOADER_PORT=19090 $(foreach f,start reading ready replace,-Dcore_link_$(f)=real_core_link_$(f)) -c $< -o $@
# Inside a real one: HOST_OBJ are the other app's objects, with its test; its names stay apart from ours.
$(B)/host/dcord.o: $(OBJ) $(filter-out %/src/http.c.o,$(CORE_OBJ)) $(filter-out %/app_main.cpp.o,$(APP_MAIN_OBJ)) $(B)/real_link.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o ps4/tests/inside.cpp ps4/tests/app_main.cpp ps4/ui/main.cpp
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++20 -w $(FLAGS) $(CORE_INC) -Ips4/tests -DHOST_PROGRAM -MF $@.d -c ps4/tests/inside.cpp -o $(B)/host/inside.o
	@echo "LD $@"; ld -r -o $@ $(B)/host/inside.o $(filter %.o,$^) $(foreach f,_host_* _sce* __ZN5dcord*,-exported_symbol '$(f)') 2>&1 | grep -v "no platform load command" || true
$(B)/host_test: $(B)/host/dcord.o $(DAVE_LIBS)
	@echo "LD $@"; $(HOST_CXX) -o $@ $(HOST_OBJ) $(B)/host/dcord.o $(DAVE_LIBS)
.PHONY: $(B)/host_test
$(B)/ps4/tests/app_main.cpp.o $(B)/ps4/tests/inside.cpp.o: FLAGS += $(CORE_INC)
ifeq ($(TITLE)$(PS4),)
$(B)/ps4/ui/video.cpp.o $(B)/ps4/ui/video_dec.cpp.o $(B)/ps4/tests/app_main.cpp.o $(B)/ps4/tests/inside.cpp.o: FLAGS += -Ips4/tests
endif
DAVE_TEST_OBJ = $(filter %/src/voice_audio.c.o %/src/voice_proto.c.o %/src/prefs.c.o %/ps4/ui/volumes.c.o %/ps4/ui/core_key.c.o %/test_hooks.c.o \
	%/pcm_stream.c.o,$(CORE_OBJ)) $(filter $(B)/core/$(OPUS)/% $(B)/core/$(CJSON)/% $(B)/core/$(MBED)/%,$(CORE_OBJ))
# dcord's DAVE test: two members in a group and an Opus frame encrypted by one, decrypted by the other.
$(B)/dave_test: $(DAVE_LIBS) $(DAVE_TEST_OBJ) $(B)/dave/dave_session.o $(B)/dave/external_sender.o $(B)/dave/external_sender_wrapper.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter %.o,$^) $(DAVE_LIBS)
# The voice codec: what of its noise can be heard, and mono voices decoded once.
$(B)/codec_test: $(DAVE_LIBS) $(DAVE_TEST_OBJ) $(B)/core/ps4/tests/codec.c.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter %.o,$^) $(DAVE_LIBS)
# dcord's own test of the side that sends a stream (src/stream.c), with everything around it simulated.
$(B)/golive_test: tests/golive.c src/stream.c src/broadcast.h src/capture_proto.h $(filter %/src/voice_proto.c.o $(B)/core/$(CJSON)/% $(B)/core/$(MBED)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CC) -std=gnu11 -g -O1 -Wall -Wextra -Isrc -I$(DAVE)/include -I$(MBED)/include -I$(CJSON) '-DMBEDTLS_USER_CONFIG_FILE="$(CORE_CONFIG)"' -o $@ $< $(filter %.o,$^)
$(B)/dave/dave_session.o: tests/dave_session.c
	@mkdir -p $(@D)
	@$(HOST_CC) $(CORE_FLAGS) -Itests -c $< -o $@
$(B)/dave/%.o: tests/dave/%.cpp
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++17 -O2 -I$(DAVE)/include -I$(DAVE)/include/mlspp -Itests/dave -c $< -o $@
# Go Live's picture, both ways: compressed by x264, decoded by ffmpeg, compared (share-test).
$(B)/share_test: ps4/tests/share.c ps4/prx/share.c ps4/prx/sound.h ps4/prx/venc.c ps4/prx/share.h ps4/prx/share_file.h ps4/prx/venc.h $(X264)/lib/libx264.a
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -std=gnu11 -g -O1 -Wall -Wextra -fsanitize=address,undefined -DDCORD_PS4 -Isrc -Ips4/prx -I$(X264)/include -I$(CJSON) -I$(MBED)/include -o $@ $(filter %.c,$^) $(X264)/lib/libx264.a
# The sound of Go Live, from a sound service that writes as the console's does (it takes half a minute, six cases at once: 8 s).
$(B)/sound_test: ps4/tests/sound.c ps4/prx/sound.c ps4/prx/sound.h $(filter $(B)/core/$(OPUS)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CC) -std=gnu11 -g -O2 -Wall -Wextra -fsanitize=address,undefined -DDCORD_PS4 -Isrc -Ips4/prx -I$(OPUS)/include -I$(CJSON) -I$(MBED)/include -o $@ $(filter %.c %.o,$^)
.PHONY: share-test
share-test: $(B)/share_test
	$(B)/share_test build/share
	python3 ps4/tests/share_look.py build/share 960 540
.PHONY: snapshots bench
bench: $(B)/bench
# Voice in games: ingame.elf with PS4=1; on the Mac only for the tests.
GUEST_WRAP := pthread_create pthread_join pthread_detach pthread_key_create pthread_key_delete atexit __cxa_atexit \
	socket socketpair accept pipe open close poll usleep recv pthread_cond_wait pthread_cond_timedwait
HEAP_WRAP := malloc calloc realloc free strdup
# x264 compresses the game's picture for Go Live (ps4/x264.sh); the console's encoder needs nothing but the console.
$(B)/core/ps4/prx/share.c.o: CORE_FLAGS += -I$(X264)/include
$(X264)/lib/libx264.a:
	ps4/x264.sh $(notdir $(X264))
$(B)/core/ps4/prx/share.c.o: | $(X264)/lib/libx264.a
INGAME_OBJ = $(CORE_OBJ) $(addprefix $(B)/core/ps4/prx/,share.c.o sound.c.o venc.c.o venc_ps4.c.o) $(B)/core/ps4/prx/ingame.c.o $(B)/core/ps4/prx/guest.c.o $(B)/core/ps4/prx/system_look.c.o $(B)/core/ps4/prx/heap.c.o $(B)/core/ps4/prx/game.c.o $(B)/ps4/prx/mic_up.cpp.o $(B)/core/ps4/log_ps4.c.o
$(B)/ingame.elf: $(DAVE_LIBS) $(X264)/lib/libx264.a $(INGAME_OBJ)
	@echo "LD $@"; $(HOST_CXX) $(if $(PS4),-Wl$(comma)--gc-sections -Wl$(comma)-s $(foreach f,$(HEAP_WRAP) $(GUEST_WRAP) _open _close,-Wl$(comma)--wrap=$(f))) -o $@ $(INGAME_OBJ) $(X264)/lib/libx264.a $(DAVE_LIBS) $(if $(PS4),-lSceUserService -lSceSystemService)
	$(if $(PS4),@python3 ps4/ui/scrub.py $@)
# The game plugin, embedded in the program (install_plugin).
ifdef PS4
PRX := build/prx$(if $(TEST),-test)/voice_inject.prx
$(B)/core/ps4/prx/ingame.c.o: $(PRX)
# Its version is the time it was compiled: whatever changes in the program, it is another version.
$(B)/core/ps4/prx/ingame.c.o: $(filter-out %/ingame.c.o,$(INGAME_OBJ))
endif
$(PRX): ps4/prx/voice_inject.c ps4/prx/hook.h ps4/prx/keys.h ps4/prx/line.h ps4/prx/share_file.h ps4/prx/shot.h ps4/prx/crtprx.c
	$(MAKE) -f ps4/prx/Makefile PS4= TITLE= TEST=$(TEST) $@
$(B)/ingame_test: ps4/tests/ingame.c ps4/prx/ingame.c ps4/prx/guest.c ps4/prx/heap.c $(B)/ps4/prx/mic_up.cpp.o ps4/log_ps4.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -DDCORD_PS4 -g -Wall -Wextra -fsanitize=address -Ips4/shim -Isrc -Ips4/ui -I$(MBED)/include -I$(CJSON) -o $@ $< $(CJSON)/cJSON.c ps4/log_ps4.c ps4/prx/guest.c ps4/prx/system_look.c ps4/prx/heap.c $(B)/ps4/prx/mic_up.cpp.o -lc++
$(B)/resume_test: ps4/tests/resume.c src/gateway.c $(DAVE_LIBS) $(CORE_OBJ) $(B)/core/ps4/log_ps4.c.o
	@echo "LD $@"; $(HOST_CC) $(CORE_FLAGS) -MF $@.d -Wall -Wextra -c $< -o $@.o && \
		$(HOST_CXX) -o $@ $@.o $(filter-out %/src/gateway.c.o %/src/ws.c.o,$(filter %.c.o,$^)) $(DAVE_LIBS)
$(B)/http_keep_test: ps4/tests/http_keep.c src/http.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) $(CORE_FLAGS) -MF $@.d -g -Wall -Wextra -fsanitize=address,undefined -o $@ $< -lz
$(B)/login_test: ps4/tests/login.c ps4/ui/login.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -fsanitize=address,undefined -Isrc -Ips4/ui -I$(CJSON) -o $@ $^ $(CJSON)/cJSON.c -w
$(B)/files_test: ps4/tests/files.c ps4/ui/files.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -Wno-deprecated-declarations -fsanitize=address,undefined -Isrc -Ips4/ui -I$(MBED)/include -I$(CJSON) -o $@ $< $(CJSON)/cJSON.c
$(B)/ogg_opus_test: ps4/tests/ogg_opus.cpp ps4/ui/ogg_opus.cpp $(filter $(B)/core/$(OPUS)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -Wall -Wextra -fsanitize=address,undefined -I$(OPUS)/include -o $@ $^
$(B)/ps4/ui/ogg_opus.cpp.o: FLAGS += -I$(OPUS)/include
$(B)/voice_note_test: ps4/tests/voice_note.cpp ps4/ui/voice_note.cpp ps4/ui/ogg_opus.cpp app/src/core/save_file.cpp $(filter $(B)/core/$(OPUS)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -Wall -Wextra -fsanitize=address,undefined -Iapp/src -Ips4/ui -I$(OPUS)/include -o $@ $^
$(B)/mixer_test: ps4/tests/mixer.cpp app/src/audio/mixer.cpp app/src/audio/mixer.hpp app/src/audio/stream_ring.hpp
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O2 -Wall -Wextra -fsanitize=address,undefined -Iapp/src -o $@ $(filter %.cpp,$^)
$(B)/markdown_test: ps4/tests/markdown.cpp app/src/discord/markdown.cpp app/src/discord/emoji.cpp
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O1 -Wall -Wextra -fsanitize=address,undefined -Iapp/src -o $@ $^
$(B)/member_list_test: ps4/tests/member_list.c ps4/ui/members.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -Wno-deprecated-declarations -fsanitize=address,undefined -Isrc -Ips4/ui -I$(MBED)/include -I$(CJSON) -o $@ $< $(CJSON)/cJSON.c
$(B)/rtp_in_test: ps4/tests/rtp_in.c ps4/ui/rtp_in.c $(B)/core/src/voice_proto.c.o $(filter $(B)/core/$(MBED)/% $(B)/core/$(CJSON)/%,$(CORE_OBJ))
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -O1 -Wall -Wextra -fsanitize=address,undefined -Isrc -o $@ $^
# A stream from a simulated server, with real DAVE; then ffmpeg compares the decoded pictures.
WATCH_TEST_OBJ = $(filter %/src/voice_proto.c.o %/ps4/ui/rtp_in.c.o,$(CORE_OBJ)) $(filter $(B)/core/$(MBED)/% $(B)/core/$(CJSON)/%,$(CORE_OBJ)) \
	$(B)/dave/external_sender.o $(B)/dave/external_sender_wrapper.o
$(B)/watch_test: ps4/tests/watch.c ps4/ui/watch.c $(DAVE_LIBS) $(WATCH_TEST_OBJ)
	@echo "LD $@"; $(HOST_CC) $(CORE_FLAGS) -MF $@.d -g -Wall -Wextra -Itests -c $< -o $@.o && $(HOST_CXX) -o $@ $@.o $(WATCH_TEST_OBJ) $(DAVE_LIBS)
$(B)/movie.h264:
	ffmpeg -v error -y -f lavfi -i testsrc2=size=1280x720:rate=30 -frames:v 240 -c:v libx264 -profile:v high -preset veryfast -b:v 4M \
		-x264-params keyint=60:bframes=0:aud=1:repeat-headers=1 -f h264 $@
watch-test: $(B)/watch_test $(B)/movie.h264
	$(B)/watch_test $(B)/movie.h264 $(B)/movie-out.h264
	@for x in movie movie-out; do ffmpeg -v error -i $(B)/$$x.h264 -f framemd5 - | awk -F, '!/#/{print $$6}' > $(B)/$$x.md5; done; \
		echo "     pictures decoded: $$(wc -l < $(B)/movie-out.md5) of $$(wc -l < $(B)/movie.md5), foreign $$(grep -vxFf $(B)/movie.md5 $(B)/movie-out.md5 | wc -l)"
$(B)/ps4/ui/stream_view.cpp.o $(B)/ps4/ui/clip.cpp.o: FLAGS += -I$(OPUS)/include -isystem $(FAAD)/include
$(B)/$(FAAD)/%.c.o: FLAGS += -w -I$(FAAD)/include -I$(FAAD)/libfaad -DHAVE_LRINTF=1 -DHAVE_INTTYPES_H=1 -DHAVE_MEMCPY=1 -DHAVE_STRING_H=1 -DSTDC_HEADERS -DAPPLY_DRC -DPACKAGE_VERSION='"2.11.4"'
PACK := build/ui-mac/emoji_pack
PACK_OBJ := $(patsubst %,$(PACK)/%.o,$(wildcard $(WEBP)/src/*/*.c $(WEBP)/sharpyuv/*.c) app/src/third_party/stb/image.c)
$(PACK)/%.o: %
	@mkdir -p $(@D)
	@cc -O2 -w -I$(WEBP) -Iapp/src -c $< -o $@
build/ui-mac/emoji.pack: app/assets/art/emoji.png ps4/ui/emoji_pack.cpp $(PACK_OBJ)
	@c++ -std=c++20 -O2 -Iapp/src -I$(WEBP)/src -o $(PACK)/run ps4/ui/emoji_pack.cpp $(PACK_OBJ)
	$(PACK)/run $< $@
$(B)/kept_test: ps4/tests/kept.cpp app/src/core/save_file.cpp $(filter $(B)/ps4/ui/gfx/% $(B)/app/src/gfx/% $(B)/$(HB)/% $(B)/app/src/third_party/%,$(OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O2 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined $(FLAGS) -MF $@.d -Ips4/tests -o $@ $^
$(B)/film_test: ps4/tests/film.cpp ps4/ui/video.cpp app/src/core/save_file.cpp $(filter $(B)/ps4/ui/gfx/% $(B)/app/src/gfx/% $(B)/$(HB)/% $(B)/app/src/third_party/%,$(OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O2 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined $(FLAGS) -MF $@.d -Ips4/tests -o $@ $^
$(B)/stream_view_test: ps4/tests/stream_view.cpp ps4/ui/stream_view.cpp ps4/ui/clip.cpp ps4/ui/mp4.cpp ps4/ui/gfx/gl_batch.cpp app/src/core/save_file.cpp $(FAAD_SRC:%=$(B)/%.o) $(filter $(B)/core/$(OPUS)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O1 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined $(FLAGS) -DSMALLER_US=150000 -MF $@.d -I$(OPUS)/include -isystem $(FAAD)/include -o $@ $^
# The test's files: a small film and all kinds of H.264 headers, described by ffprobe.
$(B)/streams/sps.txt: ps4/tests/streams.py
	python3 -B $< $(@D)
build/ui-mac/probe/signatures: ps4/ui/probe.py ps4/tests/sign.cpp ps4/ui/video_probe.hpp
	python3 -B $< $(@D) && c++ -std=c++20 -O2 -Iapp/src -Ips4/ui ps4/tests/sign.cpp -o $(@D)/sign
	cd $(@D) && ./sign 720.nv12 1280 720 > 720.txt && ./sign 1080.nv12 1920 1080 > 1080.txt && ./sign window.nv12 1082 676 > window.txt && \
		./sign 1440.nv12 2560 1440 > 1440.txt && ./sign 2160.nv12 3840 2160 > 2160.txt && touch signatures
$(B)/video_dec_test: ps4/tests/video_dec.cpp ps4/ui/video_dec.cpp app/src/core/save_file.cpp build/ui-mac/probe/signatures
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O1 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined $(FLAGS) -MF $@.d -Ips4/tests -o $@ $(filter %.cpp,$^)
$(B)/clips/ready: ps4/tests/clips.sh
	bash $< $(@D)
$(B)/clip_test: ps4/tests/clip.cpp ps4/ui/clip.cpp ps4/ui/mp4.cpp $(FAAD_SRC:%=$(B)/%.o) $(filter $(B)/core/$(OPUS)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O2 -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined $(FLAGS) -MF $@.d -I$(OPUS)/include -isystem $(FAAD)/include -o $@ $^
.PHONY: clip-test
clip-test: $(B)/clip_test $(B)/clips/ready
	$(B)/clip_test $(B)/clips
stream-test: $(B)/stream_view_test $(B)/streams/sps.txt build/ui-mac/probe/signatures
	$(B)/stream_view_test $(B)/streams
$(B)/small_test: ps4/tests/small.c src/playing.c ps4/ui/volumes.c ps4/prx/system_look.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -DDCORD_PS4 -g -Wall -Wextra -Wno-deprecated-declarations -fsanitize=address,undefined -Isrc -Ips4/ui -I$(CJSON) -o $@ $< ps4/prx/system_look.c ps4/prx/heap.c $(CJSON)/cJSON.c
# A big account's first message: its peak memory, and the same result with and without trimming.
# These files with ps4/prx/heap.c for their memory, as the linker's --wrap gives it to them on the console.
BIG_SRC := src/chat.c src/zstream.c ps4/ui/json_trim.c ps4/ui/members.c $(CJSON)/cJSON.c $(filter $(ZLIB)/%,$(CORE_SRC))
BIG_OBJ := $(BIG_SRC:%=$(B)/big/%.o)
$(B)/big/%.c.o: %.c ps4/prx/heap.h ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CC) $(CORE_FLAGS) -w -include stdlib.h -include string.h -include ps4/prx/heap.h -Dmalloc=heap_malloc -Dcalloc=heap_calloc -Drealloc=heap_realloc -Dfree=heap_free -c $< -o $@
$(B)/big_account_test: ps4/tests/big_account.cpp $(BIG_OBJ) $(B)/core/ps4/prx/heap.c.o
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O1 -Wall -Wextra -DDCORD_PS4 -Isrc -Ips4/ui -Ips4/prx -I$(CJSON) -I$(ZLIB) -o $@ $^ -lz
$(B)/json_trim_test: ps4/tests/json_trim.c ps4/ui/json_trim.c ps4/ui/json_trim.h
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -O1 -Wall -Wextra -fsanitize=address,undefined -Ips4/ui -o $@ ps4/tests/json_trim.c ps4/ui/json_trim.c
$(B)/goodbye_test: ps4/tests/goodbye.c src/ws.c src/tls.c $(B)/core/build/roots.c.o $(filter $(B)/core/$(MBED)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CC) $(CORE_FLAGS) -MF $@.d -Wall -Wextra -o $@ $< $(filter %.o,$^)
$(B)/roots_test: ps4/tests/roots.c src/tls.c src/roots.h $(B)/core/build/roots.c.o $(filter $(B)/core/$(MBED)/%,$(CORE_OBJ))
	@echo "LD $@"; $(HOST_CC) $(CORE_FLAGS) -MF $@.d -Wall -Wextra -o $@ $< $(filter %.o,$^)
$(B)/look_test: ps4/tests/look.c ps4/prx/game.c ps4/prx/game.h
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -Wno-deprecated-declarations -fsanitize=address,undefined -Ips4/tests/fake_sdk -Isrc -o $@ $<
$(B)/report_test: ps4/tests/report.c ps4/ui/report.c ps4/ui/report.h $(filter $(B)/core/$(CJSON)/%,$(CORE_OBJ))
	cc -Wall -Wextra -fsanitize=address,undefined $(CORE_INC) -o $@ $< $(filter %.o,$^)
$(B)/heap_test: ps4/tests/heap.c ps4/prx/heap.c ps4/prx/heap.h
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -O1 -Wall -Wextra -fsanitize=undefined -o $@ ps4/tests/heap.c ps4/prx/heap.c
$(B)/members_test: ps4/tests/members.c src/chat.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -Wno-unused-function -fsanitize=address,undefined -Isrc -I$(CJSON) -I$(ZLIB) -o $@ $< $(CJSON)/cJSON.c -lz
# The whole background program, with the app in another process. Uses the real ports (9041, 9042).
RESIDENT_TEST_OBJ = $(filter-out %/src/http.c.o %/src/gateway.c.o %/src/remote_auth.c.o,$(CORE_OBJ)) $(B)/resident_main.o $(B)/core/ps4/prx/guest.c.o $(B)/core/ps4/prx/system_look.c.o $(B)/core/ps4/prx/heap.c.o $(B)/core/ps4/ui/core_link.c.o \
	$(B)/core/ps4/app_user.c.o $(B)/ps4/prx/mic_up.cpp.o $(B)/ps4/tests/resident.cpp.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o
$(B)/resident_test: $(DAVE_LIBS) $(OBJ) $(RESIDENT_TEST_OBJ)
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter-out %.a,$^) $(DAVE_LIBS)
# What the app and the background program use, in ordinary situations: build/ui-mac/usage
USAGE_OBJ = $(filter-out %/src/http.c.o %/src/ws.c.o %/src/remote_auth.c.o,$(CORE_OBJ)) $(B)/resident_main.o $(B)/core/ps4/prx/guest.c.o $(B)/core/ps4/prx/system_look.c.o $(B)/core/ps4/prx/heap.c.o $(B)/core/ps4/ui/core_link.c.o $(B)/core/ps4/app_user.c.o \
	$(B)/ps4/prx/mic_up.cpp.o $(B)/ps4/tests/usage.cpp.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o \
	$(filter-out %/app_main.cpp.o %/video_dec.cpp.o,$(APP_MAIN_OBJ))
# A cold start with the console's disc: build/ui-mac/start_test
START_OBJ = $(filter-out %/src/http.c.o %/src/gateway.c.o %/src/remote_auth.c.o,$(CORE_OBJ)) $(B)/resident_main.o $(B)/core/ps4/prx/guest.c.o $(B)/core/ps4/prx/system_look.c.o $(B)/core/ps4/prx/heap.c.o $(B)/core/ps4/ui/core_link.c.o $(B)/core/ps4/app_user.c.o \
	$(B)/ps4/prx/mic_up.cpp.o $(B)/ps4/tests/start.cpp.o $(B)/app/host/platform_host.cpp.o $(B)/core/ps4/log_ps4.c.o $(filter-out %/app_main.cpp.o,$(APP_MAIN_OBJ))
$(B)/start_test: $(DAVE_LIBS) $(OBJ) $(START_OBJ) $(B)/slow_disc.dylib app/assets/ingame.z
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter %.o,$^) $(DAVE_LIBS)
$(B)/ps4/tests/start.cpp.o: FLAGS += $(CORE_INC) -Ips4/tests '-DSLOW_DISC="$(B)/slow_disc.dylib"'
$(B)/slow_disc.dylib: ps4/tests/slow_disc.c
	@$(HOST_CC) -O2 -Wall -Wextra -dynamiclib -o $@ $<
# As large as the console's program, for its time on the disc: the real one when it has been built.
app/assets/ingame.z:
	@python3 -c "import os, sys, zlib; p = 'build/ui-ps4/ingame.elf'; d = open(p, 'rb').read() if os.path.exists(p) else os.urandom(2500000) + bytes(3300000); open(sys.argv[1], 'wb').write(zlib.compress(d, 9))" $@
$(B)/usage: $(DAVE_LIBS) $(OBJ) $(USAGE_OBJ) build/usage/avatar.webp build/usage/speech48.pcm build/usage/talk.ogg $(B)/movie.h264
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter %.o,$^) $(DAVE_LIBS)
$(B)/ps4/tests/usage.cpp.o: FLAGS += $(CORE_INC) -Ips4/tests
# As Discord's own clients send it: libopus for voice, mono, 64 kbit/s, 20 ms.
build/usage/talk.ogg: build/usage/speech48.pcm
	ffmpeg -v error -y -f s16le -ar 48000 -ac 1 -i $< -c:a libopus -application voip -b:a 64k -frame_duration 20 $@
build/usage/speech48.pcm:
	@mkdir -p $(@D)
	say -o $(@D)/speech.aiff "The raid starts at nine. Bring snacks, a charged controller, and someone who remembers the way to the second boss."
	ffmpeg -v error -y -i $(@D)/speech.aiff -ar 16000 -ac 1 -f s16le $(@D)/speech16.pcm -ar 48000 -ac 1 -f s16le $@
build/usage/avatar.webp:
	@mkdir -p $(@D)
	for w in 48 128 256 512 600 1024 1760; do ffmpeg -v error -y -f lavfi -i "mandelbrot=size=$${w}x$${w}:start_scale=0.02:end_scale=0.01" -frames:v 1 -f mjpeg -q:v 4 $(@D)/square-$$w.webp && \
		ffmpeg -v error -y -f lavfi -i "mandelbrot=size=$${w}x$$((w * 9 / 32 * 2)):start_scale=0.02:end_scale=0.01" -frames:v 1 -f mjpeg -q:v 4 $(@D)/wide-$$w.webp || exit 1; done
	ffmpeg -v error -y -f lavfi -i testsrc2=size=128x128 -frames:v 1 $(@D)/avatar.png && python3 -c "import shutil; shutil.copy('$(@D)/avatar.png','$@')"
$(B)/resident_main.o: ps4/prx/ingame.c ps4/ui/core.mk
	@$(HOST_CC) $(CORE_FLAGS) -Dmain=resident_main -Wall -Wextra -c $< -o $@
$(B)/ps4/tests/resident.cpp.o: FLAGS += $(CORE_INC)
# The background program inside another process, which goes on after it has left. The names are
# rewritten as the console's linker does with --wrap; plain.dylib is without that.
LEAVE_OBJ = $(filter-out %/src/http.c.o %/src/gateway.c.o %/src/remote_auth.c.o,$(CORE_OBJ)) $(B)/resident_main.o $(B)/core/ps4/prx/system_look.c.o $(B)/core/ps4/app_user.c.o $(B)/ps4/prx/mic_up.cpp.o \
	$(B)/core/ps4/log_ps4.c.o $(B)/ps4/tests/leave_guest.cpp.o
$(B)/ps4/tests/leave_guest.cpp.o: FLAGS += $(CORE_INC)
$(B)/leave/plain.o: $(DAVE_LIBS) $(LEAVE_OBJ)
	@mkdir -p $(@D)
	@$(HOST_CXX) $(ARCH) -r -nostdlib -o $@ $(LEAVE_OBJ) $(DAVE_LIBS)
$(B)/leave/wrapped.o: $(B)/leave/plain.o
	@$(LLVM)/llvm-objcopy $(foreach f,$(HEAP_WRAP) $(GUEST_WRAP),--redefine-sym _$(f)=___wrap_$(f)) $< $@
$(B)/leave/%.dylib: $(B)/leave/%.o ps4/prx/guest.c ps4/prx/heap.c
	@echo "LD $@"; for f in guest heap; do $(HOST_CC) $(ARCH) -O2 -Wall -Wextra -DGUEST_TEST -c ps4/prx/$$f.c -o $(@D)/$*-$$f.o || exit 1; done; \
		$(HOST_CXX) $(ARCH) -dynamiclib -o $@ $< $(@D)/$*-guest.o $(@D)/$*-heap.o
$(B)/leave_test: ps4/tests/leave.c $(B)/leave/wrapped.dylib $(B)/leave/plain.dylib
	@echo "LD $@"; $(HOST_CC) -O1 -g -Wall -Wextra -o $@ $<
$(B)/core_link_test: ps4/tests/core_link.c ps4/ui/core_link.c ps4/ui/core_key.c
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CC) -g -Wall -Wextra -fsanitize=address -Isrc -Ips4/ui -I$(MBED)/include -I$(CJSON) -o $@ $< ps4/ui/core_key.c -lz
TESTS := app_link $(addsuffix _test,app_main big_account changes codec core_link dave files film fonts golive goodbye heap http_keep ingame inside json_trim kept leave lists login look markdown member_list members mic mixer ogg_opus once realloc report \
	recall resident resume roots rtp_in share small sound start stream_view video_dec voice_note watch clip) scroll
.PHONY: tests
tests: $(TESTS:%=$(B)/%) $(B)/bench build/usage/talk.ogg $(B)/clips/ready $(B)/movie.h264 $(B)/streams/sps.txt
$(B)/fonts_test: $(B)/ps4/tests/fonts.cpp.o $(addprefix $(B)/,app/src/app/text_engine.cpp.o app/src/core/save_file.cpp.o $(HB)/harfbuzz.cc.o) \
	$(filter $(B)/ps4/ui/gfx/% $(B)/app/src/gfx/% $(B)/app/src/third_party/%,$(OBJ))
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
$(B)/scroll: $(OBJ) $(B)/core/ps4/ui/core_key.c.o $(B)/ps4/tests/scroll.cpp.o $(B)/app/host/platform_host.cpp.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
$(B)/recall_test: $(OBJ) $(B)/core/ps4/ui/core_key.c.o $(B)/ps4/tests/recall.cpp.o $(B)/app/host/platform_host.cpp.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
# Home's lists, and pictures that move: made here, one with a frame that changes only in part.
MOVIES := build/movies
$(MOVIES)/still.webp: ps4/tests/make_webp.c $(PACK_OBJ)
	@mkdir -p $(MOVIES)
	@cc -O2 -w -I$(WEBP) -o $(MOVIES)/make_webp $< $(filter %.o,$(PACK_OBJ))
	ffmpeg -v error -y -f lavfi -i testsrc2=size=160x90:rate=10:duration=1.2 -pix_fmt rgba -f rawvideo $(MOVIES)/small.webp.rgba
	ffmpeg -v error -y -f lavfi -i testsrc2=size=160x90:rate=10:duration=1.2 -vf "split[a][b];[a]palettegen[p];[b][p]paletteuse" $(MOVIES)/small.gif
	ffmpeg -v error -y -i $(MOVIES)/small.gif -pix_fmt rgba -f rawvideo $(MOVIES)/small.gif.rgba
	$(MOVIES)/make_webp $(MOVIES)/small.webp.rgba 160 90 12 100 $(MOVIES)/small.webp
	$(MOVIES)/make_webp $(MOVIES)/small.webp.rgba 160 90 1 0 $@
$(B)/lists_test: $(OBJ) $(B)/core/ps4/ui/core_key.c.o $(B)/ps4/tests/lists.cpp.o $(B)/app/host/platform_host.cpp.o $(MOVIES)/still.webp
	@echo "LD $@"; $(HOST_CXX) -o $@ $(filter %.o,$^)
# The app's allocator as it is in OpenOrbis, made to run on the Mac through Rosetta (ps4/tests/realloc.c).
ORBIS := $(HOME)/.local/openorbis/lib
$(B)/realloc/malloc.elf: ps4/ui/Makefile
	@mkdir -p $(@D)
	@cd $(@D) && $(LLVM)/llvm-ar x $(ORBIS)/libc.a malloc.lo expand_heap.lo malloc_usable_size.lo libc.lo __wait.lo memcpy.lo memset.lo
	@printf 'void *outside[8] = {(void *)1};\n#define GO(name, n) __asm__(".globl " name "\\n" name ": jmp *outside+" #n "*8(%%rip)\\n")\nGO("___errno_location", 0); GO("__mmap", 1); GO("__munmap", 2); GO("__madvise", 3); GO("__mremap", 4);\n' > $(@D)/outside.c
	@$(LLVM)/clang --no-default-config -target x86_64-unknown-linux-gnu -fPIC -O1 -c $(@D)/outside.c -o $(@D)/outside.o
	@echo "LD $@"; cd $(@D) && $(LLVM)/ld.lld -m elf_x86_64 --no-dependent-libraries -static --image-base=0x300000000 -e malloc -o malloc.elf *.lo outside.o
$(B)/realloc_test: ps4/tests/realloc.c ps4/ui/realloc.c $(B)/realloc/malloc.elf
	@echo "LD $@"; cc -arch x86_64 -O1 -Wall -Wextra -Dmalloc_usable_size=console_size -Dmalloc=console_malloc -Dfree=console_free -c ps4/ui/realloc.c -o $@.o && \
		cc -arch x86_64 -O1 -Wall -Wextra -Wl,-pagezero_size,0x1000 -o $@ ps4/tests/realloc.c $@.o 2>&1 | grep -v pagezero || true
$(B)/once_test: ps4/tests/once.cpp ps4/ui/once.cpp
	@mkdir -p $(@D)
	@echo "LD $@"; $(HOST_CXX) -std=c++20 -g -O1 -Wall -Wextra -o $@ $^
$(B)/mic_test: $(B)/ps4/tests/mic.cpp.o $(B)/ps4/ui/mic.cpp.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
$(B)/bench: $(OBJ) $(B)/core/ps4/ui/core_key.c.o $(B)/ps4/ui/bench.cpp.o $(B)/app/host/platform_host.cpp.o
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
snapshots: $(B)/ui_snapshots
	$(B)/ui_snapshots app/assets build/ui-snapshots $(SIZE)
$(B)/ui_snapshots: $(OBJ) $(B)/core/ps4/ui/core_key.c.o $(B)/ps4/ui/snapshot.cpp.o $(B)/app/host/platform_host.cpp.o | build/ui-mac/emoji.pack
	@echo "LD $@"; $(HOST_CXX) -o $@ $^
$(B)/%.cc.o: %.cc ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++17 -O2 $(ARCH) -w -fno-exceptions -fno-rtti -DHB_NO_MT -c $< -o $@
$(B)/$(FAAD)/%.c.o: $(FAAD)/%.c ps4/ui/Makefile
	@mkdir -p $(@D)
	@echo "CC $<"; $(HOST_CC) $(FLAGS) -std=gnu11 -c $< -o $@
$(B)/$(WEBP)/%.c.o: $(WEBP)/%.c ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CC) -std=c11 -O2 $(ARCH) -w -I$(WEBP) -c $< -o $@
$(B)/app/%.c.o: app/%.c ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CC) -std=c11 -O2 $(ARCH) -w -Iapp/src -c $< -o $@
$(B)/ps4/%.cpp.o: ps4/%.cpp ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++20 -Wall -Wextra -Wno-missing-field-initializers -Wno-deprecated-declarations $(FLAGS) -c $< -o $@
$(B)/%.cpp.o: %.cpp ps4/ui/Makefile
	@mkdir -p $(@D)
	@$(HOST_CXX) -std=c++20 -w $(FLAGS) -c $< -o $@
# main.cpp, the tests and the background program too: a changed header rebuilds them all.
-include $(OBJ:.o=.d) $(wildcard $(B)/ps4/*/*.d $(B)/core/ps4/*/*.d $(B)/core/ps4/*.d $(B)/app/src/platform/ps5/*.d)

ifdef TITLE
include ps4/ui/pkg.mk
endif
