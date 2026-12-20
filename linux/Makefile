# Linux build of ECM Controller (no Wine). Windows builds are unchanged
# (see CLAUDE.md); the shared code in ../src compiles here through
# src/platform.h -> core/win32_shim.h.
#
#   make            the app (build/ECMController), libtransit.so, sensor service
#   make check      Linux tests (needs gcc, socat, python3)
#   make gui-check  click-through test of the app (also Xvfb, xdotool, ImageMagick)
#   make package    the Linux download (build/ECMController-linux-x86_64.tar.gz)
#   needs libgtk-3-dev to build

CC ?= gcc
CFLAGS ?= -Os  # same as the Windows build (GCC 13 at -O2 flags a false array-bounds error in channels.c)
WARN = -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type
CPPFLAGS += -D_DEFAULT_SOURCE -I../src -Icore
B = build

SHARED_SRC = protocol channels connection transit_dll modbus sensor sensor_log sensor_shared
LINUX_SRC = win32_shim serial_port_posix sensor_shared_posix
CORE_OBJ = $(SHARED_SRC:%=$(B)/%.o) $(LINUX_SRC:%=$(B)/%.o)

all: $(B)/lib/libtransit.so $(B)/libecmcore.a $(B)/ecm-sensor-service $(B)/ECMController $(B)/ecm-probe $(B)/sounds

$(B)/%.o: ../src/%.c | $(B)
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<
$(B)/%.o: core/%.c | $(B)
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(B)/libecmcore.a: $(CORE_OBJ)
	ar rcs $@ $^

$(B)/ecm-sensor-service: core/sensor_service_posix.c $(B)/libecmcore.a
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(B)/libecmcore.a -ldl -lrt

APP_SRC = app/app_main.c app/app_draw.c app/app_logic.c
GTK_CFLAGS = $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS = $(shell pkg-config --libs gtk+-3.0)

# the app itself (GTK 3)
$(B)/ECMController: $(APP_SRC) app/app.h $(B)/libecmcore.a
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) $(GTK_CFLAGS) -o $@ $(APP_SRC) $(B)/libecmcore.a $(GTK_LIBS) -lm -ldl -lrt

# field-test hardware check (used by package/ecm-check.sh)
$(B)/ecm-probe: app/ecm_probe.c $(B)/libecmcore.a
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(B)/libecmcore.a -ldl -lrt

$(B)/sounds: ../src/sounds/normal.wav ../src/sounds/high.wav ../src/sounds/error.wav
	mkdir -p $@ && cp $^ $@/ && touch $@

# Always rebuilt (FORCE), so the library never keeps an older password.
PASSWORD_SHA256 ?=
$(B)/lib/libtransit.so: libtransit/transit.c FORCE | $(B)
	$(MAKE) -C libtransit -B libtransit.so PASSWORD_SHA256=$(PASSWORD_SHA256)
	mkdir -p $(B)/lib && cp libtransit/libtransit.so $@

$(B):
	mkdir -p $(B)

check: all
	$(MAKE) -C libtransit check
	./core/tests/run_tests.sh

# the app on a virtual screen, clicked by xdotool (needs Xvfb, xdotool, ImageMagick)
gui-check: all
	./app/tests/gui_test.sh

# the Linux download: build/ECMController-linux-x86_64.tar.gz
PKG = $(B)/pkg/ECMController
package: all
	rm -rf $(B)/pkg && mkdir -p $(PKG)/lib $(PKG)/sounds
	cp $(B)/ECMController $(B)/ecm-sensor-service $(B)/ecm-probe $(PKG)/
	cp $(B)/lib/libtransit.so $(PKG)/lib/
	cp $(B)/sounds/*.wav $(PKG)/sounds/
	cp package/install.sh package/uninstall.sh package/ecm-check.sh package/README.txt package/TESTING.txt $(PKG)/
	python3 package/make_icon.py $(PKG)/icon.png 256
	strip --strip-unneeded $(PKG)/ECMController $(PKG)/ecm-sensor-service $(PKG)/ecm-probe
	tar -C $(B)/pkg -czf $(B)/ECMController-linux-x86_64.tar.gz ECMController
	@echo "built $(B)/ECMController-linux-x86_64.tar.gz"

clean:
	rm -rf $(B)
	$(MAKE) -C libtransit clean

.PHONY: all check gui-check package clean FORCE
FORCE:
