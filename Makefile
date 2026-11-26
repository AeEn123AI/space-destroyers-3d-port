# Space Destroyers 3D - top-level build
#   make assets   regenerate build/assets from the .sb3 (needs rsvg-convert, ffmpeg, python3 + numpy + Pillow)
#   make pc       Linux/SDL2 build -> build/pc/space-destroyers-3d (+ assets/)
#   make 3ds      3DS .3dsx (needs devkitPro)            make cia   .cia (needs tools/bin/makerom + bannertool)
#   make wiiu     Wii U build/wiiu/space_destroyer.rpx + .wuhb (needs devkitPPC + wut + wiiu-sdl2 + wuhbtool)
#   make wiiu-sdl desktop build of the Wii U SDL2-renderer backend, for testing -> build/wiiu-sdl/space_destroyer
#   make dist-wiiu  .wuhb, .rpx, Homebrew Launcher SD folder + zip into dist/
#   make dist     everything (PC zip, .3dsx, .cia, Wii U) into dist/
SB3      := Space Destroyers 3D.sb3
CC       ?= cc
SDL_CFLAGS := $(shell sdl2-config --cflags)
SDL_LIBS   := $(shell sdl2-config --libs)
COMMON   := src/common/game.c src/common/audio.c src/common/image.c src/common/font.c
PCSRC    := src/pc/main_pc.c $(COMMON)
CFLAGS_PC := -std=gnu99 -O2 -Wall -Isrc/common -Ithird_party $(SDL_CFLAGS)
PCOUT    := build/pc

# Wii U
export DEVKITPRO ?= /opt/devkitpro
export DEVKITPPC ?= $(DEVKITPRO)/devkitPPC
export DEVKITARM ?= $(DEVKITPRO)/devkitARM
WIIUSRC  := src/wiiu/main_wiiu.c $(COMMON)
PPC      := $(DEVKITPRO)/devkitPPC/bin/powerpc-eabi-
WUT      := $(DEVKITPRO)/wut
PORTLIBS := $(DEVKITPRO)/portlibs
WIIU_CFLAGS := -std=gnu99 -O2 -Wall -DSTBI_NO_THREAD_LOCALS -fdata-sections -ffunction-sections -mcpu=750 -meabi -mhard-float \
	-D__WIIU__ -D__WUT__ -Isrc/common -Ithird_party -I$(PORTLIBS)/wiiu/include/SDL2 -I$(PORTLIBS)/wiiu/include \
	-I$(PORTLIBS)/ppc/include -I$(WUT)/include
WIIU_LDFLAGS := -specs=$(WUT)/share/wut.specs -mcpu=750 -meabi -mhard-float -L$(PORTLIBS)/wiiu/lib -L$(PORTLIBS)/ppc/lib -L$(WUT)/lib
WIIU_LIBS := -lSDL2 -lwut -lm
WIIUOUT  := build/wiiu
WIIUASSETS := build/assets/wiiu
WIIU_NAME := Space Destroyer
WIIU_APPDIR := build/wiiu/sd/wiiu/apps/space_destroyer

.PHONY: all assets pc 3ds cia wiiu wiiu-sdl dist dist-wiiu clean
all: pc

build/assets/.stamp: Space\ Destroyers\ 3D.sb3 tools/build_assets.py
	python3 tools/build_assets.py "$(SB3)" build/assets
	touch $@
assets: build/assets/.stamp
src/common/costumes_gen.h: build/assets/.stamp

$(PCOUT)/space-destroyers-3d: $(PCSRC) src/common/*.h build/assets/.stamp
	mkdir -p $(PCOUT)
	$(CC) $(CFLAGS_PC) -o $@ $(PCSRC) $(SDL_LIBS) -lGL -lm
	rm -rf $(PCOUT)/assets && cp -r build/assets/pc $(PCOUT)/assets
pc: $(PCOUT)/space-destroyers-3d

3ds: build/assets/.stamp
	$(MAKE) -f Makefile.3ds
cia: build/assets/.stamp
	$(MAKE) -f Makefile.3ds cia

$(WIIUOUT)/space_destroyer.elf: $(WIIUSRC) src/common/*.h build/assets/.stamp
	mkdir -p $(WIIUOUT)
	$(PPC)gcc $(WIIU_CFLAGS) $(WIIU_LDFLAGS) -o $@ $(WIIUSRC) $(WIIU_LIBS)
$(WIIUOUT)/space_destroyer.rpx: $(WIIUOUT)/space_destroyer.elf
	$(DEVKITPRO)/tools/bin/elf2rpl $< $@
$(WIIUOUT)/space_destroyer.wuhb: $(WIIUOUT)/space_destroyer.rpx
	$(DEVKITPRO)/tools/bin/wuhbtool $< $@ --content=$(WIIUASSETS)/content --name="$(WIIU_NAME)" --short-name="$(WIIU_NAME)" \
		--author="AeEn123" --icon=$(WIIUASSETS)/meta/icon128.png --tv-image=$(WIIUASSETS)/meta/tv.png --drc-image=$(WIIUASSETS)/meta/drc.png
wiiu: $(WIIUOUT)/space_destroyer.wuhb

build/wiiu-sdl/space_destroyer: $(WIIUSRC) src/common/*.h build/assets/.stamp
	mkdir -p build/wiiu-sdl
	$(CC) -std=gnu99 -O2 -g -Wall -Isrc/common -Ithird_party $(SDL_CFLAGS) -o $@ $(WIIUSRC) $(SDL_LIBS) -lm
wiiu-sdl: build/wiiu-sdl/space_destroyer

dist-wiiu: wiiu
	mkdir -p dist
	cp $(WIIUOUT)/space_destroyer.wuhb $(WIIUOUT)/space_destroyer.rpx dist/
	rm -rf $(WIIUOUT)/sd && mkdir -p $(WIIU_APPDIR)/content
	cp $(WIIUOUT)/space_destroyer.rpx $(WIIUASSETS)/meta/icon.png src/wiiu/meta.xml $(WIIU_APPDIR)/
	cp $(WIIUASSETS)/content/* $(WIIU_APPDIR)/content/
	rm -f dist/space_destroyer_hbl.zip
	cd $(WIIUOUT)/sd && zip -qr ../../../dist/space_destroyer_hbl.zip wiiu

dist: pc cia dist-wiiu
	mkdir -p dist/screenshots
	cp space-destroyers-3d.3dsx dist/space-destroyers-3d.3dsx
	cp space-destroyers-3d.cia dist/space-destroyers-3d.cia
	rm -rf build/zip && mkdir -p build/zip/space-destroyers-3d
	cp -r $(PCOUT)/space-destroyers-3d $(PCOUT)/assets build/zip/space-destroyers-3d/
	cp README.md tools/fonts/*LICENSE* build/zip/space-destroyers-3d/
	rm -f dist/space-destroyers-3d-linux.zip
	cd build/zip && zip -qr ../../dist/space-destroyers-3d-linux.zip space-destroyers-3d

clean:
	rm -rf build/pc build/3ds build/zip build/wiiu build/wiiu-sdl space-destroyers-3d.3dsx space-destroyers-3d.cia space-destroyers-3d.elf space-destroyers-3d.smdh
