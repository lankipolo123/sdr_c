# Linux build of ECM Controller (no Wine). Windows builds are unchanged
# (see CLAUDE.md); the shared code in ../src compiles here through
# src/platform.h -> core/win32_shim.h.
#
#   make            the app (build/ECMController), libtransit.so, sensor service
#   make check      Linux tests (needs gcc, socat, python3)
#   make gui-check  click-through test of the app (also Xvfb, xdotool, ImageMagick)
#   needs libgtk-3-dev to build

CC ?= gcc
CFLAGS ?= -Os  # same as the Windows build (GCC 13 at -O2 flags a false array-bounds error in channels.c)
WARN = -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type
CPPFLAGS += -D_DEFAULT_SOURCE -I../src -Icore
B = build

SHARED_SRC = protocol channels connection transit_dll modbus sensor sensor_log sensor_shared
LINUX_SRC = win32_shim serial_port_posix sensor_shared_posix
CORE_OBJ = $(SHARED_SRC:%=$(B)/%.o) $(LINUX_SRC:%=$(B)/%.o)

all: $(B)/lib/libtransit.so $(B)/libecmcore.a $(B)/ecm-sensor-service $(B)/ECMController $(B)/sounds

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

$(B)/sounds: ../src/sounds/normal.wav ../src/sounds/high.wav ../src/sounds/error.wav
	mkdir -p $@ && cp $^ $@/ && touch $@

$(B)/lib/libtransit.so: libtransit/transit.c | $(B)
	$(MAKE) -C libtransit libtransit.so
	mkdir -p $(B)/lib && cp libtransit/libtransit.so $@

$(B):
	mkdir -p $(B)

check: all
	$(MAKE) -C libtransit check
	./core/tests/run_tests.sh

# the app on a virtual screen, clicked by xdotool (needs Xvfb, xdotool, ImageMagick)
gui-check: all
	./app/tests/gui_test.sh

clean:
	rm -rf $(B)
	$(MAKE) -C libtransit clean

.PHONY: all check gui-check clean
