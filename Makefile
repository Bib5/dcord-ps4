# Dcord PS4. The rules are in ps4/ui/Makefile (app, background program, tests) and ps4/prx/Makefile (plugin).
UI := $(MAKE) -f ps4/ui/Makefile

help:
	@echo "make deps      download the libraries (checked) and build DAVE and x264 (needs nasm) for the Mac and the PS4"
	@echo "make pkg       the package for the console, in build/pkg-<date>/"
	@echo "make pkg TEST=1  a second app, installed beside the first one (same account), for trying things out"
	@echo "make inside    Dcord as a part of another app (ps4/ui/inside.hpp), in build/inside"
	@echo "make test      every test, on the Mac (a few minutes the first time)"
	@echo "make usage     what the app uses in each situation, with a simulated Discord"
	@echo "make start     how long a cold start takes, at the speed of the console's disc"
	@echo "make screens   all the screens as pictures, in build/ui-snapshots"
	@echo "make films     how they move, in build/films"
deps:
	ps4/deps.sh
	ps4/dave.sh mac
	ps4/dave.sh app
	ps4/dave.sh payload
	ps4/x264.sh mac
	ps4/x264.sh payload
pkg:
	$(MAKE) -f ps4/prx/Makefile
	$(UI) TITLE=1 elf
	$(UI) TITLE=1 pkg
inside:
	$(MAKE) -f ps4/prx/Makefile
	$(UI) TITLE=1 inside
test:
	$(MAKE) -f ps4/prx/Makefile tests
	$(UI) tests
	ps4/tests/run.sh
usage:
	$(UI) build/ui-mac/usage
	build/ui-mac/usage
start:
	$(UI) build/ui-mac/start_test
	build/ui-mac/start_test
screens:
	$(UI) build/ui-mac/ui_snapshots
	build/ui-mac/ui_snapshots app/assets build/ui-snapshots 1920 1080 4
films:
	$(UI) build/ui-mac/ui_snapshots
	FILM=1 MOTION=1 build/ui-mac/ui_snapshots app/assets build/films 1920 1080 4
.PHONY: help deps pkg inside test usage start screens films
