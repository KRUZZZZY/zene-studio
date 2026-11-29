FIXED

# cluster new-p12-135: CoreMIDI name lookup can pass null to `%s`

## Decision and evidence

REAL, and fixed at the cause in `MidiApple::getFullName()`.

- `src/core/midi/MidiApple.cpp:410-422` is the `getName()` the finding talks about. It returns
  `nullptr` when CoreMIDI cannot produce the name property (`:414-415`,
  `if (noErr != MIDIObjectGetStringProperty(object, kMIDIPropertyName, &name)) return nullptr;`).
  A removed endpoint or device is exactly that case.
- At the branch tip before this cluster (`34b5e30a24`, clean tree at the start of this session),
  `getFullName()` kept those pointers (`:636-637`) and then
  - `:638` `qDebug("device name='%s' endpoint name='%s'",deviceName,endPointName);`
  - `:642` `std::snprintf(fullName, deviceNameLen + endPointNameLen + 2, "%s:%s", deviceName,endPointName);`
  while `:639-641` sized that same buffer as `deviceName == nullptr ? 0 : strlen(deviceName)`. The null
  was acknowledged for the size and then handed to `%s`: undefined behaviour, and the buffer is too
  small for whatever the C library prints for a null (`"(null)"` on glibc), so the text is truncated too.
- Runtime proof of the two halves, from the pre-fix run of the new test (`test-1-red.log`):
  `Actual (formattedName(midiAppleFullName(unnameableName(), "Port A"))) : "(null):"`
  against `":Port A"`, and `Actual ... : "("` against `":"` for both halves removed.
- Compile-time proof of the same defect: instantiated with a literal null, GCC refuses the pre-fix
  expression it inlines (`build-1-red.log`):
  `../../include/MidiAppleFullName.h:48:72: error: '%s' directive argument is null [-Werror=format-truncation=]`.

## The fix

Two commits, so the proof below can revert the product change without reverting the seam.

1. `30240d33b` moves the inline expression out of the Apple-only translation unit into
   `include/MidiAppleFullName.h` **verbatim** (still buggy, no behaviour change), and
   `MidiApple::getFullName()` calls it. `MidiApple.cpp` is compiled only under `LMMS_BUILD_APPLE`, so
   nothing in the portable suite could reach the expression before this.
2. This commit fixes the cause in `include/MidiAppleFullName.h:50-62`: a null half is replaced by an
   empty string before formatting (`:52-53`), the buffer is sized from those substituted strings
   (`:54`), and a failed allocation returns null instead of formatting into null (`:55-59`). The only
   caller-side sibling, the `qDebug` in the same function, substitutes the same empty string
   (`src/core/midi/MidiApple.cpp:640-642`). The malloc ownership and the `std::free()` release added by
   new-p9-262 are unchanged: `getFullName()` still returns the same malloc-owned `char *`, and both
   notification branches keep their `std::unique_ptr<char, decltype(&std::free)>`.

Callers checked: `MidiApple.cpp:403` (`midiInClose`), `:574` and `:596` (the two notification
branches). All three take the formatted name; none of them passes a name pointer to a format string.
No saved data, port key, subscription or command is touched, so nothing outside this bug changes.

## Test matrix

`tests/src/core/MidiReconnectTest.cpp` (the existing portable MIDI suite, which already held the
Apple callback's source contract at `:586-601`). The seam is the new platform-neutral
`midiAppleFullName()`, and the test calls the same expression the Apple client calls.

| path | test slot | expectation |
| --- | --- | --- |
| normal | `midiAppleFullNameJoinsBothParts` (`:605`) | `"Zene Probe:Port A"`, arguments not taken over |
| removed endpoint (getName null) | `midiAppleFullNameSurvivesARemovedEndpoint` (`:617`) | `"Zene Probe:"` |
| removed device (getName null) | `midiAppleFullNameSurvivesARemovedDevice` (`:623`) | `":Port A"` |
| both removed | `midiAppleFullNameSurvivesBothEndsBeingGone` (`:630`) | `":"` |
| empty vs missing | `midiAppleFullNameTreatsAnEmptyNameLikeAMissingOne` (`:636`) | `":"`, `"Zene Probe:"`, `":Port A"` |
| sizing / long names | `midiAppleFullNameDoesNotTruncateLongNames` (`:645`) | 4000 + 3000 bytes arrive whole |
| UTF-8 bytes from CFString | `midiAppleFullNameCopiesUtf8Bytes` (`:655`) | byte-exact |
| wiring | `midiAppleFormatsItsNameThroughTheHelper` (`:665`) | `MidiApple.cpp` calls `midiAppleFullName(deviceName, endPointName)` and no longer contains `"%s:%s"` |

The null travels through `unnameableName()` (`:227-231`), an atomic load, so it is a runtime null
rather than a literal the compiler folds into the inline formatter — with a literal, the pre-fix
source does not compile at all (see `build-1-red.log` above), and a test that cannot be built cannot
show a red run.

Exhaustion: the only failure mode left is a failed `malloc`, and this file has no allocation-failure
seam (the codebase's `MallocWatch` covers render paths, not this debug-name path); the new null return
is documented in the header but is not exercised. Audio thread: `getFullName()` runs on CoreMIDI's
notification run-loop thread and from `midiInClose` on the control path; it is not part of any
per-period render path, and no new allocation, free, lock, wait or log was added there by this change
(the one `qDebug` in the function already existed). Platform: the header is plain C++ (`<cstdio>`,
`<cstdlib>`, `<cstring>`), and `MidiApple.cpp` stays inside `#ifdef LMMS_BUILD_APPLE`; the hosted
macOS build is the first to compile that translation unit.

## Commands and exit codes

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-135.r1/logs/`. Build commands ran
from the worktree root, `ctest` from `build/tests`.

| step | exact command | exit | log |
| --- | --- | ---: | --- |
| RED build (pre-fix, literal null) | `cmake --build build --target MidiReconnectTest -j4` | 2 | `build-1-red.log` |
| RED build (pre-fix, null through the seam) | `cmake --build build --target MidiReconnectTest -j4` | 0 | `build-2-red.log` |
| RED test (pre-fix) | `ctest -R '^MidiReconnectTest$' --output-on-failure` | 8 | `test-1-red.log` |
| GREEN build | `cmake --build build --target zene MidiReconnectTest -j4` | 0 | `build-3-green.log` |
| GREEN test | `ctest -R '^MidiReconnectTest$' --output-on-failure` | 0 | `test-2-green.log` |
| new slots registered | `./MidiReconnectTest -functions` | 0 | `test-4-functions.log` |
| patch out + revert | `git diff -- include/MidiAppleFullName.h src/core/midi/MidiApple.cpp > .../fix.patch && git apply -R .../fix.patch` | 0 | `fix.patch` |
| RED build (reverted) | `cmake --build build --target MidiReconnectTest -j4` | 0 | `build-4-reverted.log` |
| RED test (reverted) | `ctest -R '^MidiReconnectTest$' --output-on-failure` | 8 | `test-5-reverted-red.log` |
| patch back | `git apply .../fix.patch` | 0 | `fix.patch` |
| GREEN build (restored) | `cmake --build build --target zene MidiReconnectTest -j4` | 0 | `build-5-restored.log` |
| GREEN test (restored) | `ctest -R '^MidiReconnectTest$' --output-on-failure` | 0 | `test-6-restored-green.log` |
| MIDI family, binaries missing | `ctest -R 'Midi' --output-on-failure` | 8 | `test-7-midi-family.log` (44 `Not Run`: never built here) |
| build the family targets | `bash .../logs/build-family.sh` | 0 | `build-6-family.log` |
| MIDI family, all built | `ctest -R 'Midi' --output-on-failure` | 0 | `test-8-midi-family.log` (51/51 passed) |
| gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 | `gates-1.log` |
| gates after the commit | same command | 0 | `gates-2.log` (8 PASS, RESULT: PASS) |
| completion check | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p12-135` | 0 | `check-1.log` (RESULT: PASS - submit, no FAIL) |

`test-1-red.log` ends `Totals: 21 passed, 2 failed, 0 skipped` and `EXIT=8`;
`test-5-reverted-red.log` fails the same two slots; `test-2-green.log` and
`test-6-restored-green.log` report `100% tests passed out of 1` and `EXIT=0`. The family run
`test-8-midi-family.log` reports `100% tests passed out of 51` with two pre-existing skips
(`ControlMidiTakeRecord`, `ControlMidiReconnect`, driver tests that need a device).

## Registration

- `include/MidiAppleFullName.h` is fork-NEW: `tests/fork-sources.txt` (entry plus a dated header note)
  and `tests/all-sources.txt` (sorted, after `include/MidiApple.h`). The recipes derive it from
  `include/`, so no pathspec change was needed.
- `src/core/midi/MidiApple.cpp` is inherited: a new `tests/upstream-modifications.txt` line names the
  change and why it is a divergence.
- No command, undo or audio-path code is touched; `git status` is clean after the commit.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with it.** Reverted
   (`git apply -R fix.patch`, exit 0): build 0 (`build-4-reverted.log`), test **exit 8**
   (`test-5-reverted-red.log`, 2 failed). Restored (`git apply fix.patch`, exit 0): build 0
   (`build-5-restored.log`), test **exit 0** (`test-6-restored-green.log`). The same red/green pair was
   measured before the fix was written (`test-1-red.log` exit 8, `test-2-green.log` exit 0).
2. **Determinism.** Literal expected strings, injected names, one atomic-load seam; no clock, no
   sleep, no thread, no randomness, no ordering between test slots. The atomic exists only to keep the
   null a runtime value (see the test matrix).
3. **At the cause and complete.** `getName()` (`MidiApple.cpp:410-422`) is the only producer of these
   names; the formatting happened in `getFullName()` and now happens in `midiAppleFullName()`, which
   substitutes both halves before `%s`. The same function's `qDebug` substituted the same empty strings.
   The three callers (`:403`, `:574`, `:596`) all consume the formatted buffer and were checked; the
   memory ownership path (`malloc` at the helper, `std::free` in the notification branches) is
   unchanged.
4. **No collateral damage.** No saved-data, project-load, port-name or subscription code is touched;
   the port key for a named device is the same string it was (`"device:endpoint"`), and only the name
   of an *unnamed* endpoint/device changes, from undefined behaviour to `"device:"`/`":endpoint"`. No
   limit or refusal was added, so no other caller can be rejected. The family run above shows the other
   51 MIDI tests unchanged.
5. **ALREADY-FIXED / FALSE-POSITIVE:** not claimed; the defect was present at the branch tip and the
   reversed patch reproduces it, so no contract citation is needed here.

## Other findings

Not fixed here (outside the reported site, and `MidiApple.cpp` is Apple-only in this build):

- `src/core/midi/MidiApple.cpp:416-419`: `getName()` allocates `CFStringGetLength(name)+1` bytes but
  asks `CFStringGetCString(..., kCFStringEncodingUTF8-like, 0)` to write UTF-8 into it. A non-ASCII
  name can need up to four bytes per character, so this is a potential heap overflow on the name path.
- `src/core/midi/MidiApple.cpp:453`, `:467`, `:475-477`, `:489-491` (and `:452`): `openDevices()` passes
  `getName()` results straight into `qDebug("%s")` and `QString::fromUtf8((char*)name)`. The same
  null-name condition is undefined behaviour there.
- `src/core/midi/MidiApple.cpp:403`: `midiInClose()` calls `getFullName()` and never frees the
  malloc-owned buffer — a leak per closed endpoint.
