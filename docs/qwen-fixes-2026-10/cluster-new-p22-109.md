FALSE-POSITIVE

# cluster new-p22-109 — `describeLiveChannel` cannot be reached with a null owner document, and a document-less parent is a safe no-op

**Finding.** "BUG 6: describeLiveChannel can operate on a null owner document", where
`src/core/ControlProjectTransplantChannels.cpp:250`: "`parent.ownerDocument()` may be null; creating elements from a
null document can no-op or crash", when "describing a live channel whose parent is not attached to a document"; the
suggested fix is "guard the null document case and return early". Confidence in the finding is low.

**Verdict.** FALSE-POSITIVE, on four facts: two read from this tree, two measured this session on the same Qt the
binary links (Qt 6.12.0, `build/CMakeCache.txt` `Qt6Xml_DIR=/usr/lib/cmake/Qt6Xml`, `pkg-config --modversion Qt6Xml`
= 6.12.0). No product change and no test: the guard the finding asks for is behaviour-identical to the code that is
already there, so no deterministic test can fail without it.

1. **The parent always has a document, because of how the only caller makes it.** `describeLiveChannel`'s only
   caller is `noteLiveChannel` (`src/core/ControlProjectTransplantChannels.cpp:228-234`), which passes its own
   `mixer` argument (`:233`); `noteLiveChannel`'s only caller is `copyTracks`
   (`src/core/ControlCommandsImportTracks.cpp:229`), and that element is made at
   `src/core/ControlCommandsImportTracks.cpp:226` with `doc.createElement(QStringLiteral("zene-mixer"))`. An element
   from `QDomDocument::createElement` carries an owner document even when the document it was made from is a
   default-constructed (null) one — measured twice: `PROBE documentless:isNull=0 parent-ownerDocument:isNull=0`
   (`logs/probe-1.log`), and independently `doc.isNull=1` / `e.ownerDocument().isNull=0` (`logs/probe-2.log`). The
   null-document case the finding describes is therefore unreachable from `project.copy_tracks`.

2. **Even a genuinely document-less parent is a no-op, not a crash.** `parent.ownerDocument()` is null only for a
   value that is itself a default-constructed `QDomElement` (`logs/probe-2.log`: `nullEl.isNull=1
   nullEl.ownerDocument().isNull=1`). On that path Qt says so itself — the probe run printed
   `QWARN : ... Calling appendChild() on a null node does nothing.` (`logs/probe-1.log`) and the test passed with
   `EXIT=0`. No attribute write can fault either, because `QDomDocument::createElement` on a null document still
   returns a usable element (`logs/probe-2.log`: `createElement(null doc).isNull=0`). So the two things the finding
   fears — "can no-op or crash" — are one harmless no-op and no crash.

3. **A "guard and return early" edit would change nothing observable.** The description's contract is "a
   `<mixerchannel num=...>` element appended to `@a parent`" (`include/ControlProjectTransplant.h:101-102`). With a
   null parent there is no element to append to and no document to own the child; `describeLiveChannel` returns
   `void` and `noteLiveChannel` (`:228-234`) ignores everything but the appended element, so the caller cannot see
   the difference. A test written against that edit would pass with the product code reverted — the "test proves
   nothing" case the brief forbids — which is why this job adds no regression test.

4. **The real path works today, and an existing test proves the description arrives.** A clipboard paste rebuilds a
   channel only from the `<mixerchannel num=...>` description `describeLiveChannel` writes: `ChannelNeeds::noteFor`
   returns -1 when the source mixer has no such element or it has no name
   (`src/core/ControlProjectTransplantChannels.cpp:244-245`). `tests/src/core/ImportTrackIoTest.cpp:329`
   `aPasteKeepsItsChannelsAndTheirHardwareRouting` copies a track on a bus with a direct out and a hardware insert,
   removes that channel, then pastes: `:356` asserts exactly one channel was created, `:358` that the pasted track
   plays into it, `:360` that it is a bus, `:362-365` that the direct out, insert send and insert return came back.
   `ctest -R ImportTrackIoTest` is green on this branch (`logs/test-1.log`, `logs/test-2.log`), so the description
   does reach the clipboard document.

**Code evidence (read this session).**

| Location | What it shows |
| --- | --- |
| `src/core/ControlProjectTransplantChannels.cpp:251-271` | `describeLiveChannel`: `:254` rejects a `num` outside the live channels, `:261` `QDomDocument doc = parent.ownerDocument();`, `:262` `doc.createElement`, `:263` `parent.appendChild(out)`, `:270` `channel->m_hardwareIo.save(doc, out)`. Nothing dereferences `doc`; every use is a Qt call that tolerates a null document (measured, `logs/probe-2.log`). |
| `src/core/HardwareIo.cpp:171-179` | `ChannelHardwareIo::save`, the last thing `describeLiveChannel` calls: `doc.createElement` (`:174`), `saveCueSends`, `insert.save`, `channelElement.appendChild` (`:178`) — no `QDomDocument`/`QDomElement` member is dereferenced, so a null document here is the same safe no-op. |
| `src/core/ControlProjectTransplantChannels.cpp:228-234` | The only caller, `noteLiveChannel`, passes its `mixer` parameter through unchanged; its only effect is the attribute plus the description child. |
| `src/core/ControlCommandsImportTracks.cpp:226,229` | The only path into `noteLiveChannel`: `mixer` is `doc.createElement("zene-mixer")` (`:226`), then `transplant::noteLiveChannel(track, mixer, SourceChannel)` (`:229`). A `createElement` element has an owner document (measured). |
| `include/ControlProjectTransplant.h:101-102` | The intended contract: a `<mixerchannel num=...>` element appended to `parent`, for the clipboard. A parent with no document cannot receive children, so the function writing nothing is the contract, not a defect. |
| `src/core/ControlProjectTransplantChannels.cpp:244-245` | Why the green paste test is evidence for the description: a need whose source mixer lacks a named `<mixerchannel num=...>` becomes -1, so no channel is created and the paste test's `created_channels == 1` would fail. |
| `tests/src/core/ImportTrackIoTest.cpp:329-365` | The end-to-end pin that the description is written, read back and turned into a channel with its hardware routing. |

**Commands run this session, with the exit codes from their logs.**

| # | Command | Exit | Log |
| --- | --- | --- | --- |
| 1 | `cmake --build build --target ImportTrackIoTest -j4` | 0 | `logs/build-1.log` |
| 2 | `cd build/tests && ctest -R ImportTrackIoTest --output-on-failure` | 0 (1/1 passed) | `logs/test-1.log` |
| 3 | temporary scratch slot in `tests/src/core/ImportTrackIoTest.cpp` (backed up first to `logs/probe-backup-ImportTrackIoTest.cpp`), then `cmake --build build --target ImportTrackIoTest -j4` | 0 | `logs/build-2.log` |
| 4 | `cd build/tests && ./ImportTrackIoTest probeADocumentlessParentIsSafe` — calls the product `control::transplant::describeLiveChannel` with a default-constructed `QDomElement` and with a document-less parent, on a bus carrying a direct out and an insert | 0 | `logs/probe-1.log` |
| 5 | test file restored from the backup (`sha256` back to `59eeae04fdb35a20a9a8b4fd10951cf57b416b211844c48123fe3d20b298bcb6`), then `cmake --build build --target ImportTrackIoTest -j4` | 0 | `logs/build-3.log` |
| 6 | `cd build/tests && ctest -R ImportTrackIoTest --output-on-failure` | 0 (1/1 passed) | `logs/test-2.log` |
| 7 | `g++ -fPIC probe-qdom-semantics.cpp -o probe $(pkg-config --cflags --libs Qt6Xml Qt6Core)` and the probe — QDom semantics, Qt 6.12.0 | 0 and 0 | `logs/probe-2.log`, source `logs/probe-qdom-semantics.cpp` |
| 8 | `g++ -fPIC probe-copytracks-shape.cpp -o probe2 …` and the probe — `copyTracks`' document shape | 0 and 0 | `logs/probe-3.log`, source `logs/probe-copytracks-shape.cpp` |

Step 4b of the procedure (reverse the product hunks, watch the test fail, restore) does not apply: `git diff` over
`src/` and `include/` is empty, so there is nothing to revert. The scratch slot was removed again, `git status` is
clean, and the test binary was rebuilt from the restored source before the last green run (commands 5 and 6).

**What is not touched.** No product file, no test file, no command, no undo step, no audio-thread code, no gate, no
registration list. The only file this job adds is this report. Undo behaviour, project save/load and the control
surface are unchanged, so nothing can shift the `ControlCommandsSnapshot` canary.

## Self-check

- **"The regression test FAILS with your product change reverted and PASSES with it (exit codes)."** There is no
  product change to revert: the verdict is FALSE-POSITIVE. The behaviour the finding wants guarded is already the
  behaviour today - the requested "return early" is indistinguishable from the current code (evidence: the probe in
  `logs/probe-1.log` calls the real function with a null parent and with a document-less parent, `EXIT=0`, and Qt
  reports "Calling appendChild() on a null node does nothing"), so any test I could write would pass with the code
  reverted, which is the "test that proves nothing" case. I did not add one and I did not weaken any existing test.
- **"The test is deterministic: no wall-clock timing, sleeps or races."** No test is added. The evidence runs are
  single-threaded QtTest slots and standalone QDom programs with no timing, no sleeps and no shared state.
- **"The fix is at the cause and complete: every caller and sibling of what you changed was checked."** No fix, so
  nothing changed. For completeness the whole call graph was read: `describeLiveChannel` has one caller
  (`noteLiveChannel`, `src/core/ControlProjectTransplantChannels.cpp:233`), which has one caller
  (`copyTracks`, `src/core/ControlCommandsImportTracks.cpp:229`), whose parent element comes from
  `createElement` (`:226`); `ControlCommandsReference`'s `copyTracks` builds its own document from the reference
  project and never calls either function. Searched both names across the tree
  (`noteLiveChannel`, `describeLiveChannel`): the only product sites are the two definitions
  (`src/core/ControlProjectTransplantChannels.cpp:228`, `:251`), the one call between them (`:233`), the one call of
  `noteLiveChannel` (`src/core/ControlCommandsImportTracks.cpp:229`) and the two declarations
  (`include/ControlProjectTransplant.h:102,106`).
- **"No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers."** No limit, check or code path changed; project save/load, the clipboard document, and
  `ChannelHardwareIo::save`'s "save nothing when nothing is routed" early return (`src/core/HardwareIo.cpp:173`) are
  untouched. `ImportTrackIoTest` (import, paste, undo/redo, malformed values) passes before and after this session's
  work: `logs/test-1.log` and `logs/test-2.log`, both `EXIT=0`.
- **"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it."** The verdict is FALSE-POSITIVE and the evidence is the table above, principally
  `src/core/ControlProjectTransplantChannels.cpp:261-263` together with
  `src/core/ControlCommandsImportTracks.cpp:226` (the only parent this function ever sees), the measured Qt
  behaviour in `logs/probe-1.log` and `logs/probe-2.log`, and the contract at
  `include/ControlProjectTransplant.h:101-102`.

## Other findings

- `copyTracks` (`src/core/ControlCommandsImportTracks.cpp:209-243`) builds its clipboard document with a
  default-constructed `QDomDocument` and then calls `doc.createElement`, `doc.appendChild` and `doc.toString` on it.
  On Qt 6.12 that works because `createElement` attaches a document (`logs/probe-3.log` renders the whole document,
  description included), but it relies on that side effect rather than on `QDomDocument(QStringLiteral("zene-tracks"))`.
  I did not verify Qt 5.15 here (no Qt 5 on this box) and did not change it: it is outside this finding and the
  end-to-end paste test is green on the Qt this branch builds with.
- The test environment prints `Fontconfig error: No writable cache directories` and
  `hwloc/linux: failed to find sysfs cpu topology directory` during builds and runs; both are host noise, present
  before this session's work, and neither affects a test result.
