# NXMusic - builds the app (.nro), the background sysmodule (.nsp) and the
# Tesla overlay (.ovl), then lays them out like the root of an SD card in dist/.
#
#   make            build everything + dist/
#   make clean
#
# Requires DEVKITPRO (devkitA64 + libnx + switch portlibs).

export DEVKITPRO ?= $(HOME)/devkitpro
export PATH := $(DEVKITPRO)/tools/bin:$(DEVKITPRO)/devkitA64/bin:$(PATH)

# The app links ffmpeg (video wallpapers); use a devkitPro that has switch-ffmpeg
# for it when available (e.g. the pacman install in /opt/devkitpro).
APP_DEVKITPRO ?= $(if $(wildcard /opt/devkitpro/portlibs/switch/include/libavformat/avformat.h),/opt/devkitpro,$(DEVKITPRO))

TID  := 420000000000594D
DIST := dist

.PHONY: all app sysmodule overlay dist clean

all: dist

app:
	@DEVKITPRO=$(APP_DEVKITPRO) PATH=$(APP_DEVKITPRO)/tools/bin:$(APP_DEVKITPRO)/devkitA64/bin:$$PATH $(MAKE) -C app
sysmodule:
	@$(MAKE) -C sysmodule
overlay:
	@$(MAKE) -C overlay

dist: app sysmodule overlay
	@rm -rf $(DIST)
	@mkdir -p $(DIST)/switch/nxmusic $(DIST)/switch/.overlays $(DIST)/atmosphere/contents/$(TID)/flags \
	          $(DIST)/config/nxmusic $(DIST)/music
	@cp app/nxmusic.nro $(DIST)/switch/nxmusic/nxmusic.nro
	@cp sysmodule/nxmsvc.nsp $(DIST)/atmosphere/contents/$(TID)/exefs.nsp
	@touch $(DIST)/atmosphere/contents/$(TID)/flags/boot2.flag
	@cp sysmodule/toolbox.json $(DIST)/atmosphere/contents/$(TID)/toolbox.json
	@cp overlay/nxmusic-overlay.nro $(DIST)/switch/.overlays/nxmusic.ovl
	@cp config/README-cookies.txt $(DIST)/config/nxmusic/README-cookies.txt
	@[ -f config/cacert.pem ] && cp config/cacert.pem $(DIST)/config/nxmusic/cacert.pem || true
	@cd $(DIST) && zip -qr ../nxmusic.zip .
	@echo "dist/ and nxmusic.zip ready - copy the contents of dist/ to the root of your SD card."

clean:
	@$(MAKE) -C app clean
	@$(MAKE) -C sysmodule clean
	@$(MAKE) -C overlay clean
	@rm -rf $(DIST) nxmusic.zip
