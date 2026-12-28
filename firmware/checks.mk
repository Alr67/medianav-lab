# SPDX-License-Identifier: MIT
# Read after the firmware Makefile in the selected firmware checkout.
SUITE := $(dir $(lastword $(MAKEFILE_LIST)))
TESTS := $(SUITE)tests
RESULTS := $(abspath $(SUITE)../build/firmware)
HOST_CE := -fshort-wchar -I$(TESTS)/wince -Iplatform/wince

.PHONY: test-firmware test-private-overlay firmware-fixture screens
SCREENS ?= $(RESULTS)/screens

# Host previews of every native screen, one PPM per screen and theme.
screens: $(RESULTS)/screens-test
	mkdir -p "$(SCREENS)"
	$< "$(SCREENS)"

$(RESULTS)/screens-test: FORCE | $(RESULTS)
	$(CC) $(CFLAGS_APP) $(APP) $(TESTS)/screens.c -o $@

test-firmware: $(RESULTS)/screens-test | $(RESULTS)
	$(CC) $(CFLAGS_APP) $(APP) $(TESTS)/appmain_ui.c -o $(RESULTS)/appmain-ui-test
	$(CC) $(CFLAGS_APP) app/audio.c $(RADIO) $(TESTS)/radio.c -o $(RESULTS)/radio-test
	$(CC) $(CFLAGS_APP) vehicle/vehicle.c radio/micom.c radio/radio.c $(TESTS)/trip.c -o $(RESULTS)/trip-test
	$(CC) $(CFLAGS_APP) -Iprojection projection/rgb565.c $(TESTS)/rgb565.c -o $(RESULTS)/rgb565-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) $(MEDIA) platform/wince/directshow.c \
	    $(TESTS)/media/player.c -o $(RESULTS)/local-audio-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) $(APP) $(TESTS)/preferences_wince.c -o $(RESULTS)/preferences-test
	$(RESULTS)/appmain-ui-test
	$(RESULTS)/screens-test
	$(RESULTS)/radio-test
	$(RESULTS)/trip-test
	$(RESULTS)/local-audio-test
	$(RESULTS)/preferences-test
	$(RESULTS)/rgb565-test

test-private-overlay:
	$(PYTHON) -I $(TESTS)/private_overlay.py "$(RT)/core/tests/data/jvc-headunit.crt"

$(RESULTS):
	mkdir -p "$@"

# Always relink when switching between firmware checkouts, regardless of source mtimes.
firmware-fixture: overlay $(RESULTS)/rt/AppMain.exe
	cd out && sha256sum -c SHA256SUMS
	cp "out/Storage Card/System/AppMain.exe" "$(RESULTS)/rt/production.exe"
	cp "out/Storage Card/System/aausb.dll" "$(RESULTS)/rt/rtaausb.dll"
	cp "out/Storage Card/System/gal-root.pem" "$(RESULTS)/rt/gal-root.pem"

$(RESULTS)/rt/AppMain.exe: $(APPMAIN_INPUTS) $(SUITE)policy.c FORCE
	@mkdir -p "$(@D)"
	$(link_appmain)
