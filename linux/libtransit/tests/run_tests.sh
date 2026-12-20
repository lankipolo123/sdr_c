#!/bin/bash
# TEST-ONLY: everything `make check` runs for libtransit.so.
#   1. SHA-256 matches sha256sum for every length 0..200
#   2. the password check accepts only the built-in password
#   3. port handling: skips ports that aren't the rack, one program at a time,
#      a pulled cable reads as DisConnected / -1
#   4. every command gives the same answer as ECM's Transit.dll
#      (tests/transit_compat/run_compat.sh)
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
LIBDIR=$(cd "$HERE/.." && pwd)
WORK=$(mktemp -d)
SOCAT=
RACK=
cleanup() { kill $SOCAT $RACK 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT
fail=0
ok()  { echo "PASS $1"; }
bad() { echo "FAIL $1"; fail=1; }

# 1. SHA-256
gcc -std=c99 -Wall -Wextra -o "$WORK/sha_check" "$HERE/sha_check.c" -lpthread || exit 2
shafail=0
for n in $(seq 0 200); do
    want=$(python3 -c "import sys;sys.stdout.write(''.join(chr(97+i%26) for i in range($n)))" | sha256sum | cut -d' ' -f1)
    [ "$("$WORK/sha_check" "$n")" = "$want" ] || { shafail=1; echo "  sha mismatch at length $n"; }
done
[ $shafail = 0 ] && ok "sha256 (lengths 0-200)" || bad "sha256"

# 2. password: a test build with a known hash
gcc -std=c99 -Wall -o "$WORK/lib_check" "$HERE/lib_check.c" -ldl || exit 2
make -s -C "$LIBDIR" -B libtransit.so PASSWORD_SHA256=$(printf '%s' 'test pass 123' | sha256sum | cut -d' ' -f1) >/dev/null
cp "$LIBDIR/libtransit.so" "$WORK/libtransit_pw.so"
make -s -C "$LIBDIR" -B libtransit.so >/dev/null   # back to the build without a password
r=$("$WORK/lib_check" "$WORK/libtransit_pw.so" password 'test pass 123')$("$WORK/lib_check" "$WORK/libtransit_pw.so" password 'test pass 12')$("$WORK/lib_check" "$WORK/libtransit_pw.so" password '')$("$WORK/lib_check" "$WORK/libtransit_pw.so" password 'Test pass 123')
[ "$r" = 1000 ] && ok "password accepted only when exact" || bad "password ($r, want 1000)"
r=$("$WORK/lib_check" "$LIBDIR/libtransit.so" password 'test pass 123')$("$WORK/lib_check" "$LIBDIR/libtransit.so" password '')
[ "$r" = 00 ] && ok "no password built in -> everything refused" || bad "no-password build ($r)"
if strings "$WORK/libtransit_pw.so" | grep -q 'test pass 123'; then bad "password text found in the library"; else ok "password text not in the library"; fi

# 3. ports
socat pty,raw,echo=0,link="$WORK/app" pty,raw,echo=0,link="$WORK/dev" 2>/dev/null &
SOCAT=$!
for _ in $(seq 50); do [ -e "$WORK/app" ] && [ -e "$WORK/dev" ] && break; sleep 0.1; done
python3 "$LIBDIR/../../tests/transit_compat/fake_rack.py" "$WORK/dev" "$WORK/rack.log" &
RACK=$!
sleep 0.3
r=$(echo | TRANSIT_PORTS=/nonexistent "$WORK/lib_check" "$LIBDIR/libtransit.so" connect | head -1)
[ "$r" = "connect DisConnected" ] && ok "no rack -> DisConnected" || bad "no rack ($r)"
mkfifo "$WORK/go"
TRANSIT_PORTS="/nonexistent:/dev/null,$WORK/app" "$WORK/lib_check" "$LIBDIR/libtransit.so" connect < "$WORK/go" > "$WORK/held.txt" &
HOLDER=$!
exec 3> "$WORK/go"
sleep 0.5
[ "$(head -1 "$WORK/held.txt")" = "connect Connected" ] && ok "finds the rack after ports that aren't it" || bad "port list ($(cat "$WORK/held.txt"))"
r=$(echo | TRANSIT_PORTS="$WORK/app" "$WORK/lib_check" "$LIBDIR/libtransit.so" connect | head -1)
[ "$r" = "connect DisConnected" ] && ok "second program can't grab the rack's port" || bad "exclusive open ($r)"
kill $RACK $SOCAT 2>/dev/null; wait $RACK $SOCAT 2>/dev/null; RACK=; SOCAT=
echo go >&3; exec 3>&-
wait $HOLDER
r=$(tail -2 "$WORK/held.txt" | tr '\n' ' ')
[ "$r" = "send -1 check DisConnected " ] && ok "pulled cable -> send -1, DisConnected" || bad "pulled cable ($r)"

# 4. same answers as the Windows DLL
"$LIBDIR/../../tests/transit_compat/run_compat.sh" "$LIBDIR/libtransit.so" 2>/dev/null || fail=1

[ $fail = 0 ] && echo "ALL PASS" || echo "SOME TESTS FAILED"
exit $fail
