# The Discord core (C, from src/) linked into the app and into the app_link test.
MBED := .deps/src/mbedtls-3.6.4
ZLIB := .deps/src/zlib-1.3.2
QRGEN := .deps/src/QR-Code-generator-1.8.0/c
CJSON := .deps/src/cJSON-1.7.18
OPUS := .deps/src/opus-1.6.1
-include $(OPUS)/celt_sources.mk $(OPUS)/silk_sources.mk $(OPUS)/opus_sources.mk
OPUS_SRC := $(addprefix $(OPUS)/,$(CELT_SOURCES) $(SILK_SOURCES) $(SILK_SOURCES_FIXED) $(OPUS_SOURCES))
OPUS_FLAGS := -DOPUS_BUILD -DFIXED_POINT=1 -DDISABLE_FLOAT_API -DVAR_ARRAYS '-DPACKAGE_VERSION="1.6.1"' \
	-I$(OPUS)/include -I$(OPUS)/celt -I$(OPUS)/silk -I$(OPUS)/silk/fixed
ifneq ($(TITLE)$(PS4),) # the same sound, bit for bit, with 19% fewer instructions when encoding
OPUS_FLAGS += -I$(OPUS) $(foreach s,SSE SSE2 SSE4_1,-DOPUS_X86_MAY_HAVE_$(s)=1 -DOPUS_X86_PRESUME_$(s)=1)
OPUS_SRC += $(addprefix $(OPUS)/,$(sort $(CELT_SOURCES_SSE) $(CELT_SOURCES_SSE2) $(CELT_SOURCES_SSE4_1) $(SILK_SOURCES_SSE4_1) $(SILK_SOURCES_FIXED_SSE4_1)))
endif
# DAVE: ps4/dave.sh mac|app|payload. The link .deps/dave leads to a folder without spaces in its path.
DAVE := .deps/dave/install/$(if $(TITLE),app,$(if $(PS4),payload,mac))
DAVE_LIBS := $(addprefix $(DAVE)/lib/,libdave.a libmlspp.a libmls_ds.a libhpke.a libtls_syntax.a libbytes.a libcrypto.a)
CORE_SRC := $(addprefix src/,stream.c voice.c voice_audio.c voice_proto.c chat.c gateway.c http.c notify.c props.c prefs.c ratelimit.c remote_auth.c browser_storage.c \
	status.c tls.c web.c ws.c zstream.c playing.c) build/roots.c \
	tools/ds5-usb-bridge/pcm_stream.c $(OPUS_SRC) \
	ps4/stubs.c ps4/ui/core_stubs.c ps4/ui/test_hooks.c ps4/ui/core_key.c ps4/ui/app_core.c ps4/ui/login.c ps4/ui/files.c ps4/ui/members.c ps4/ui/json_trim.c ps4/ui/rtp_in.c ps4/ui/watch.c ps4/ui/volumes.c ps4/ui/report.c \
	$(CJSON)/cJSON.c $(QRGEN)/qrcodegen.c $(wildcard $(MBED)/library/*.c) \
	$(addprefix $(ZLIB)/,adler32.c compress.c crc32.c deflate.c inffast.c inflate.c inftrees.c trees.c uncompr.c zutil.c)
CORE_CONFIG := $(if $(TITLE)$(PS4),platform/mbedtls_config_ps5.h,platform/mbedtls_config_core.h)
CORE_INC := -I$(DAVE)/include -Itools/ds5-usb-bridge $(OPUS_FLAGS) -Ips4/shim -Ips4/ui -Isrc -I$(MBED)/include -I$(CJSON) -I$(QRGEN) -I$(ZLIB)
CORE_FLAGS := -std=gnu11 -O2 -MMD -MP -DDCORD_PS4 $(if $(TEST),-DDCORD_TEST=1) $(ARCH) $(if $(TITLE),-DPS4_APP,$(if $(PS4),,-include ps4/mac_compat.h)) $(CORE_INC) \
	'-DMBEDTLS_USER_CONFIG_FILE="$(CORE_CONFIG)"'
CORE_OBJ := $(CORE_SRC:%=$(B)/core/%.o)
ifdef PS4
CORE_OBJ += $(B)/core/src/platform/entropy_ps5.c.o $(B)/core/ps4/app_user.c.o
endif

# "Share logs" (report.h): the version in the report, and where it goes: the project's own tools/reports. A Dcord of your
# own? Put your address here. With an empty one the setting is not in the app.
REPORT_URL ?= https://dcord-reports.bib5.workers.dev/v1/report
$(B)/core/ps4/ui/report.c.o: CORE_FLAGS += '-DDCORD_REPORT_URL="$(REPORT_URL)"' \
	'-DDCORD_VERSION="$(shell sed -n 's/^VERSION := 0*\([0-9]*\)\.\([0-9]\)\([0-9]\)$$/\1.\2.\3/p' ps4/ui/pkg.mk | sed 's/\.0$$//')"'
$(B)/core/ps4/ui/report.c.o: ps4/ui/pkg.mk
$(B)/core/.deps/%.c.o: .deps/%.c ps4/ui/core.mk
	@mkdir -p $(@D)
	@$(HOST_CC) $(CORE_FLAGS) -w -c $< -o $@
$(B)/core/%.c.o: %.c ps4/ui/core.mk
	@mkdir -p $(@D)
	@$(HOST_CC) $(CORE_FLAGS) -Wall -Wextra -c $< -o $@
build/roots.c: .deps/cacert-2026-10-20.pem tools/roots.py
	@python3 tools/roots.py $< $@

# The test on the Mac: without http.c (Discord is simulated).
.PHONY: app-link
app-link: $(B)/app_link
	$(B)/app_link
	$(B)/app_link port
$(B)/ps4/tests/app_link.cpp.o $(B)/ps4/tests/changes.cpp.o: FLAGS += $(CORE_INC)
-include $(CORE_OBJ:.o=.d)
