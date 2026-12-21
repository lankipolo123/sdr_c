# Handoff notes: ECM Controller (sdr_c)

Win32 native C app, no CRT-heavy deps. Sibling repos exist (e.g. `sdr_app`,
a separate Python/Qt app) — verify `git remote -v` shows `lankipolo123/sdr_c`
before doing anything, since a session can start pointed at the wrong repo.

## Environment resets happen mid-session, silently

The whole sandbox (filesystem, installed packages, uploaded files) can get
wiped between turns. Only what's been `git push`ed survives. Signs: a `Read`
that worked a moment ago now says "File does not exist"; `which <tool>` comes
back empty for something just installed. Recovery: re-clone, reinstall the
toolchain via apt, and **re-request any uploaded file from the user** —
uploads never survive a reset and can't be recovered locally.

**`Transit.dll` may be missing** after a reset (uploads never survive one) —
ask the user for it before doing a "final" build; a copy also isn't in git
(`dll/` is gitignored, proprietary vendor file). As of the last session the
real DLL is small (68KB) and dynamically links against the VC++ runtime
(`msvcp140.dll`/`vcruntime140.dll`/`vcruntime140_1.dll`) - see the vcredist/
section below, and transit_dll.h's header comment for which exports a given
DLL build has (`GetDllPassword` vs `ValidateDllPassword` - it's changed
between builds already, check before assuming either exists).

## Build commands (plain dev exe)

```
x86_64-w64-mingw32-windres src/app.rc -O coff -o src/app_res.o
x86_64-w64-mingw32-gcc -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type -mwindows -Os -s \
  -fno-ident -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -o digital_noise_config_multi.exe src/main.c src/connection.c src/channels.c src/protocol.c \
  src/serial_port.c src/modbus.c src/sensor.c src/sensor_log.c src/sensor_shared.c src/transit_dll.c src/app_res.o \
  -ladvapi32 -lgdi32 -luser32 -lmsimg32 -lgdiplus -lsetupapi -lwinmm
```

`build.bat` in the repo root is stale (missing `-lgdiplus -lsetupapi`, and the
`sensor_log.c`/`sensor_shared.c` files) — don't trust it blindly, it hasn't
been kept in sync.

### Background service exe (separate binary, separate build command)

```
x86_64-w64-mingw32-windres src/sensor_service.rc -O coff -o src/sensor_service_res.o
x86_64-w64-mingw32-gcc -std=c99 -Wall -Wextra -Wpedantic -Werror -Wno-cast-function-type -Os -s \
  -fno-ident -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -o ECMControllerSensorService.exe src/sensor_service.c src/serial_port.c src/modbus.c src/sensor.c \
  src/sensor_log.c src/sensor_shared.c src/sensor_service_res.o \
  -ladvapi32 -luser32
```

No `-mwindows` (console subsystem, so `printf` in `--debug` mode is actually
visible) and it does NOT get obfuscated/protected - it has no vendor DLL path
or password to hide, unlike the main exe. See "Background sensor service"
below for what this is and how to test it.

**Direct decision (2026-09-24): ship the PLAIN build, not the obfuscated one.**
Windows Defender was flagging real installs as a virus - unsigned exe, zero
accumulated hash reputation (changes every rebuild), and the obfuscated
build's own string-hiding + `LoadLibraryA`-ing a vendor DLL at runtime is a
textbook AV heuristic false-positive profile. Traded away for what the
obfuscation actually bought (hiding literal strings from a casual binary
viewer, not real protection). So: build straight from `src/` with the plain
dev exe command above, run `makensis installer.nsi` against THAT exe, ship
it. Do NOT run `tools/obfuscate.py`/build from `build_obf/src/` for a normal
ship - that pipeline is being kept (see gotchas below, still accurate) in
case a real signing story shows up later and obfuscation is worth
reconsidering, but it is NOT the default anymore. If asked to bring it back,
this is a reversal of a direct decision - confirm before doing it.

## Obfuscation gotchas (`tools/obfuscate.py` -> `build_obf/src/`) - NOT currently used for shipping, see above

Regenerating the obfuscated source needs manual hand-fixes every time, for
things the script doesn't handle automatically:

- `PARITY_LABELS`, `LEVEL_LABELS` - need backing-buffer arrays +
  `obf_init_label_arrays()` called in `WinMain`
- `row_select_items` - inline decode-on-declaration (block-local array)
- `MODE_NAMES` (in `protocol.c`) - lazy-init-on-first-call
- `TRANSIT_DLL_PATH` macro (in `connection.c`) - manual conversion

Skipping any of these breaks the protected build silently or at runtime, not
at compile time.

**A 5th case has bitten this twice now**: any `static const char foo[] =
"literal";` at file/function scope that ISN'T in `KNOWN_ARRAY_NAMES` still
gets auto-transformed into `static const char foo[] = obf_decode(...);` -
which doesn't compile (a static initializer must be a compile-time constant,
and a function call isn't one). This has happened to the CSV header string in
`sensor_log.c`'s `sensor_log_start_new_week()` in both `build_obf/` regens so
far. Fix: change `static const char x[] = ...` to `const char *x = ...` (drop
`static`, use a pointer not an array) and switch any `sizeof(x)` on it to
`lstrlenA(x)`. Check the build error - it will say "invalid initializer" at
the exact line - rather than trying to spot these by eye beforehand.

Only the GUI (`digital_noise_config_multi.exe`) gets obfuscated. The
background service exe is built straight from `src/` (see its own build
command above) - it has nothing worth hiding.

## vcredist/ - Transit.dll's own runtime dependency

`vcredist/` holds 3 genuine Microsoft DLLs (`msvcp140.dll`, `vcruntime140.dll`,
`vcruntime140_1.dll`), committed to git (not proprietary, unlike Transit.dll -
see `vcredist/README.md` for exactly how they were extracted straight from
Microsoft's own `vc_redist.x64.exe` and why this is legitimate). `installer.nsi`
installs them next to the exe. This exists because Transit.dll is an MSVC
build that fails to load with error 126 ("module not found") on a machine
missing the VC++ Redistributable - a real, confirmed report, not a
hypothetical. If Microsoft ships a newer Transit.dll build requiring a newer
runtime version, re-run the extraction steps in `vcredist/README.md`.

## Background sensor service (ECMControllerSensorService.exe)

Direct request: keep BAY1-4 CSV logging running even after the GUI is
closed. Solved with a real Windows Service (`src/sensor_service.c`), not a
tray-minimize or a plain background process - see the commit that added
this for the full tradeoff writeup the user chose between. Key points for
picking this back up:

- **Opt-in, not automatic.** `installer.nsi` bundles the service exe but
  does NOT register it as a running service - that needs admin rights,
  which the base app install deliberately doesn't require (see that file's
  own top comment on why: writing to Program Files without elevation
  silently breaks all persisted settings). Registration happens via
  separate Start Menu shortcuts ("Install/Uninstall Background Logger
  Service") that run the service exe with `--install`/`--uninstall`, each
  triggering its own UAC prompt via `src/service_admin.manifest`
  (`requireAdministrator`) - independent of the main installer's own
  unprivileged level.
- **Owns the sensor COM port exclusively once running** - a serial port
  can't be opened by two processes at once. The GUI's own "Ambient
  Temperature" Connect button still exists and still tries to open the
  port directly; if the service already holds it, that attempt just fails
  harmlessly (existing error handling), while the shared-memory path below
  keeps the live display working regardless.
- **Shared memory** (`src/sensor_shared.c/.h`) is how the GUI gets live
  BAY readings without touching the port itself: a named file mapping
  (`Global\ECMControllerSensorShared` - the `Global\` prefix is load-
  bearing, not stylistic, since a service runs in Session 0 and a `Local\`
  name wouldn't be visible to the interactive GUI's own session) the
  service publishes into and the GUI reads, with a heartbeat timestamp so
  the GUI can tell "service crashed/stopped" from "service running but sensor
  disconnected" and fall back to polling the port itself.
- **CSV logging** (`src/sensor_log.c/.h`) is shared code, not duplicated -
  used by the service (the normal case once installed) and by the GUI
  itself (fallback, only when it's the one actually polling - never both
  at once, or two processes would race the weekly file rotation). Fixed
  filenames (`sensor_log.csv`, `sensor_log_state.ini`) resolved next to
  whichever exe is running the code, not derived from that exe's own name -
  both binaries need to agree on the same path regardless of which one
  is currently writing it.
- **The service reads the GUI's configured sensor port from
  `ECMController.ini`** (hardcoded filename in `sensor_service.c` -
  matches `installer.nsi`'s `EXE_NAME`) since that's the only place the
  chosen COM port lives; re-reads it every reconnect attempt (~5s), so
  changing the port in the GUI takes effect without restarting the service.
- **Not independently verified in this sandbox**: the actual SCM-managed
  install/start/stop lifecycle. Wine's own `services.exe` didn't behave
  like documented real-Windows behavior when this was tested
  (`StartServiceCtrlDispatcherA` blocked instead of failing fast when not
  actually SCM-launched) - which is exactly why `--debug` mode exists: it
  bypasses the SCM path entirely and just runs the same loop in a plain
  console, which IS how the core polling/shared-memory/CSV logic got
  verified end-to-end (including a real cross-process shared-memory read
  from a separately-launched GUI). The `--install`/`CreateServiceA`/real
  service-running path itself needs a real Windows machine to confirm.

## Testing in this sandbox (no real Windows available)

- `wine64` binary is at `/usr/lib/wine/wine64`, **not on PATH** - call it by
  full path.
- Fresh prefix: `rm -rf /root/.wine && DISPLAY=:99 /usr/lib/wine/wine64 wineboot --init`
- Wine has no real window manager here, so `SW_SHOWMAXIMIZED` does nothing -
  use `xdotool windowsize <hwnd> <w> <h>` to simulate a resized window.
- PIL/Pillow is often not installed after a reset - use `convert`
  (imagemagick) for cropping screenshots instead of assuming Python has PIL.
- **Run wine with a scrubbed environment** (`env -i HOME=/root PATH=/usr/bin:/bin
  DISPLAY=:99 WINEPREFIX=... /usr/lib/wine/wine64 ...`): in the Claude cloud
  sandbox some inherited variable makes wine abort with `free(): invalid
  pointer` before it even starts (seen 2026-12-19).
- **Test harness (test-only, never shipped) - `tests/`:**
  - `tests/wine_run.sh OUTDIR [present] [send_code] [password] [nopw]` builds
    the app with the documented command plus `tests/fake_transit.c` as
    `OUTDIR/dll/Transit.dll` and starts it under Wine on `:99`. The fake DLL
    has the real exports; `OUTDIR/fake_transit.ini` scripts it live
    (`present=0` = unplug the rack, `send_code=-2` = DLL refuses frames,
    `password=` = what ValidateDllPassword accepts; `nopw` builds it without
    that export) and every token sent lands in `OUTDIR/fake_transit_sent.log`
    - `python3 tests/decode_sent.py OUTDIR/fake_transit_sent.log` turns that
    back into frames (unit/mode/freq/bw/power).
  - `tests/fake_sensor_feed.c` publishes made-up BAY 1-4 temperatures through
    the background service's shared memory (reads `fake_temps.ini` in its
    working dir) - drives AVG TEMP, its status tiers and the kill switch
    with no sensors. Build line is in its header comment.
  - The app window has no title bar under Wine; move/size it with xdotool
    (`windowmove $W 0 0; windowsize $W 1900 1060`) BEFORE clicking at
    screen coordinates. Typing a path with `:` into a file picker can leave
    Shift stuck - `xdotool keyup Shift_L Shift_R` afterwards.
  - The NSIS installer is 32-bit and this wine64 prefix can't run it; check
    it with `7z x ECM_Controller_Setup.exe` and run the unpacked exe instead.

## ECM Management System features (added 2026-12-19, branch claude/ecm-features)

Ported from the company's newer "ECM Management System" app (Python/PyQt,
reverse-engineered) at the user's request - same features sdr_app got in
its PRs #153-#162. One commit per feature:

- **Mode dropdown + Set on every card is back** (removed 2026-09-25 for the
  PRN-only build; the user asked for it back), with ECM's names PRN Mode
  1/2/3 + CW (`proto_mode_label()`; `proto_mode_name()` stays the long
  description). **PRN Mode 2/3 and CW need Transit.dll's password on every
  apply** (`request_mode_password()`, IDD_MODE_PASSWORD) - wrong password
  keeps the prompt open and logs "SECURITY ALERT"; Bulk Set and Load Config
  ask once per batch. Modes are saved in Save Config / the last-state record.
- **FL/UL/DL band buttons** on Units 1,2,3,5,6,7 (FL/T1/T2 on Unit 7 - an
  inference, ECM never says which channel its T1/T2 labels are for). UL/DL
  frames are byte-identical to ECM's DLL table (`SPLIT_BAND_MHZ` in
  channels.c); UL/DL force High and lock the gauge; CW drops back to FL in
  the same frame.
- **TX LINK strip** (last 40 sends, green = SendCommandToSDR >= 0) + ECM's
  -1/-2/-3 wording in the log; `conn_send()` now keeps the result code.
- **Uptime History** (last 5 ON sessions per unit, `History1..5` in the .ini),
  **Save Report** (CSV), **temperature status tiers** under AVG TEMP,
  **alert sounds** (ECM's wavs embedded as WAVE resources, `-lwinmm`) +
  **Sound: On/Off**, **hardware-drop alarm** (modeless box, status-only
  reconnect), **single-instance mutex**, **editable company name** (click the
  wordmark; `[Branding] CompanyName`).
- `channels.c` frames are now built from the *queued* state
  (`channel_effective_mode/band/level()`), fixing a real bug where a level
  change right after a mode change re-sent the old mode.

### What ECM's Transit.dll actually does (decompiled 2026-12-19, Ghidra)

ECM's build (linker date 2026-12-01, 79,872 bytes, exports the 5 core
functions + ValidateDllPassword + 4 temperature ones; no GetDllPassword):
- `AutoConnectSDR`: tries `\\.\COM1`..`COM60` at 115200 8N1, writes the
  7-byte hello `7E 7E BF FF 00 0A 0D`, keeps the port open if the answer
  starts `7E 7E BF FF`. `CheckConnection` re-sends the hello; no answer =
  closes, "DisConnected".
- `CommandTokens` only maps 0-3 (`00`/`0`->`X#0`, `01`->`X#A`, `02`->`X#B`,
  `03`->`X#C`), everything else `??`. It sends nothing.
- `SendCommandToSDR` parses space-separated words (named commands like
  `X#UL1`, `X#1F`, or 2-digit hex) and writes the bytes. Its channel/
  frequency check only runs when a whole frame (`X#B` + address + ...) is
  passed in ONE call - **this app sends one byte per call, so that check
  never applies here** (the app's fixed buttons are what keep it safe).
- `ValidateDllPassword(const char*)` hashes the text (bcrypt) and returns
  1/0 - it does NOT need the rack connected (the old "flat 0 while
  disconnected" guess in transit_dll.h was wrong; it was just a wrong
  password).
- The SetupDi calls (disable/enable a "CH340"/"USB-SERIAL" adapter) run
  only when `StartBackgroundTempPolling` starts - this app never calls it.
- No network, no file/registry access.

### Linux Transit: `linux/libtransit/` (added 2026-12-20)

The user needs sdr_c to run NATIVELY on Linux (not Wine), and the app must
still send everything through Transit (no raw hex from the app). So
`linux/libtransit/transit.c` builds `libtransit.so`: same exports and
answers as ECM's Transit.dll (minus the 4 temperature exports the app never
calls). Serial = termios, tries `/dev/ttyUSB*` then `/dev/ttyACM*`, or the
`TRANSIT_PORTS` list. `make check` there runs every test.

Exact SendCommandToSDR rules (all checked against the real DLL):
- order: not connected/NULL -> -1; safety check -> -3; unknown word -> -2;
  nothing to send -> 0; else bytes written (write fails -> -1).
- words (case-insensitive, split on any whitespace): `X#0`,`X#A`..`X#P` =
  00..10, `X#X` = D0, `X#1F`..`X#10F` = 2-byte MHz, 36 `X#UL1`..`X#DL7M3`
  frames, else `strtoul(w,16)` that parses fully and is < 0x100 (`0x7E`,
  `+7E` ok; `7E,`, `100`, `-1` not).
- safety (-3): the FIRST `X#B` followed by `X#A`..`X#P` picks unit 1..16;
  the LAST `X#nF` word picks a frequency unit; different -> -3. Hex
  addresses (`X#B 01`) and named frames are never checked. Runs before
  the unknown-word check (`ZZ X#B X#A X#2F` -> -3).
- Ground truth lives in `tests/transit_compat/expected/` (recorded with
  `probe.c` under Wine, the DLL's kernel32 serial imports hooked to a fake
  rack - Wine COM ports don't pass bytes through a pty pair).
  `tests/transit_compat/run_compat.sh` diffs libtransit.so against it.
- Password: only a SHA-256 is built in (`make PASSWORD_SHA256=...`); no
  hash = every password refused. ECM's own hidden password/hash is NOT
  copied (user's decision) - the user picks the Linux password.
- Linux port writes `tcdrain` and purge clears input only, because the app
  sends one byte per call and a TX flush could drop queued bytes.

### Linux port of the non-screen code: `linux/` (added 2026-12-20)

`linux/Makefile` builds libtransit.so, `build/libecmcore.a` (the shared
src/*.c core) and `build/ecm-sensor-service`; `make check` runs all Linux
tests. Shared src files include `platform.h` (Windows: just
`<windows.h>`; Linux: `linux/core/win32_shim.h`). Rules:
- **The Windows exes must stay byte-identical** when touching shared code
  for Linux: build both with `-Wl,--no-insert-timestamp` before/after and
  compare sha256 (builds are reproducible). Only `#ifdef _WIN32`/macro-only
  changes keep that true.
- Linux-only files: `linux/core/serial_port_posix.c` (termios, exclusive
  flock, ERROR_ACCESS_DENIED when busy), `sensor_shared_posix.c`
  (shm `/ECMControllerSensorShared`, never unlinked - like Windows a
  restarted service reuses it), `sensor_service_posix.c` (systemd user
  service; no port saved -> waits, never guesses).
- Shim facts: DWORD = unsigned long (64-bit, `%lu` stays right);
  GetTickCount never wraps; HANDLE = fd + 1; wsprintfA caps at 1024 like
  Windows (not format-checked, same as MinGW); LoadLibraryA resolves
  relative paths from the exe folder (`lib/libtransit.so`);
  GetModuleFileNameA honours `$ECM_DATA_DIR`; INI rewrite is tidied
  (`key=value`, no blank lines) exactly like Wine does.
- Linux build uses `-Os` like Windows: GCC 13 at `-O2` reports a false
  array-bounds error in channels.c.
- `linux/core/tests/expected/core_check_windows.txt` is the Windows exe's
  output (run under Wine) for `core_check.c`; the Linux build must print
  the same (lines starting `platform:` excluded).

### Linux app (GTK 3): `linux/app/` (added 2026-12-20)

`build/ECMController`: app_main.c (window, relayout() = main.c's
relayout_for_size(), mouse hit-testing, CSS, tick), app_draw.c (every
owner-draw/WM_PAINT translated to cairo), app_logic.c (main.c's handlers,
same log lines and INI keys). Controls are a table `g_ctl[]` (rect, text,
enabled, visible) drawn by page_draw() on the GtkFixed and clicked via an
event box; only combos + the log (GtkTreeView) are real widgets.
`make gui-check` = Xvfb + xdotool click test checking rack bytes.
- Sandbox "Sans" is Inter, whose contextual alternates turn "->" into an
  arrow: every Pango layout and the log cell renderer set "liga 0, calt 0".
- No window manager under Xvfb: resize with `xdotool windowsize`, close
  with linux/app/tests/xclose.c (WM_DELETE_WINDOW; needs DISPLAY).
- Frames only go out from channels_poll() on the 100 ms tick. Linux close
  drains the queue before exiting. **The Windows build doesn't: its
  "Turn Off and Close" queues the 16 OFFs and destroys the window, so 0 are
  sent (verified under Wine with fake_transit, 2026-12-20) - channels stay
  ON.** Fixed 2026-12-21: `on_app_close_shutdown()` now polls
  channels_poll() until every unit is idle (<=10 s), like Linux; verified
  under Wine (all 16 OUTPUT OFF sent, app exits). No new installer built
  yet (needs the real Transit.dll from the user).

### Known, not fixed (needs the user's call)

- Windows "Turn Off and Close" OFF bug: fixed in code 2026-12-21 (see
  the Linux app section); a new Windows installer still needs building.

- At ~1920px wide the Summary's Highest Temp Today block (560px, clamped
  off the Mode icon) overlaps the AVG TEMP block's right side and cuts its
  number (also in the build before these changes). The AVG TEMP status word
  is left-aligned to stay clear of it.
- The release installer built 2026-12-19 bundles **ECM's** Transit.dll
  (above), not the user's own 2026-09 build - confirm with the user.

## Working efficiently (read this first if tokens/time are tight)

Lessons from where this project actually burned tokens on mistakes/re-work:

- **Tune visuals on the plain dev exe only, in Wine, before touching the
  obfuscated build.** The full pipeline (obfuscate -> reapply the 5 known
  hand-fixes -> protected build -> installer) should run ONCE, after the
  plain build already looks right - not on every color/alpha tweak. Building
  the installer to check a saturation change is a wasted cycle.
- **For heatmap/visual tuning, inject known fake values instead of relying on
  the user's real hardware to see a result.** In
  `sensor_heatmap_subclass_proc()`'s `WM_PAINT`, right after `GetClientRect`,
  temporarily loop `g_sensor.units[i].has_reading = true;
  g_sensor.units[i].temperature_c = <fixed value>;`, rebuild, screenshot via
  Wine+Xvfb (`DISPLAY=:99`, launch the exe, `import -window root out.png`),
  then remove the block before committing - it must never ship. This turns a
  "does it look right now?" round trip into one self-contained check.
- **Crop to the changed region and stack before/after with
  `convert a.png -crop WxH+X+Y crop_a.png` then
  `convert crop_a.png crop_b.png -append compare.png`** instead of sending
  two full screenshots - makes the actual difference visible in one image
  instead of asking the user to spot it across two.
- **Vague visual feedback costs a full extra round trip either direction.**
  A rough magnitude ("about half as strong", "cut it by a third") or a
  pointed location beats "looks off" - fewer guess-and-check cycles.
- **Never chain `pkill ...; next-cmd` or `pkill ... && next-cmd` in one
  call** - pkill exits 1 when nothing matched, which drops `next-cmd`
  silently in this tool's shell semantics (already bit this project's own
  testing more than once - always verify with `md5sum` before trusting a
  "rebuilt" binary). Always run them as separate tool calls.
- **This file is what survives a hard-refresh/new session, not the chat.**
  Before ending a work session, make sure whatever changed and why is
  reflected here (not just committed in code) - a fresh session with zero
  chat history should be able to pick up correctly from this file alone.

## Working with this user

- Terse, direct, technical. Don't over-explain; show the result.
- **Never claim a change happened without actually verifying it visually.**
  A past session shipped a code change (decoupling a UI label's position
  from its marker) whose screenshot looked identical to the prior version,
  because the numbers happened to coincide - that read as dishonest/not
  listening, not just an oversight. Always sanity-check that a screenshot
  actually shows the described change before sending it.
- This repo's established pattern (confirmed across sessions) is: commit +
  push after each shipped fix, without waiting to be asked each time -
  unlike the general default of "never commit unless asked."
- Rebuild + screenshot + get explicit confirmation before considering a
  visual/UI request done. Don't mark something finished on your own
  judgment alone when it was a direct visual request.
- **The user sometimes pastes in a summary from a different Claude session
  working on this same repo, asking whether it's accurate.** Don't take it at
  face value - check it against real `git log`/`git show` output. A past
  instance of this pasted a detailed, specific-sounding claim ("tried
  bundling the VC++ redistributable two ways, both reverted per direct
  request") that turned out to be entirely fabricated - zero matching
  commits anywhere in the repo's history, on any branch. It also mislabeled
  a real commit's content. Confident, detailed prose is not evidence; grep
  the actual history before repeating or acting on a claim about "what was
  already tried."
