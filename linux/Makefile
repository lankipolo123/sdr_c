# Linux build of ECM Controller (no Wine). Windows builds are unchanged
# (see CLAUDE.md); the shared code in ../src compiles here through
# src/platform.h -> core/win32_shim.h.
#
#   make            libtransit.so + core library + sensor service
#   make check      every Linux test (needs gcc, socat, python3)

CC ?= gcc
CFLAGS ?= -Os  # same as the Windows build (GCC 13 at -O2 flags a false array-bounds error in channels.c)
WARN = -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type
CPPFLAGS += -D_DEFAULT_SOURCE -I../src -Icore
B = build

SHARED_SRC = protocol channels connection transit_dll modbus sensor sensor_log sensor_shared
LINUX_SRC = win32_shim serial_port_posix sensor_shared_posix
CORE_OBJ = $(SHARED_SRC:%=$(B)/%.o) $(LINUX_SRC:%=$(B)/%.o)

all: $(B)/lib/libtransit.so $(B)/libecmcore.a $(B)/ecm-sensor-service

$(B)/%.o: ../src/%.c | $(B)
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<
$(B)/%.o: core/%.c | $(B)
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

$(B)/libecmcore.a: $(CORE_OBJ)
	ar rcs $@ $^

$(B)/ecm-sensor-service: core/sensor_service_posix.c $(B)/libecmcore.a
	$(CC) $(WARN) $(CFLAGS) $(CPPFLAGS) -o $@ $< $(B)/libecmcore.a -ldl -lrt

$(B)/lib/libtransit.so: libtransit/transit.c | $(B)
	$(MAKE) -C libtransit libtransit.so
	mkdir -p $(B)/lib && cp libtransit/libtransit.so $@

$(B):
	mkdir -p $(B)

check: all
	$(MAKE) -C libtransit check
	./core/tests/run_tests.sh

clean:
	rm -rf $(B)
	$(MAKE) -C libtransit clean

.PHONY: all check clean
