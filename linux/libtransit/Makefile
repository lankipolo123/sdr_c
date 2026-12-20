# libtransit.so - Linux build of Transit (see transit.c).
#
#   make PASSWORD_SHA256=<64 hex chars>     build with the mode password
#   make check                               run the tests (needs socat)
#
# Get the hash of a password with:  printf '%s' 'the-password' | sha256sum
# Only the hash goes into the library, never the password itself.

CC ?= gcc
CFLAGS ?= -O2
WARN = -std=c99 -Wall -Wextra -Wpedantic -Werror
PASSWORD_SHA256 ?=
DEFS = $(if $(PASSWORD_SHA256),-DTRANSIT_PASSWORD_SHA256='"$(PASSWORD_SHA256)"')

libtransit.so: transit.c
	$(CC) $(WARN) $(CFLAGS) -fPIC -shared -fvisibility=hidden $(DEFS) -o $@ $< -lpthread
	strip --strip-unneeded $@

check: libtransit.so
	./tests/run_tests.sh

clean:
	rm -f libtransit.so tests/sha_check tests/probe

.PHONY: check clean
