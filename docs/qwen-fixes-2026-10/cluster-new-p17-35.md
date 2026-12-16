FALSE-POSITIVE

# cluster new-p17-35 — BUG 19: "The audio device list omits backends not in its hard-coded candidate table"

Finding: `src/core/ControlCommandsSettings.cpp:112`; "`audio.device_list` tests only the names in this fixed list, so any
backend supported by a build but absent from the table cannot be listed or selected through `audio.device_set`"; when: "a
build with a native backend such as CoreAudio or a Windows backend that `AudioEngine` recognizes but this table omits".

Verdict: **FALSE-POSITIVE**. The table at `src/core/ControlCommandsSettings.cpp:112` is not a shortlist: it names all
nine audio backends this tree can ever contain, unconditionally, on every build, and the engine recognises exactly the same
nine. The listing is `candidates ∩ engine` (`:259-261`) with `candidates ⊇ engine`, so no name the engine accepts can be
missing — measured on the shipped binary, 8 of 8 recognised backends are listed and the ninth (`soundio`) is not compiled
into this build. The second half of the claim is also false independently: `audio.device_set` validates against
`AudioEngine::isAudioDevNameValid` (`:347`), never against this table. The duplication is a real *maintenance* hazard (a
fourth place to edit when a backend is added) but not a defect in the product as it stands; a follow-up is proposed at the
end rather than folded into this unit.

## Evidence 1 — the table is a superset of everything the engine recognises

`audioDeviceCandidates()` returns all nine names with no `#ifdef` (`src/core/ControlCommandsSettings.cpp:112-125`), and
`AudioEngine::isAudioDevNameValid` (`src/core/AudioEngine.cpp:2033-2102`) accepts exactly those nine `name()` strings and
nothing else. Each candidate literal is character-for-character the backend's own `name()`:

| candidate (`ControlCommandsSettings.cpp:115-123`) | `name()` definition | literal |
| --- | --- | --- |
| `Dummy (no sound output)` | `include/AudioDummy.h:65` | `Dummy (no sound output)` |
| `SDL (Simple DirectMedia Layer)` | `include/AudioSdl.h:50-51` | `SDL (Simple DirectMedia Layer)` |
| `ALSA (Advanced Linux Sound Architecture)` | `include/AudioAlsa.h:88-89` | `ALSA (Advanced Linux Sound Architecture)` |
| `PulseAudio` | `include/AudioPulseAudio.h:58` | `PulseAudio` |
| `OSS (Open Sound System)` | `include/AudioOss.h:58` | `OSS (Open Sound System)` |
| `sndio` | `include/AudioSndio.h:59` | `sndio` |
| `JACK (JACK Audio Connection Kit)` | `include/AudioJack.h:88` | `JACK (JACK Audio Connection Kit)` |
| `PortAudio` | `include/AudioPortAudio.h:79` | `PortAudio` |
| `soundio` | `include/AudioSoundIo.h:69` | `soundio` |

The listing loop then filters through the engine's table:

```cpp
// src/core/ControlCommandsSettings.cpp:259-261
for (const QString& candidate : audioDeviceCandidates())
{
    if (!AudioEngine::isAudioDevNameValid(candidate)) { continue; }
```

so `devices = candidates ∩ recognised = recognised`: the filter can only ever *remove* names the build lacks, never hide a
name the build has. A backend absent from the table would have to be a tenth `name()` string, and there is none.

## Evidence 2 — no backend outside those nine exists in this tree, on any platform

- `AudioEngine::tryAudioDevices()` (`src/core/AudioEngine.cpp:2156-2312`) constructs exactly those nine, each behind the
  same `LMMS_HAVE_*` guard as `isAudioDevNameValid`; the extension point is the comment at `:2283`
  (`// add more device-classes here...`), and a new class there would also have to be added to `isAudioDevNameValid`
  before the engine could recognise it.
- Every `AudioDevice` subclass in the tree is one of those nine: `AudioAlsa`, `AudioDummy`, `AudioJack`, `AudioOss`,
  `AudioPortAudio`, `AudioPulseAudio`, `AudioSdl`, `AudioSndio`, `AudioSoundIo` (`include/Audio*.h`). The only other two,
  `AudioFileDevice` and `AudioSampleRecorder`, are file recorders the engine never opens as its device. There is **no**
  CoreAudio, WASAPI or other native-Windows `AudioDevice` subclass: this tree reaches macOS and Windows through SDL and
  PortAudio, and both are in the table. `docs/050-features/Q050-330.md:1` records the same fact from the queue's side —
  "Status: **BLOCKED** (no code on this branch ...)" — and its `:17` places a native `AudioWasapi` device in the future
  tense ("Build PortAudio with WASAPI in the `msvc-x64` job (or add a native `AudioWasapi` device)").
- `m_audioDevName` (what `audio.device_list` reports as `current`) is only ever assigned one of the nine `name()` values:
  `src/core/AudioEngine.cpp:804` (render-only → Dummy), `:2178, :2192, :2206, :2220, :2233, :2247, :2261, :2275, :2310`.
  So `current` is always a listed name too.

## Evidence 3 — selection is not gated by this table at all

```cpp
// src/core/ControlCommandsSettings.cpp:347
if (!AudioEngine::isAudioDevNameValid(device))
{
    return ControlResult::failure(ControlErrorKind::NotFound, ...);
}
```

`audio.device_set` asks the engine's table, not `audioDeviceCandidates()`. Even in the hypothetical where the table were
short, `device_set` would still accept the backend — "cannot be listed **or selected**" is wrong on the selection half on
its own.

## Evidence 4 — measured on the shipped binary (`build/zene`)

`probe-1.log` starts the built binary headless and asks the product, for every name the engine's table can accept plus the
finding's hypothetical native ones, whether it is listed and whether `audio.device_set` accepts it:

```
audio.device_list devices = ['Dummy (no sound output)', 'SDL (Simple DirectMedia Layer)',
 'ALSA (Advanced Linux Sound Architecture)', 'PulseAudio', 'OSS (Open Sound System)', 'sndio',
 'JACK (JACK Audio Connection Kit)', 'PortAudio']
audio.device_set 'Dummy (no sound output)'                  -> ok=True
audio.device_set 'SDL (Simple DirectMedia Layer)'           -> ok=True
audio.device_set 'ALSA (Advanced Linux Sound Architecture)' -> ok=True
audio.device_set 'PulseAudio'                               -> ok=True
audio.device_set 'OSS (Open Sound System)'                  -> ok=True
audio.device_set 'sndio'                                    -> ok=True
audio.device_set 'JACK (JACK Audio Connection Kit)'         -> ok=True
audio.device_set 'PortAudio'                                -> ok=True
audio.device_set 'soundio'                                  -> ok=False (not_found)
audio.device_set 'CoreAudio'                                -> ok=False (not_found)
audio.device_set 'WASAPI'                                   -> ok=False (not_found)
audio.device_set 'ALSA'                                     -> ok=False (not_found)
```

Every name the engine accepts is listed; the two hypothetical native backends are refused by the engine *and* absent from
the list, i.e. the engine does not know them — the list is not hiding them. `soundio` is the honest omitted case: this
build has no `LMMS_HAVE_SOUNDIO` (`build/lmmsconfig.h` defines ALSA, JACK, OSS, PORTAUDIO, PULSEAUDIO, SDL, SNDIO — not
SOUNDIO), the engine refuses the name, and the filter correctly drops it.

## The one true part, and why it is not this defect

The candidate table duplicates a *build-time* table, so adding a tenth backend means four edits (`isAudioDevNameValid`,
`tryAudioDevices`, the setup widgets, and this list). Miss this one and the new backend would be listed nowhere while
staying selectable through `audio.device_set`. That is a maintenance hazard in the current tree — a code smell with no
present, observable wrong behaviour, and no way to write a regression test that fails today, which is why it is not fixed
here (see `## Prevent recurrence`).

## Commands run this session, with exit codes

| # | command | EXIT | log |
| --- | --- | --- | --- |
| 1 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1-baseline.log 2>&1; echo EXIT=$?` | `EXIT=0` (RESULT: PASS, 0 changed files) | `logs/gates-1-baseline.log` |
| 2 | `python3 logs/probe_device_list.py build/zene tests > logs/probe-1.log 2>&1; echo EXIT=$?` (cwd = worktree) | `EXIT=0` ("no name the engine accepts is missing from audio.device_list") | `logs/probe-1.log` |
| 3 | `cd build/tests && ctest -R '^ControlAudioTestTone$' --output-on-failure > logs/test-1-control-audio-test-tone.log 2>&1; echo EXIT=$?` | `EXIT=0` (1/1 passed, 9.44 s) | `logs/test-1-control-audio-test-tone.log` |
| 4 | `python3 .../feature_check.py <worktree> > logs/gates-3-final.log 2>&1; echo EXIT=$?` (after the report was committed) | `EXIT=0` (RESULT: PASS, 1 changed file: this report) | `logs/gates-3-final.log` |
| 5 | `python3 .../submit_check.py <worktree> new-p17-35 > logs/submit-1.log 2>&1; echo EXIT=$?` (before the report was committed) | `EXIT=1` — `FAIL commits on the branch - nothing committed since the base`, `FAIL working tree clean - ?? docs/qwen-fixes-2026-10/cluster-new-p17-35.md`; the other three items PASS | `logs/submit-1.log` |
| 6 | `python3 .../submit_check.py <worktree> new-p17-35 > logs/submit-2.log 2>&1; echo EXIT=$?` (after it) | `EXIT=0` (`RESULT: PASS - submit`, 5/5 PASS) | `logs/submit-2.log` |
| 7 | `python3 .../feature_check.py <worktree> > logs/gates-4-final.log 2>&1; echo EXIT=$?` (final: the committed tree) | `EXIT=0` (`RESULT: PASS`) | `logs/gates-4-final.log` |
| 8 | `python3 .../submit_check.py <worktree> new-p17-35 > logs/submit-3.log 2>&1; echo EXIT=$?` (final) | `EXIT=0` (`RESULT: PASS - submit`) | `logs/submit-3.log` |

`<worktree>` = `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p17-35`, `logs/` =
`/home/kruzzzzy/.config/kads/zene/state/runs/new-p17-35.r1/logs/`.

No product file, test or gate was changed, so there is no reverse-apply step (procedure 4b) for this unit: the finding has
no fix, because it describes no wrong behaviour.

## Self-check

Answers to every ASK item `submit_check.py` prints for this unit, each with the evidence:

1. **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** — Not applicable:
   verdict FALSE-POSITIVE, no product change, so there is no revert pair. The claim rests on code (`Evidence 1-3`) and on
   the runtime probe (`probe-1.log`, `EXIT=0`) read against the shipped binary.
2. **"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses)."** — The
   probe is deterministic in what it asserts: each name is offered to `audio.device_set` and the reply is read back; the
   only waits are the harness's bounded readiness poll, which gates *when* the instance answers, not *what* it answers. No
   assertion depends on timing. `ControlAudioTestTone` is the existing repository test for the same command family and is
   hermetic (dummy backend, temp `HOME`, no environment override).
3. **"The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
   consistent."** — Nothing changed, so nothing can be left inconsistent. For completeness of the *claim* I walked every
   consumer and producer of the audio-device name: `audioDevicesJson` (`:259-261`), `audio.device_set` (`:347`),
   `isAudioDevNameValid` (`AudioEngine.cpp:2033-2102`), `tryAudioDevices` (`:2156-2312`), `m_audioDevName`'s ten assignment
   sites, and the GUI's own backend map (`src/gui/modals/SetupDialog.cpp:559-585`). All agree on the same nine names. The
   closest sibling command, `midi.device_list` (`ControlCommandsSettings.cpp:404-447`), does not share the pattern: it
   reports the live MIDI client's ports, and the config file's client name when no engine exists, not a build-time table.
4. **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does not hit
   other callers that legitimately exceed it."** — No code changed, so no project, save or config path changes; the only
   artefact added is this report. `ControlAudioTestTone` (which drives `audio.device_list`/`audio.device_set` against a real
   instance) passed unchanged: `EXIT=0`, 1/1, 9.44 s.
5. **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows it."** —
   `src/core/ControlCommandsSettings.cpp:112-125` (nine unconditional names) against `src/core/AudioEngine.cpp:2033-2102`
   (the same nine, nothing else) and `:2156-2312` (the same nine constructed); the filter at
   `src/core/ControlCommandsSettings.cpp:261` makes the listed set the engine's set; the selection path at `:347` never
   consults the table; the runtime probe in `probe-1.log` shows the two sets equal on the built binary.

## Prevent recurrence

Proposal, deliberately **not** implemented here (it changes no observable behaviour, so it cannot carry the failing test
this unit's definition of done requires — it needs its own unit):

- One source of truth for the build's backends, e.g. `AudioEngine::audioDevNames()` returning the `#ifdef`-guarded list,
  with `isAudioDevNameValid` implemented as membership in it, `audioDevicesJson()` iterating it directly (dropping the
  filter, which then becomes redundant), and `SetupDialog`'s map built from it.
- Or, cheaper and narrower, a static check: every `QT_TRANSLATE_NOOP("AudioDeviceSetupWidget", …)` literal under
  `include/Audio*.h` must appear in `audioDeviceCandidates()` — a `tests/*.py` gate like the existing source-list checks,
  which fails the day a backend is added in one place only.

## Other findings

- `src/gui/modals/SetupDialog.cpp:559-585`: the Settings > Audio interface combo offers JACK, ALSA, PulseAudio, PortAudio,
  SDL and Dummy only. `OSS`, `sndio` and `soundio` are compiled in on some builds and recognised by the engine, so on this
  build a user cannot pick `OSS`/`sndio`/`soundio` from the GUI even though `audioengine/audiodev` and `audio.device_set`
  both accept them. Different surface from this finding, not touched, and it may be intentional upstream behaviour; worth
  a look by whoever owns the settings dialog.
- I found no other command in this surface carrying its own copy of a build-time backend table: `midi.device_list` reads
  the live MIDI client (`src/core/ControlCommandsSettings.cpp:404-447`), `settings.get`/`settings.set` and
  `audio.device_set` read or write the config. That is what I checked, not an audit of all 400-odd command ids.
