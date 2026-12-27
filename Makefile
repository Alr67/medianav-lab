# SPDX-License-Identifier: MIT
CC ?= cc
CLANG ?= clang
PYTHON ?= python3
RETRO ?= build/clang-retro-core-linux-x86_64
WINCE_SDK ?= build/wince-sdk
POCKETHLE ?= pockethle
AA ?= build/medianav-android-auto
AARE ?= build/prototux-aare
BEARSSL ?= build/bearssl-0.6
H264BSD ?= build/h264bsd
MINMEA ?= build/minmea
QEMU ?= build/qemu/qemu-system-mipsel

APP := app/lab.c app/raster.c radio/radio.c
HEADERS := app/lab.h app/raster.h radio/radio.h third_party/font/glyphs.inc
CFLAGS_LAB := -std=c11 -O2 -Wall -Wextra -Werror -Iapp -Iradio
EXPORTS := lab_reset lab_set_player lab_set_phone lab_tap lab_volume lab_showing_gps web_gps web_pixels web_control web_rt

.DELETE_ON_ERROR:
.PHONY: test web serve wince test-web test-wince test-aa test-rom test-ehci test-aausb test-desktop test-boot test-usb \
        test-storage test-audio test-mic test-duplex test-player test-player-h264 test-media test-media-sdl \
        wince-gps test-gps test-gps-ui test-nmea test-projection test-aoa-peer demo-projection test-projection-demo test-aare \
        demo-aare-app wince-radio test-radio
test: build/ui-test build/rgb565-test build/radio-test build/appmain-ui-test
	./build/appmain-ui-test
	./build/ui-test
	./build/radio-test
	./build/rgb565-test
	$(PYTHON) -B -m unittest discover -s rom -v

build build/web:
	mkdir -p $@

build/ui-test: $(APP) $(HEADERS) tests/ui.c | build
	$(CC) $(CFLAGS_LAB) $(APP) tests/ui.c -o $@

build/appmain-ui-test: $(APP) $(HEADERS) tests/appmain_ui.c | build
	$(CC) $(CFLAGS_LAB) -DLAB_APPMAIN $(filter %.c,$^) -o $@

MICOM_RADIO := radio/micom.c radio/micom.h radio/radio.h
build/radio-test: $(MICOM_RADIO) radio/radio.c tests/radio.c | build
	$(CC) $(CFLAGS_LAB) $(filter %.c,$^) -o $@

build/rgb565-test: projection/rgb565.c projection/rgb565.h tests/rgb565.c | build
	$(CC) $(CFLAGS_LAB) -Iprojection $(filter %.c,$^) -o $@

web: build/web/index.html

build/web/index.html: platform/web/bundle.py platform/web/index.html platform/web/lab.js \
                    platform/web/lab.css build/web/lab.wasm LICENSE third_party/font/LICENSE
	$(PYTHON) $<

build/web/lab.wasm: $(APP) $(HEADERS) platform/web/wasm.c Makefile | build/web
	$(CLANG) --target=wasm32 $(CFLAGS_LAB) -ffreestanding -fno-builtin -nostdlib \
	    -Wl,--no-entry -Wl,--export-memory $(foreach sym,$(EXPORTS),-Wl,--export=$(sym)) \
	    $(APP) platform/web/wasm.c -o $@

serve: web
	$(PYTHON) -m http.server 8000 --bind 127.0.0.1 --directory build/web

test-web: web
	$(PYTHON) tests/ui_web.py build/web/index.html build/screenshots $(if $(CHROMIUM),--browser "$(CHROMIUM)")

wince: build/medianav.exe
wince-gps: build/medianav-gps.exe
wince-radio: build/medianav-radio.exe

build/libcoredll.a: $(WINCE_SDK)/defs/coredll.def
build/libwave.a: tests/wave.def
build/libdriver.a: platform/wince/coredll-extra.def

build/libcoredll.a build/libwave.a build/libdriver.a: | build
	"$(RETRO)/bin/llvm-dlltool" -m r4000 -d $< -l $@

CE_TARGET := -target mipsel-pc-wince6.0-gnu -march=mips2 -ffreestanding -fno-builtin -nostdlib
CE_CC = "$(RETRO)/bin/clang" $(CE_TARGET) $(CFLAGS_LAB) -Iplatform/wince/include -fuse-ld=lld

NMEA := gps/stream.c gps/stream.h app/lab.h radio/radio.h $(MINMEA)/minmea.c $(MINMEA)/minmea.h
GPS := $(NMEA) platform/wince/gps.c platform/wince/gps.h $(wildcard platform/wince/include/*.h) build/libdriver.a

build/nmea-test: $(NMEA) tests/nmea.c Makefile | build
	$(CC) $(CFLAGS_LAB) -D_DEFAULT_SOURCE -Igps -I$(MINMEA) $(filter %.c,$^) -o $@

test-nmea: build/nmea-test
	./build/nmea-test

build/gps-check.exe: tests/gps_wince.c $(GPS)
build/medianav-gps.exe: $(GPS)
build/medianav-gps.exe: CFLAGS_LAB += -DLAB_GPS
build/gps-check.exe build/medianav-gps.exe: CFLAGS_LAB += -Igps -I$(MINMEA) -Iplatform/wince -ffunction-sections -fdata-sections
build/gps-check.exe build/medianav-gps.exe: CE_LDFLAGS += -Wl,--gc-sections

build/medianav.exe build/medianav-gps.exe build/medianav-radio.exe: $(APP) $(HEADERS) platform/wince/main.c build/libdriver.a
build/medianav-radio.exe build/radio-check.exe build/rt/AppMain.exe: $(MICOM_RADIO) platform/wince/micom_radio.c platform/wince/micom_radio.h \
                                             platform/wince/include/windows.h platform/wince/include/string.h build/libdriver.a
build/medianav-radio.exe build/rt/AppMain.exe: CFLAGS_LAB += -DLAB_MICOM_RADIO
build/radio-check.exe: tests/radio_wince.c
build/radio-check.exe: CFLAGS_LAB += -Iplatform/wince
build/storage-check.exe: tests/storage_wince.c
build/audio-check.exe: tests/audio_wince.c platform/wince/include/windows.h build/libwave.a
build/duplex-check.exe: tests/duplex_wince.c platform/wince/include/windows.h build/libwave.a
build/mic-check.exe build/recovery-check.exe: platform/wince/include/windows.h platform/wince/include/string.h \
            tests/include/stdio.h platform/wince/include/stdlib.h build/libwave.a $(AA)/core/aa.h \
            $(AA)/platform/windows/win.h $(AA)/platform/windows/down3.c $(AA)/platform/windows/down3.h
build/mic-check.exe build/recovery-check.exe: CFLAGS_LAB += -Itests/include -I$(AA)/core -I$(AA)/platform/windows
build/mic-check.exe: tests/mic_wince.c $(AA)/platform/windows/audio.c

# The probe includes the generated source to intercept wave calls only in this executable.
build/recovery-check.exe: tests/recovery_wince.c build/projection-audio.c build/libcoredll.a Makefile
	$(CE_CC) -DLAB_PROJECTION -Ibuild $(filter-out build/projection-audio.c,$(filter %.c %.a,$^)) \
	    -Wl,-e,WinMain,--no-insert-timestamp -o $@

build/aausb-check.exe build/projection.exe build/aau.dll: CFLAGS_LAB += -Itests/include -I$(AA)/platform/ehci -isystem $(AA)/platform/wince
build/aausb-check.exe build/projection.exe build/aau.dll: platform/wince/include/windows.h platform/wince/include/string.h tests/include/winioctl.h \
                                    $(AA)/platform/ehci/ehci.h $(AA)/platform/wince/aausb.h build/libdriver.a
build/aausb-check.exe build/projection.exe: tests/accessory_wince.c tests/accessory_wince.h
build/aausb-check.exe: tests/aausb_wince.c
# LLD places DWORD export tables after the NUL-terminated DLL name. Keep its size a multiple of four.
build/aau.dll: tests/sync_wince.c tests/include/pkfuncs.h tests/include/stdio.h Makefile \
               $(AA)/platform/wince/aausb.c $(AA)/platform/wince/aausb.def $(AA)/platform/ehci/ehci.c build/libcoredll.a
	$(CE_CC) -shared -D__asm=lab_mips_sync $(filter %.c %.def %.a,$^) -Wl,-e,DllMain,--no-insert-timestamp -o $@

build/bearssl/libbearssl.a: $(BEARSSL)/Makefile $(wildcard $(BEARSSL)/src/*/*.c $(BEARSSL)/src/*.h $(BEARSSL)/inc/*.h) \
                            platform/wince/include/windows.h platform/wince/include/string.h tests/include/wincrypt.h Makefile | build
	$(MAKE) -s -B -C "$(BEARSSL)" lib BUILD="$(CURDIR)/build/bearssl" \
	    CC="$(abspath $(RETRO))/bin/clang" AR="$(abspath $(RETRO))/bin/llvm-ar" \
	    CFLAGS="$(CE_TARGET) -O2 -std=c11 -ffunction-sections -fdata-sections \
	        -I$(CURDIR)/platform/wince/include -I$(CURDIR)/tests/include \
	        -DBR_USE_WIN32_RAND=1 -DBR_USE_WIN32_TIME=0 -DBR_USE_UNIX_TIME=0"

H264_OBJECTS := $(patsubst $(H264BSD)/src/%.c,build/video/%.o,$(wildcard $(H264BSD)/src/*.c))
build/video/%.o: $(H264BSD)/src/%.c $(wildcard $(H264BSD)/src/*.h) tests/include/memory.h \
                 platform/wince/include/stdlib.h platform/wince/include/string.h Makefile | build
	@mkdir -p $(@D)
	"$(RETRO)/bin/clang" $(CE_TARGET) -O2 -std=c11 -fno-strict-aliasing -ffunction-sections -fdata-sections \
	    -Itests/include -Iplatform/wince/include -c $< -o $@

# Rebuild when AA names another checkout, even if its files are older.
build/core-path: FORCE | build
	@echo '$(abspath $(AA))' | cmp -s - $@ || echo '$(abspath $(AA))' > $@
FORCE:
build/aau.dll build/aausb-check.exe build/mic-check.exe build/recovery-check.exe build/projection.exe: build/core-path

# Keep the voice-first experiment separate from the unmodified test-mic baseline.
build/projection-audio.c: $(AA)/platform/windows/audio.c third_party/medianav-android-auto/ce-audio.patch build/core-path | build
	patch --batch --forward --fuzz=0 --reject-file=- --output=$@ $< < $(word 2,$^)

build/phone-core/aa.c build/phone-core/aa.h &: $(AA)/core/aa.c $(AA)/core/aa.h third_party/medianav-android-auto/phone-media.patch build/core-path | build
	mkdir -p $(@D)
	cp $(filter %.c %.h,$^) $(@D)
	patch --batch --forward --fuzz=0 --reject-file=- -d $(@D) -p2 < $(filter %.patch,$^)

RT_APPS := build/rt/projection.exe build/rt/AppMain.exe
PROJECTION_APPS := build/projection.exe $(RT_APPS)
$(PROJECTION_APPS): $(APP) $(HEADERS) platform/wince/main.c tests/projection_wince.c tests/projection_wince.h \
                      $(AA)/platform/wince/wait.c $(AA)/platform/wince/wait.h \
                      projection/video.c projection/video.h projection/rgb565.c projection/rgb565.h \
                      projection/phone_media.h \
                      tests/include/memory.h tests/include/stdio.h \
                      $(H264BSD)/src/h264bsd_decoder.h $(H264_OBJECTS) \
                      $(AA)/core/pb.h $(AA)/platform/windows/win.h \
                      build/projection-audio.c $(AA)/platform/windows/down3.c $(AA)/platform/windows/down3.h \
                      build/bearssl/libbearssl.a build/libwave.a
build/projection.exe: projection/phone_media.c build/phone-core/aa.c build/phone-core/aa.h $(AA)/core/pb.c
build/projection.exe: CFLAGS_LAB += -Ibuild/phone-core
$(PROJECTION_APPS): CFLAGS_LAB += -DLAB_PROJECTION -Itests -Iprojection -I$(AA)/core -I$(AA)/platform/windows \
                                   -I$(BEARSSL)/inc -I$(H264BSD)/src -fno-strict-aliasing -ffunction-sections -fdata-sections
$(PROJECTION_APPS): CE_LDFLAGS += -Wl,--gc-sections

build/medianav.exe build/medianav-gps.exe build/medianav-radio.exe build/storage-check.exe build/audio-check.exe build/mic-check.exe \
build/duplex-check.exe build/aausb-check.exe build/gps-check.exe $(PROJECTION_APPS) build/radio-check.exe: build/libcoredll.a Makefile
	$(CE_CC) $(filter %.c %.o %.a,$^) -Wl,-e,WinMain,--no-insert-timestamp $(CE_LDFLAGS) -o $@

test-wince: wince web
	node tests/compare.mjs "$(POCKETHLE)"

test-rom: | build
	PYTHONPATH=rom $(PYTHON) -B tests/board.py "$(QEMU)"

EHCI_FLAGS := --target=mipsel-none-elf -march=mips32 -mabi=32 -mno-abicalls -G0 -fno-pic \
              -ffreestanding -fno-stack-protector -O2 -Wall -Wextra -Werror -Itests/ehci -I$(AA)/platform/ehci

test-ehci: | build
	$(CLANG) $(EHCI_FLAGS) -c tests/ehci/start.S -o build/start.o
	$(CLANG) $(EHCI_FLAGS) -c tests/ehci/guest.c -o build/guest.o
	$(CLANG) $(EHCI_FLAGS) -c $(AA)/platform/ehci/ehci.c -o build/ehci.o
	ld.lld -m elf32ltsmip -T tests/ehci/guest.ld -o build/ehci.elf build/start.o build/guest.o build/ehci.o
	llvm-objcopy -O binary build/ehci.elf build/ehci.bin
	PYTHONPATH=rom $(PYTHON) -B tests/ehci.py "$(QEMU)" build/ehci.bin

test-desktop: | build
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/boot.py "$(QEMU)" "$(IMAGE)" --desktop

test-aausb: build/aausb-check.exe build/aau.dll
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/aausb.py "$(QEMU)" "$(IMAGE)"

test-aoa-peer: test-ehci
	PYTHONPATH=rom $(PYTHON) -B tests/aoa_peer.py "$(QEMU)" build/ehci.bin
	PYTHONPATH=rom $(PYTHON) -B tests/test_aare_app.py

test-projection: build/projection.exe build/aau.dll build/recovery-check.exe web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/guest_io.py "$(QEMU)" "$(IMAGE)" recovery
	PYTHONPATH=rom $(PYTHON) -B tests/projection.py "$(QEMU)" "$(IMAGE)"
	PYTHONPATH=rom $(PYTHON) -B tests/projection_audio.py "$(QEMU)" "$(IMAGE)"

test-aare: build/projection.exe build/aau.dll build/phone.h264 web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	bash tests/aare/build.sh "$(AARE)"
	PYTHONPATH=rom $(PYTHON) -B tests/aare_projection.py "$(QEMU)" "$(IMAGE)" "$$(cat build/aare/classpath.txt)"

demo-aare-app: build/projection.exe build/aau.dll
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/aare_app.py "$(QEMU)" "$(IMAGE)" "$${AARE_DEVICE:?Set AARE_DEVICE to the Android test serial}"

build/phone-screen: tests/phone_screen.c app/raster.c $(HEADERS) | build
	$(CC) $(CFLAGS_LAB) $(filter %.c,$^) -o $@

.INTERMEDIATE: build/phone.yuv
build/phone.yuv: build/phone-screen Makefile
	$< | gst-launch-1.0 -q fdsrc ! rawvideoparse format=rgb16 width=800 height=480 framerate=30/1 ! \
	    videoconvert ! 'video/x-raw,format=I420,colorimetry=bt601' ! filesink location=$@

build/phone.h264: build/phone.yuv Makefile
	x264 --log-level warning --no-progress --input-res 800x480 --fps 30 --threads 1 \
	    --profile baseline --preset ultrafast --qp 10 --keyint 1 --colormatrix smpte170m --aud -o $@ $<

demo-projection test-projection-demo: build/projection.exe build/aau.dll build/phone.h264
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/phone_demo.py "$(QEMU)" "$(IMAGE)" $(if $(filter demo-projection,$@),--display,--check)

test-boot test-usb: wince web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/boot.py "$(QEMU)" "$(IMAGE)" $(if $(filter test-usb,$@),--usb)

test-gps-ui: wince-gps web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/boot.py "$(QEMU)" "$(IMAGE)" --gps

# Keep the moving noise above the player's controls to test pause and resume.
BARS = videotestsrc num-buffers=120 pattern=smpte ! \
       'video/x-raw,format=I420,width=400,height=240,framerate=8/1' ! videoflip video-direction=vert

build/bars.avi: Makefile | build
	gst-launch-1.0 -q avimux name=mux ! filesink location=$@ \
	    $(BARS) ! jpegenc quality=85 ! queue ! mux. \
	    audiotestsrc freq=600 volume=0.1 samplesperbuffer=4800 num-buffers=150 ! \
	    'audio/x-raw,rate=48000,channels=2,format=S16LE' ! queue ! mux.

.INTERMEDIATE: build/bars.yuv
build/bars.yuv: Makefile | build
	gst-launch-1.0 -q $(BARS) ! filesink location=$@

build/bars.mkv: build/bars.yuv
	x264 --log-level warning --input-res 400x240 --fps 8 --keyint 8 \
	    --profile baseline --preset ultrafast -o $@ $<

build/media.img: build/bars.avi build/bars.mkv
	mformat -i $@ -C -T 131072 -F ::
	mcopy -i $@ build/bars.avi ::/video.avi
	mcopy -i $@ build/bars.mkv ::/video.mkv

test-media test-media-sdl: build/media.img wince web
	@test -n "$(IMAGE)" && test -n "$(PLAYER)" || \
	    { echo "Set IMAGE and PLAYER as described in docs/development.md" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/media.py "$(QEMU)" "$(IMAGE)" "$(PLAYER)" "$<" \
	    $(if $(filter test-media-sdl,$@),--sdl)

test-player: build/bars.avi
test-player-h264: build/bars.mkv

test-player test-player-h264:
	@test -n "$(IMAGE)" && test -n "$(PLAYER)" || \
	    { echo "Set IMAGE and PLAYER as described in docs/development.md" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/player.py "$(QEMU)" "$(IMAGE)" "$(PLAYER)" "$<"

test-storage: build/storage-check.exe
test-audio: build/audio-check.exe
test-mic: build/mic-check.exe
test-duplex: build/duplex-check.exe
test-gps: build/gps-check.exe
test-radio: build/radio-check.exe wince-radio
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/radio_ui.py "$(QEMU)" "$(IMAGE)"

test-storage test-audio test-mic test-duplex test-gps:
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/guest_io.py "$(QEMU)" "$(IMAGE)" "$(@:test-%=%)"

test-aa: | build
	$(CC) $(CFLAGS_LAB) -Iprojection -I$(AA)/core tests/phone_media.c projection/phone_media.c $(AA)/core/pb.c -o build/phone-media
	./build/phone-media
	$(CC) -O2 -I$(AA)/platform/wince $(AA)/tests/test_wait.c \
	    $(AA)/platform/wince/wait.c $(AA)/platform/wince/night.c -o build/aa-wait
	./build/aa-wait
	$(CC) -O2 -I$(AA)/platform/ehci $(AA)/tests/test_ehci.c \
	    $(AA)/platform/ehci/ehci.c -o build/aa-ehci
	./build/aa-ehci
	$(CC) -O2 -I$(AA)/platform/dshow $(AA)/tests/test_filler.c \
	    $(AA)/platform/dshow/filler.c -o build/aa-filler
	./build/aa-filler
	$(CC) -O2 -I$(AA)/platform/windows $(AA)/tests/test_down3.c \
	    $(AA)/platform/windows/down3.c -lm -o build/aa-down3
	./build/aa-down3

include projection/rt.mk

.PHONY: wince-rt demo-rt test-rt test-rt-aare probe-rt
wince-rt: build/rt/projection.exe build/rt/rtaausb.dll
$(RT_APPS): projection/rt_session.c projection/rt_session.h projection/rt_driver.h \
                        tests/accessory_wince.c tests/accessory_wince.h $(AA)/core/aa.h \
                        $(RT)/drivers/au1300/aausb.h $(RT)/drivers/au1300/ehci.h \
                        tests/include/wincrypt.h tests/include/winioctl.h platform/wince/include/windows.h \
                        $(RT_LIBS)
$(RT_APPS): private CFLAGS_LAB += -DLAB_RT -Itests/include -I$(RT)/drivers/au1300 \
                        -isystem $(AA)/platform/wince $(RT_INCLUDES)

demo-rt test-rt: wince-rt build/phone.h264
demo-rt:
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/phone_demo.py "$(QEMU)" "$(IMAGE)" --rt --display

test-rt: web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/phone_demo.py "$(QEMU)" "$(IMAGE)" --rt --check
	PYTHONPATH=rom $(PYTHON) -B tests/projection.py "$(QEMU)" "$(IMAGE)" --rt
	PYTHONPATH=rom $(PYTHON) -B tests/projection_audio.py "$(QEMU)" "$(IMAGE)" --rt

probe-rt: wince-rt
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/rt_limits.py "$(QEMU)" "$(IMAGE)"

test-rt-aare: wince-rt build/phone.h264 web
	@test -n "$(IMAGE)" || { echo "Set IMAGE to a local NK.bin" >&2; exit 1; }
	bash tests/aare/build.sh "$(AARE)"
	PYTHONPATH=rom $(PYTHON) -B tests/aare_projection.py "$(QEMU)" "$(IMAGE)" "$$(cat build/aare/classpath.txt)" --rt

.PHONY: wince-appmain test-appmain
wince-appmain: build/rt/AppMain.exe build/rt/rtaausb.dll
build/rt/AppMain.exe: private CFLAGS_LAB += -DLAB_APPMAIN

test-appmain: wince-appmain
	@test -n "$(IMAGE)" && test -n "$(SIM)" || { echo "Set IMAGE and SIM to the private CE kernel and MICOM fixture" >&2; exit 1; }
	PYTHONPATH=rom $(PYTHON) -B tests/appmain.py "$(IMAGE)" "$(SIM)"
