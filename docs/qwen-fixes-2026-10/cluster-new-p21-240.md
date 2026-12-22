FALSE-POSITIVE

# new-p21-240: "MidiAlsaRaw destructor may double-close one ALSA handle"

Finding: `src/core/midi/MidiAlsaRaw.cpp:~63` — `m_input` and `m_output` are closed
independently; if ALSA returned the same handle for both directions, the second
`snd_rawmidi_close` would be a use-after-free. Suggested fix: close only when the
pointers differ, or track a single handle. Confidence: low.

Verdict: FALSE-POSITIVE. `snd_rawmidi_open` never returns the same `snd_rawmidi_t*`
for both directions. Every alsa-lib rawmidi plugin allocates a separate handle
struct per direction and shares only the refcounted `private_data`. Closing both
handles is the required, correct behaviour; closing only one would leak the other
handle and the shared device state. No product code changed.

## Evidence (read this session)

Product close path:

- `src/core/midi/MidiAlsaRaw.cpp:97` — `snd_rawmidi_open(m_inputp, m_outputp, ...)`
  requests both directions in one call.
- `src/core/midi/MidiAlsaRaw.cpp:160-173` — `~MidiAlsaRaw()` stops both threads,
  then calls `closeDevice()`.
- `src/core/midi/MidiAlsaRaw.cpp:197-209` — `closeDevice()` closes `m_input`, nulls
  it, then closes `m_output`, nulls it. Each handle is closed at most once here,
  and the nulling makes a repeated call a no-op. The constructor failure paths
  (`:118-142`) call the same `closeDevice()`.
- `include/MidiAlsaRaw.h:148-149` — `m_input`/`m_output` are `snd_rawmidi_t*`
  members; `m_inputp`/`m_outputp` are single-level pointer-to-member wrappers whose
  only purpose is to hand `&m_input`/`&m_output` to `snd_rawmidi_open`. They do not
  alias each other (distinct member addresses).

ALSA-lib contract — separate handle per direction (the three plugin sources listed
in `src/rawmidi/Makefile.am`: `rawmidi.c rawmidi_hw.c rawmidi_symbols.c ump.c`,
plus `rawmidi_virt.c` under `BUILD_SEQ`):

- `src/rawmidi/rawmidi_hw.c`, `snd_rawmidi_hw_open()` (hw plugin, the default
  device): allocates `hw` once, then `calloc`s a fresh `snd_rawmidi_t` for input
  (`rmidi->stream = SND_RAWMIDI_STREAM_INPUT; hw->open++; *inputp = rmidi;`) and a
  second fresh `snd_rawmidi_t` for output (stream OUTPUT, `hw->open++`,
  `*outputp = rmidi`). Both point at the same `snd_rawmidi_hw_t`, whose `open`
  refcount is decremented per close (`snd_rawmidi_hw_close`: `hw->open--; if
  (hw->open) return 0;` … `free(hw)`). The two `snd_rawmidi_close` calls are the
  two refcount decrements; skipping the second would leak the fd and the buffer.
- `src/rawmidi/rawmidi_virt.c`, `snd_rawmidi_virtual_open()`: same shape — one
  `snd_rawmidi_virtual_t`, two separate `calloc`'d `snd_rawmidi_t` handles, one per
  direction, `virt->open++` each; `snd_rawmidi_virtual_close` decrements the count.
- `src/rawmidi/rawmidi.c`, `snd_rawmidi_open_conf()`: dispatches to exactly one
  plugin `open_func(inputp, outputp, …)` above, then sets `open_func` and params on
  `*inputp` and `*outputp` independently. `snd_rawmidi_close()` frees the handle
  struct, its name and the dlobj ref — per-handle resources, so each distinct
  handle must be closed exactly once.
- `src/rawmidi/ump.c`, `snd_ump_open()`: allocates a separate `snd_ump_t` per
  direction and calls `snd_rawmidi_open` once, forwarding the two distinct handles.

`src/core/midi/MidiAlsaRaw.cpp:97` passes two distinct addresses (`&m_input`,
`&m_output`), so there is no caller path in this codebase that makes the two
pointers equal: the only assignment is inside `snd_rawmidi_open` (line 97/100-101
error path nulls both). Searched this session: `snd_rawmidi_open` has one product
caller in `src/` (this file) plus the two vendored JACK copies
(`src/3rdparty/jack2/linux/alsarawmidi/JackALSARawMidiPort.cpp:57`,
`src/3rdparty/jack2/linux/alsa/alsa_rawmidi.c:502`), which open a single direction
per call (`in=0` or `out=0`) and close that one handle once
(`JackALSARawMidiPort.cpp:127,136`; `alsa_rawmidi.c:539`) — consistent with the same
contract. `snd_rawmidi_close` in product code occurs only at
`src/core/midi/MidiAlsaRaw.cpp:201,206` (this `closeDevice()`).

Existing coverage pins the two-distinct-handles contract: the fakes in
`tests/src/core/MidiAlsaRawShutdownTest.cpp:120-139` return two distinct globals
(`&g_input`, `&g_output`), and the slots assert `g_closeCalls == 2` after a normal
close (`:280`), after a duplicate stop (`:303`) and after a partial-startup failure
(`:329,335`, where the constructor itself already closed both), and
`g_closeCalls == 0` after a failed open (`:353`); `noteUse()` (`:90-93`) counts any
call on a closed handle, asserted 0 throughout. `g_callsOnClosedHandle == 0` also
covers the "second close touches freed memory" shape: with a shared handle, the
second close would dereference the closed fake and be counted.

## Why no regression test was added

A not-real verdict needs no product change, and there is nothing to revert: the
behaviour is already correct and already pinned by `MidiAlsaRawShutdownTest`
(see above). A new test forcing `m_input == m_output` through the fake would test a
state `snd_rawmidi_open` cannot produce, and would fail (close count 1 ≠ 2)
depending on which handle the fake happened to return — it would be a
wrong-under-contract test. Per the brief, a test that passes without a fix is a
wrong test; here the correct outcome is the code-reference in the proof manifest,
not a new test.

## Commands run (EXIT codes copied from this session's logs)

- `cmake --build build --target MidiAlsaRawShutdownTest -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-240.r1/logs/build-1.log 2>&1; echo EXIT=$?`
  gave **EXIT=0**.
- `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-240.r1/logs/test-1.log 2>&1; echo EXIT=$?`
  gave **EXIT=0** — `Test #800: MidiAlsaRawShutdownTest ... Passed 1.56 sec`,
  `100% tests passed out of 1`.
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-240 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-240.r1/logs/gates-1.log 2>&1; echo EXIT=$?`
  gave **EXIT=0**, `RESULT: PASS` (all 8 rows PASS; this run had 0 changed files,
  before this report was added). The gate is re-run after the report exists; see
  `submit_check` below.
- No other build or test was run: no product code or test file changed.

## Self-check

`submit_check.py` is run after this report is written and committed; its result is
recorded in the commit/PR. Items:

1. **Regression test fails without / passes with the fix.** Not applicable: the
   verdict is FALSE-POSITIVE, there is no product change and nothing to revert.
   The existing `MidiAlsaRawShutdownTest` (built and run above, EXIT=0) already
   asserts two distinct handles closed exactly once per client (see Evidence).
2. **Deterministic.** No new test, no sleeps or races added. The existing test
   fakes are hermetic pipes (no ALSA hardware).
3. **Fix at the cause / callers and siblings.** No fix. Every caller of
   `snd_rawmidi_open` in `src/` was checked: `MidiAlsaRaw.cpp:97` (both directions,
   the only dual-direction caller) and the two vendored JACK copies (single
   direction each). Every `snd_rawmidi_close` in `src/` is in this file's
   `closeDevice()` plus the two JACK single-handle closes. All are consistent
   with "one handle per direction, close each once".
4. **No collateral damage.** No product code, project or save-data path changed;
   the only added file is this report under `docs/`.
5. **FALSE-POSITIVE evidence.** `src/core/midi/MidiAlsaRaw.cpp:197-209` (close each
   handle once, null after close), `src/core/midi/MidiAlsaRaw.cpp:97` (distinct
   `&m_input`/`&m_output`), and the alsa-lib plugin sources named above
   (`snd_rawmidi_hw_open`, `snd_rawmidi_virtual_open`, `snd_ump_open` — a fresh
   `snd_rawmidi_t` per direction over refcounted shared `private_data`), fetched
   this session from `https://raw.githubusercontent.com/alsa-project/alsa-lib/master/src/rawmidi/rawmidi_hw.c`,
   `.../rawmidi_virt.c`, `.../rawmidi.c`, `.../ump.c` and `.../Makefile.am`.
6. **Audio thread / undo / commands.** Nothing changed on any audio path; no
   command added; `src/gui`, `src/core/Song*`, `*Record*`, `*Undo*`, `*Transport*`,
   `Take*`, `AudioEngine*` untouched.
7. **Registration.** No new product or test file, so no entry in
   `tests/fork-sources.txt` or `tests/upstream-modifications.txt` is needed; the
   gate ran PASS with 0 changed files before this report (see Commands).

## Other findings

None. (The `snd_rawmidi_open` error path at `src/core/midi/MidiAlsaRaw.cpp:100-101`
nulls both members; if a future alsa-lib version could leave one handle set on
error, that would be a separate finding — the current `rawmidi_hw_open`/
`snd_rawmidi_virtual_open` error paths free-or-null both outputs, and the product
code already discards both pointers on error, matching that contract.)
