ALREADY-FIXED

# cluster new-p14-164 - ALSA poll-descriptor errors become invalid array sizes

Finding (Luna patrol, BUG 7): `snd_rawmidi_poll_descriptors_count()` can return a negative
error, but its result is used directly as the `new pollfd[]` bound in
`src/core/midi/MidiAlsaRaw.cpp` (historical line ~66), so a failing query becomes an invalid
allocation size during backend construction.

## Verdict

ALREADY-FIXED on `bugs/qwen-new-p14-164` (base `050/m0-train-54`, this branch's merge-base
`23cd3568d9a36b46186ada831ed4f536e29749f2`). The negative return never reaches the allocation.
No product change was made or needed; the only commit is this report.

## Evidence from the code

- `src/core/midi/MidiAlsaRaw.cpp:118` - `const int count = snd_rawmidi_poll_descriptors_count( m_input );`
- `src/core/midi/MidiAlsaRaw.cpp:119` - `if (count <= 0 || ::pipe(m_wakePipe) != 0)` -> sets both
  wake-pipe ends to -1, prints `cannot watch MIDI-device: no poll descriptors or wake pipe`,
  calls `closeDevice()` and returns. A negative ALSA error (and a zero count) is therefore a
  backend initialisation failure, which is exactly the handling the finding asks for.
- `src/core/midi/MidiAlsaRaw.cpp:132-133` - `m_npfds = count;` / `m_pfds = new pollfd[m_npfds + 1];`
  is only reachable with `count >= 1`.
- `src/core/midi/MidiAlsaRaw.cpp:134` - the retrieval is checked too:
  `if (snd_rawmidi_poll_descriptors( m_input, m_pfds, m_npfds ) != m_npfds)` closes the device and
  releases the array, so a failed retrieval is a failure as well, not a half-initialised backend.

The guard is not new to this job:

```
$ git blame -L 116,119 -- src/core/midi/MidiAlsaRaw.cpp
ceb84d11ac (Zachariah Markusson 2026-10-27 118) const int count = snd_rawmidi_poll_descriptors_count( m_input );
ceb84d11ac (Zachariah Markusson 2026-10-27 119) if (count <= 0 || ::pipe(m_wakePipe) != 0)
$ git log -S 'count <= 0' --oneline -- src/core/midi/MidiAlsaRaw.cpp
ceb84d11ac feat(midi): wake and join the ALSA raw-MIDI worker instead of terminating it (Q050-488)
$ git merge-base --is-ancestor ceb84d11ac HEAD; echo ANCESTOR_EXIT=$?
ANCESTOR_EXIT=0
```

The commit's parent has the defect verbatim (read from
`git show ceb84d11ac^:src/core/midi/MidiAlsaRaw.cpp`, saved at
`.../new-p14-164.r1/tmp/pre-ceb-MidiAlsaRaw.cpp:53-56`):

```
m_npfds = snd_rawmidi_poll_descriptors_count( m_input );
m_pfds = new pollfd[m_npfds];
snd_rawmidi_poll_descriptors( m_input, m_pfds, m_npfds );
```

So the finding described a real defect, and it was fixed on the train before this branch was cut.

## Existing regression test for this exact row

`tests/src/core/MidiAlsaRawShutdownTest.cpp` (registered at `tests/fork-sources.txt:2432`) already
covers the negative count through a fake ALSA layer that replaces the rawmidi entry points:

- `:316` - `QTest::newRow("negative count") << -EIO << 1;` in
  `partialStartupFailureReleasesOnce_data()`.
- `partialStartupFailureReleasesOnce()` asserts that construction completes, both handles are closed
  once, no worker runs (`QVERIFY(!client.isRunning())`), output offered afterwards never reaches ALSA
  (`g_writeCalls == 0`), and the destructor closes nothing twice and touches no closed handle.

## Proof that the test catches this defect (procedure 4b, applied in reverse)

The product diff for this job is empty, so the "product change" is the defect hypothesis: removing
only the guard from `:119` re-creates the pre-`ceb84d11ac` behaviour. Patch:
`.../logs/guard-removal.patch`.

| step | command | EXIT | log |
|---|---|---|---|
| build, as shipped | `cmake --build build --target MidiAlsaRawShutdownTest -j4` | 0 | `build-1.log` |
| run, as shipped (GREEN) | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure` | 0 | `test-1.log` |
| remove the guard | `git diff -- src/core/midi/MidiAlsaRaw.cpp > logs/guard-removal.patch` | 0 | `guard-removal.patch` |
| build without the guard | `cmake --build build --target MidiAlsaRawShutdownTest -j4` | 0 | `build-2.log` |
| run without the guard (RED) | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure` | 8 | `test-2.log` |
| restore the guard | `git apply -R logs/guard-removal.patch` | 0 | - |
| build restored | `cmake --build build --target MidiAlsaRawShutdownTest -j4` | 0 | `build-3.log` |
| run restored (GREEN) | `cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure` | 0 | `test-3.log` |

The RED run is the finding's failure mode, on the finding's own row:

```
PASS   : MidiAlsaRawShutdownTest::partialStartupFailureReleasesOnce(no descriptors)
FAIL!  : MidiAlsaRawShutdownTest::partialStartupFailureReleasesOnce() Caught unhandled exception
terminate called after throwing an instance of 'std::bad_array_new_length'
  what():  std::bad_array_new_length
1/1 Test #733: MidiAlsaRawShutdownTest ..........Subprocess aborted***Exception:   0.82 sec
0% tests passed, 1 tests failed out of 1
```

`git status --porcelain` was empty after the reverse-apply (checked in the same command, output
`STATUS_END` with nothing before it), and the final tree is clean.

## Test matrix

| path | how it is covered | result |
|---|---|---|
| normal path | descriptor count 1, real worker start, input dispatch, shutdown: the rest of `MidiAlsaRawShutdownTest` | PASS (test-3/test-5) |
| failure: negative count | `partialStartupFailureReleasesOnce` row `negative count` (-EIO) | PASS, and RED without the guard |
| failure: zero descriptors | same test, row `no descriptors` (0) | PASS |
| failure: retrieval fails | same test, row `retrieval fails` (count 1, retrieval -EIO) | PASS |
| exhaustion | not applicable: the count is an ALSA return value, there is no loop or buffer to exhaust; the retrieval failure row covers the partial-fill case | - |
| reconfiguration | the file has a single `snd_rawmidi_open` in the constructor and no reopen path; a new device means a new client (`failedOpenStartsNothingAndDropsOutput` covers the open failure) | PASS |
| audio thread | no change; the constructor runs on the engine/UI thread, and the diff is empty so no allocation, lock, wait or log was added anywhere | n/a |
| supported platforms | all of this lives under `#ifdef LMMS_HAVE_ALSA`; no platform-specific code was touched | n/a |

## Siblings and callers checked

- `src/core/midi/MidiAlsaRaw.cpp` has exactly one `snd_rawmidi_poll_descriptors_count` call
  (`:118`) and one `new pollfd` (`:133`); both are guarded as above.
- The ALSA PCM sibling uses the same guard: `src/core/audio/AudioAlsa.cpp:122-123`
  `int count = snd_pcm_poll_descriptors_count( m_handle ); if (count > 0)`, and it has its own
  negative-count test (`tests/src/core/AudioAlsaPollDescriptorTest.cpp:42`, `:131`).
- Vendored jack2 uses the same call unguarded (see Other findings); it is third-party code and
  not part of this tree's backends.

Family test run (`tests/CMakeLists.txt` targets), after building the two binaries ctest reported as
"Not Run" (`build-4.log` EXIT=0; the earlier `test-4.log` EXIT=8 was those two binaries missing):

```
$ cd build/tests && ctest -R "MidiAlsaRawShutdownTest|MidiOutQueueTest|AudioAlsaPollDescriptorTest" --output-on-failure
1/3 Test #163: MidiOutQueueTest .................   Passed    0.97 sec
2/3 Test #728: AudioAlsaPollDescriptorTest ......   Passed    0.22 sec
3/3 Test #733: MidiAlsaRawShutdownTest ..........   Passed    1.05 sec
100% tests passed, 0 tests failed out of 3   (log: test-5.log, EXIT=0)
```

## Gates (procedure step 5)

`feature_check.py` cannot run in this environment. Its baseline cache directory is on a read-only
mount and holds no cache entry for this branch's merge-base, so its own baseline checkout is
refused before any gate runs:

```
$ python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>
bunny-guard: 'git -C .../qwen/gate-baselines/tree checkout -q --detach 23cd3568d9a36...' is not allowed in a Bunny lane
...
subprocess.CalledProcessError: Command '['git', '-C', '.../gate-baselines/tree', 'checkout', '-q', '--detach', '23cd3568d9a36...']' returned non-zero exit status 97.
EXIT=1   (log: gate-1.log)
$ touch .../qwen/gate-baselines/.wtest
touch: cannot touch '.../gate-baselines/.wtest': Read-only file system
```

The same eight gate commands the wrapper runs were therefore executed directly in the worktree
(`run-gates.sh`, one log per gate). My only change is a markdown report under `docs/`, and the base
commit equals this branch's HEAD at session start with a clean tree, so no ratchet item can be new
in my files.

| gate | EXIT | log |
|---|---|---|
| fork-sources | 0 | `gate-fork-sources.log` |
| all-sources-reproduce | 0 | `gate-all-sources.log` |
| no-upstream-regression | 0 | `gate-no-upstream.log` |
| check-namespace | 0 | `gate-namespace.log` |
| no-tautology | 0 | `gate-no-tautology.log` |
| doc-figures | 0 | `gate-doc-figures.log` |
| complexity | 2 - `complexity-gate: lizard is not installed - run: pip install lizard` (`which lizard` -> not found) | `gate-complexity.log` |
| file-length | 0 - `PASS (check mode: no regressions; baseline not written)` | `gate-file-length.log` |

Both red rows are missing environment prerequisites, not code findings: the read-only tool mount and
the absent `lizard`. I did not install packages into the shared environment or relocate the gate to
work around the read-only cache.

## Commands and exit codes (all logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p14-164.r1/logs`)

```
cmake --build build --target MidiAlsaRawShutdownTest -j4            > logs/build-1.log 2>&1   EXIT=0
cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-1.log 2>&1  EXIT=0
git diff -- src/core/midi/MidiAlsaRaw.cpp > logs/guard-removal.patch                            DIFF_EXIT=0
cmake --build build --target MidiAlsaRawShutdownTest -j4            > logs/build-2.log 2>&1   EXIT=0
cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-2.log 2>&1  EXIT=8
git apply -R logs/guard-removal.patch                                                           APPLY_R_EXIT=0
cmake --build build --target MidiAlsaRawShutdownTest -j4            > logs/build-3.log 2>&1   EXIT=0
cd build/tests && ctest -R MidiAlsaRawShutdownTest --output-on-failure > logs/test-3.log 2>&1  EXIT=0
cmake --build build --target MidiOutQueueTest AudioAlsaPollDescriptorTest -j4 > logs/build-4.log 2>&1  EXIT=0
cd build/tests && ctest -R "MidiAlsaRawShutdownTest|MidiOutQueueTest|AudioAlsaPollDescriptorTest" --output-on-failure > logs/test-5.log 2>&1  EXIT=0
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gate-1.log 2>&1  EXIT=1
bash logs/run-gates.sh                                                                          EXIT=0 (per-gate codes above)
```

## Completion check

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p14-164 > logs/submit-1.log 2>&1
SUBMIT_EXIT=1
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p14-164.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
  RESULT: FAIL - 1 item(s) to fix before submitting
```

The single FAIL is the gate wrapper's environment, described above: `feature_check.py` cannot create
its per-base baseline cache on a read-only mount, and `lizard` is absent. I did not relocate the gate
or seed its cache by hand, because either would produce a green row without the complexity gate
actually measuring anything. The eight gate commands were run directly instead (table above); my
commit changes one markdown file, and the branch's base equals its HEAD at session start, so no
ratchet item can be new in my files.

## Self-check

1. **Regression test fails with the product change reverted, passes with it.** There is no product
   change: the product diff is empty. The pre-existing row was shown to fail when the guard is
   removed (`test-2.log`, EXIT=8, `std::bad_array_new_length` inside
   `partialStartupFailureReleasesOnce`) and to pass when it is present (`test-1.log`, `test-3.log`,
   EXIT=0). The guard-removal patch and its reverse-apply are in `guard-removal.patch` and the
   command log above; `git status --porcelain` was empty afterwards.
2. **Deterministic.** The regression path injects the failing values through the ALSA fakes:
   `g_descriptorCount` (-EIO) and `g_descriptorResult` (`MidiAlsaRawShutdownTest.cpp:54-55`,
   `:147-158`), set before construction. No sleeps, no wall-clock checks and no threads are needed
   for this row; the failure is a synchronous construction-time throw.
3. **Cause and complete.** The cause is the allocation bound at `MidiAlsaRaw.cpp:133`, and the guard
   at `:119` rejects the negative count before it. Every use of the count in the file was checked
   (one call, one allocation, one retrieval), and the PCM sibling (`AudioAlsa.cpp:122`) uses the
   same guard; the family test run covers both.
4. **No collateral damage.** No product file changed; old projects cannot be affected. Nothing was
   added that could reject a legitimate caller.
5. **ALREADY-FIXED evidence.** `src/core/midi/MidiAlsaRaw.cpp:118-125` (guard) and `:132-133`
   (allocation now unreachable with a negative count), introduced by ancestor commit
   `ceb84d11ac`; the parent of that commit contains the defect as described.

## Other findings

- Vendored jack2 has the same shape unguarded:
  `src/3rdparty/jack2/linux/alsarawmidi/JackALSARawMidiPort.cpp:104-107` treats a negative count as
  "not zero" (`if (! alsa_poll_fd_count)`), and
  `src/3rdparty/jack2/linux/alsa/alsa_driver.c:1098-1109` stores the count with no check at all.
  Third-party code, not touched here.
- `tests/complexity-gate.sh` cannot run in this environment: `lizard` is not installed and the tool
  mount is read-only. Not a repository defect.
