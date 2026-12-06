FIXED

# Cluster 5022 — failed stem export could mix generations

## Finding and fix

REAL. In the original product code at `3f0657056d:src/core/ControlStemSupport.cpp:347`, the result loop committed one WAV before starting the next. `src/core/ControlStemWav.cpp:102` gave each write its own QSaveFile. With a directory blocking `other.wav`, the rebuilt baseline refused the export after replacing `drums.wav` and `bass.wav`. Both baseline runs reproduced the same failure through the socket.

Earlier fixes staged the WAVs but selected names by checking for free siblings. A path could become occupied before it was used. Round two also omitted the recovery path when a final name was occupied at restoration time, as reproduced by the recovery test.

- `src/core/ControlStemWav.cpp:285` creates a unique temporary directory under the output directory. `prepareSlots` and `stageSet` use paths inside it and finish all four WAVs before touching the destinations. Files and directories with similar names in the output directory stay intact. [Qt 5.15 QTemporaryDir](https://doc.qt.io/archives/qt-5.15/qtemporarydir.html)
- `src/core/ControlStemWav.cpp:242` checks for a directory or failed backup rename before marking a backup as made. It marks a stem as published only after its staged file reaches the final path. `rollBack` at line 222 uses those flags in reverse order, checks for an occupied final name, and keeps and reports every backup it cannot restore. [Qt 5.15 QFile rename](https://doc.qt.io/archives/qt-5.15/qfile.html#rename)

## Coverage

| Case | Evidence |
| --- | --- |
| First export and re-export | The socket harness's existing `check_result` checks four float32 WAVs, their lengths and hashes, and re-export to the same directory. |
| Third final path blocked | `tests/control-stem-commands.py:140` uses the committed stub model's completed job, a directory at `other.wav`, and distinct previous contents for the other three paths. It checks the typed refusal, the previous bytes, and the directory entries. |
| Exhaustion and failed publication | `tests/src/core/ControlStemWavTest.cpp:392` injects a third staged-write failure and failures at the third backup and publish renames. The fixture checks all previous stems and the existing `.staging` and `.previous` files, including a `.previous` directory with contents. It also checks for leaked hidden entries. |
| Recovery blocked | `tests/src/core/ControlStemWavTest.cpp:414` puts a file at the third final path after its backup. It checks that the blocker stays, the other stems are restored, and the error identifies the intact backup in the private directory. The backup is the only entry left there. |
| Platform and execution context | Linux and Qt 6.12 build and tests. The new code uses Qt Core APIs available in 5.15. Qt 5 and Windows/MSVC builds were unverified. The writer runs in the offline command handler. |

## Commands and exits

Logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs`. CTest ran from `build/tests`. For the full reversion, the alternate index held the three original product files while the working tree held the complete fix. The generated `fix.patch` therefore contains the combined product changes from the prior rounds and this round. The socket regression needs only `zene` on the baseline. The C++ recovery test uses the seam introduced in round two.

### Initial product reversal

```sh
git diff 3f0657056d a43a934ad8 -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/earlier-fix.patch  # EXIT=0
git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/earlier-fix.patch  # EXIT=0
git diff --exit-code 3f0657056d -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp  # EXIT=0
```

### Initial red

```sh
cmake --build build --target zene -j4  # EXIT=0, build-1-red.log
ctest -R '^ControlStemCommands$' --output-on-failure  # EXIT=8, test-1-red.log
```

### Recovery case against the round-two product

`git apply /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/earlier-fix.patch` returned exit 0 before this build (`commands-1.log`).

```sh
cmake --build build --target zene ControlStemWavTest -j4  # EXIT=0, build-2-recovery-red.log
ctest -R '^ControlStemWavTest$' -V --output-on-failure  # EXIT=8, test-2-recovery-red.log
```

### Initial fixed family

```sh
cmake --build build --target zene ControlStemWavTest ControlStemExportTest StemExportTest StemSplitPipelineTest StemSplitMenuTest StemSplitBackgroundTest -j4  # EXIT=0, build-3-green.log
ctest -R 'ControlStem|^StemExportTest$|^StemSplit(Pipeline|Menu|Background)Test$|^ControlCommandsSnapshot$' -V --output-on-failure  # EXIT=0, test-3-family-green.log
```

### First full reversal and restoration

```sh
GIT_INDEX_FILE=/home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/baseline.index git diff -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git diff --exit-code 3f0657056d -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp  # EXIT=0, commands-2-4b-red.log
cmake --build build --target zene -j4  # EXIT=0, build-4-4b-red.log
ctest -R '^ControlStemCommands$' -V --output-on-failure  # EXIT=8, test-4-4b-red.log
git apply /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git diff --check  # EXIT=0, commands-3-4b-green.log
cmake --build build --target zene ControlStemWavTest ControlStemExportTest StemExportTest StemSplitPipelineTest StemSplitMenuTest StemSplitBackgroundTest -j4  # EXIT=0, build-5-4b-green.log
ctest -R '^ControlStemCommands$' -V --output-on-failure  # EXIT=0, test-5-4b-socket-green.log
ctest -R '^ControlStemWavTest$' -V --output-on-failure  # EXIT=0, test-6-4b-recovery-green.log
```

### Gate and fixture complexity diagnosis

```sh
FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/gate-details-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5022  # EXIT=1, gates-1.log
lizard -C 10 tests/control-stem-commands.py  # EXIT=1, complexity-1-fixture.log
```

The first gate flagged the socket fixture at CCN 11. The fixture now names the three previous stems directly, with the same assertions. The standalone Lizard output measures the fixture at CCN 10 and flags only the pre-existing harness `main`.

### Final full reversal and restoration

```sh
GIT_INDEX_FILE=/home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/baseline.index git diff -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp > /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git apply -R /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git diff --exit-code 3f0657056d -- include/ControlStemSupport.h src/core/ControlStemSupport.cpp src/core/ControlStemWav.cpp  # EXIT=0, commands-4-4b-red.log
cmake --build build --target zene -j4  # EXIT=0, build-6-final-red.log
ctest -R '^ControlStemCommands$' -V --output-on-failure  # EXIT=8, test-7-final-red.log
git apply /home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/fix.patch && git diff --check  # EXIT=0, commands-5-4b-green.log
cmake --build build --target zene ControlStemWavTest ControlStemExportTest StemExportTest StemSplitPipelineTest StemSplitMenuTest StemSplitBackgroundTest -j4  # EXIT=0, build-7-final-green.log
ctest -R '^ControlStemCommands$' -V --output-on-failure  # EXIT=0, test-8-final-green.log
ctest -R 'ControlStem|^StemExportTest$|^StemSplit(Pipeline|Menu|Background)Test$|^ControlCommandsSnapshot$' -V --output-on-failure  # EXIT=0, test-9-final-family.log
FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/5022.r3/logs/gate-details-2 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5022  # EXIT=0, gates-2.log
```

The final family passed all nine tests. The final feature gate passed all eight rows. The post-commit check records its command and result in `submit-1.log`.

## Self-check

- **Red/green.** The socket regression failed with the three product files at `3f0657056d` (CTest exit 8 in `test-1-red.log`, `test-4-4b-red.log`, and `test-7-final-red.log`). Each run reported `changed=['drums.wav', 'bass.wav']`. The recovery case failed with the round-two product (CTest exit 8 in `test-2-recovery-red.log`) because the error omitted the backup path. The restored runs returned exit 0 (`test-5-4b-socket-green.log` and `test-6-4b-recovery-green.log`). The final socket rerun and the final nine-test family returned exit 0 (`test-8-final-green.log` and `test-9-final-family.log`). The socket regression ran with the external-process stub backend.
- **Determinism.** The new socket assertion runs after the existing harness observes the completed job. A directory at the final path forces failure. The unit tests inject failures at specific file operations, including the occupation of the final path. These assertions depend on file contents, directory entries, and operation order.
- **Callers and siblings.** `stem.job_result` reaches the only product caller of `stemWriteStemSet` via `src/core/ControlCommandsStems.cpp:177` and `src/core/ControlStemSupport.cpp:358`. `stem.tracks_create` consumes the job's memory buffers at `src/core/ControlCommandsStems.cpp:246`. GUI clip preparation writes one temporary WAV on a worker at `src/gui/StemSplitController.cpp:343` through the same single-file writer. The project `render.stems` command has separate staging and promotion at `src/core/ControlCommandsRenderStems.cpp:401`. Its existing rollback test passed.
- **Project data, undo and limits.** The fix operates on offline WAV outputs using the existing format and rate checks. The result verb is classified as `NotMutating` at `src/core/ControlReversibilityTableStems.cpp:105`. The fixed family passed the registry snapshot, the GUI split's one-undo test, and the project-render comparison in `StemExportTest`. The changed sources and tests were already registered.
- **Realtime and concurrency.** The POSIX socket invokes the registry from the server's event loop (`src/core/ControlServer.cpp:414`, `:565`). Windows queues dispatch to the server's thread (`src/core/ControlServerWin32.cpp:644`). Staging and rollback add filesystem work only to this command path. Independent processes writing to the final names require coordination. Readers can observe individual renames during publication. Local TSan was unavailable.
- **Verdict evidence.** The finding was reproduced against the original writer. The verdict is FIXED.

## Other findings

The independent `render.stems` command discards the result of backup-restore renames in `src/core/ControlCommandsRenderStems.cpp:257` and `:285`, then clears the staging directory at `:432`. A focused follow-up would inject a restore failure in that path and verify that the command retains and reports the backup. This is a code finding for the separate renderer, with the failed-restore case untested here.
