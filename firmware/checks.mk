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
	$(CC) $(CFLAGS_APP) -DMEDIANAV_PREVIEW $(APP) $(TESTS)/screens.c -o $(RESULTS)/preview-screens-test
	$(CC) $(CFLAGS_APP) $(APP) $(TESTS)/appmain_ui.c -o $(RESULTS)/appmain-ui-test
	$(CC) $(CFLAGS_APP) app/audio.c $(RADIO) $(TESTS)/radio.c -o $(RESULTS)/radio-test
	$(CC) $(CFLAGS_APP) vehicle/vehicle.c radio/micom.c radio/radio.c $(TESTS)/trip.c -o $(RESULTS)/trip-test
	$(CC) $(CFLAGS_APP) -Iprojection projection/rgb565.c $(TESTS)/rgb565.c -o $(RESULTS)/rgb565-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) $(MEDIA) platform/wince/directshow.c \
	    $(TESTS)/media/player.c -o $(RESULTS)/local-audio-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) $(APP) $(TESTS)/preferences_wince.c -o $(RESULTS)/preferences-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) -I$(TESTS)/stock $(TESTS)/stock_check.c -o $(RESULTS)/stock-test
	$(CC) $(CFLAGS_APP) $(HOST_CE) $(TESTS)/session_check.c -o $(RESULTS)/session-test
	$(RESULTS)/stock-test
	$(RESULTS)/session-test
	$(RESULTS)/appmain-ui-test
	$(RESULTS)/screens-test
	$(RESULTS)/preview-screens-test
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

# Private harness and fault variants. Never put these in a firmware kit.
.PHONY: preview-tests
PREVIEW_TESTS := $(RESULTS)/preview
FAULTS := Hung Startup Exit Slow NoAlloc NoInput NoWatch MidGuard StopFailure Denied Unsignalled BlockedLG MissingLG MissingCamera LateProbe LateExit Busy LateFocus PaintCancel RepaintCancel
preview-tests: $(PREVIEW_TOOLS) $(PREVIEW_TESTS)/Check.exe $(FAULTS:%=$(PREVIEW_TESTS)/%.exe)

$(PREVIEW_TESTS)/Check.exe: $(TESTS)/preview_boot.c build/rt/partner.h build/libdriver.a build/libcoredll.a FORCE
	@mkdir -p $(@D)
	"$(RETRO)/bin/clang" $(PREVIEW_FLAGS) $(filter %.c %.a,$^) -o $@

FAULT_UI := $(filter-out platform/wince/setup.c platform/wince/session.c platform/wince/preview.c,$(PREVIEW_UI))
$(PREVIEW_TESTS)/%.pe: $(TESTS)/preview_fault.c $(PREVIEW_COMMON) $(FAULT_UI) $(PREVIEW_LIBS) FORCE
	@mkdir -p $(@D)
	"$(RETRO)/bin/clang" $(CFLAGS_APP) $(PREVIEW_FLAGS) -DMEDIANAV_PREVIEW -DFAULT_$* $(filter %.c %.a,$^) -o $@

$(PREVIEW_TESTS)/%.exe: $(PREVIEW_TESTS)/%.pe
	$(PYTHON) -I tools/firmware.py seal $< > $@

# The lab supplies a fresh project verification key in a disposable directory.
PERMANENT := platform/wince/permanent
ifdef TRIAL_DIR
.PHONY: permanent-fixture
permanent-fixture: $(addprefix $(TRIAL_DIR)/,Launch.exe Dashboard.exe Hang.exe Exit.exe Freeze.exe)

$(TRIAL_DIR)/Dashboard.exe $(TRIAL_DIR)/Freeze.exe: private CFLAGS_APP += -DMEDIANAV_INSTALL -DMEDIANAV_SUPERVISED
$(TRIAL_DIR)/Dashboard.exe: $(APPMAIN_INPUTS) platform/wince/policy.c $(PERMANENT)/boot.h FORCE
	$(link_appmain)

$(TRIAL_DIR)/Freeze.exe: $(filter-out platform/wince/main.c,$(APPMAIN_INPUTS)) \
                         $(TESTS)/permanent_freeze.c platform/wince/policy.c $(PERMANENT)/boot.h FORCE
	$(link_appmain)

$(TRIAL_DIR)/Launch.exe: $(PERMANENT)/boot.c $(PERMANENT)/update.c $(PERMANENT)/boot.h \
                        $(TRIAL_DIR)/issuer.h build/rt/stock.h $(PREVIEW_LIBS) FORCE
	"$(RETRO)/bin/clang" $(PREVIEW_FLAGS) -std=c11 -I"$(TRIAL_DIR)" $(filter %.c %.a,$^) -o $@

$(TRIAL_DIR)/Exit.exe: private PREVIEW_FLAGS += -DEXIT_EARLY
$(TRIAL_DIR)/Hang.exe $(TRIAL_DIR)/Exit.exe: $(TESTS)/permanent_hang.c build/libcoredll.a FORCE
	"$(RETRO)/bin/clang" $(PREVIEW_FLAGS) -std=c11 $(filter %.c %.a,$^) -o $@
endif
