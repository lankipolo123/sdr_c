#!/bin/bash
# TEST-ONLY (Linux): runs probe.c against libtransit.so over a virtual
# serial cable (a socat pty pair, the far end played by probe.c as the
# rack) and diffs every answer with what ECM's real Transit.dll gave for
# the same commands (expected/dll_casesN.txt, recorded under Wine with the
# DLL's serial calls hooked - see probe.c).
#
#   tests/transit_compat/run_compat.sh [path/to/libtransit.so]
#
# Needs: gcc, socat. Prints PASS/FAIL per case file; exit 0 = all match.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LIB=$(realpath "${1:-$HERE/../../linux/libtransit/libtransit.so}")
WORK=$(mktemp -d)
SOCAT=
cleanup() { [ -n "$SOCAT" ] && kill "$SOCAT" 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT

gcc -std=c99 -O1 -Wall -o "$WORK/probe" "$HERE/probe.c" -ldl -lpthread || exit 2
socat pty,raw,echo=0,link="$WORK/app" pty,raw,echo=0,link="$WORK/rack" &
SOCAT=$!
for _ in $(seq 50); do [ -e "$WORK/app" ] && [ -e "$WORK/rack" ] && break; sleep 0.1; done

fail=0
for exp in "$HERE"/expected/dll_cases*.txt; do
    n=${exp##*dll_cases}; n=${n%.txt}
    cases="$HERE/cases$n.txt"; [ "$n" = 1 ] && cases="$HERE/cases.txt"
    mapfile -t CASES < "$cases"
    TRANSIT_PORTS="$WORK/app" RACK_PTY="$WORK/rack" "$WORK/probe" "$LIB" "${CASES[@]}" > "$WORK/out$n.txt" 2>&1
    if diff -u "$exp" "$WORK/out$n.txt" > "$WORK/diff$n.txt"; then
        echo "PASS $(basename "$cases") ($(grep -c '^case' "$exp") commands)"
    else
        echo "FAIL $(basename "$cases"):"; cat "$WORK/diff$n.txt"; fail=1
    fi
done
exit $fail
