ALREADY-FIXED

## Verdict
new-p8-261: ALREADY-FIXED — the pre-Qt-6.8 Alert fallback already raises the alert on a source whose accessible name is the message, in commit `1e12a726b7` ("feat(meter): integrate spoken meters and peak watching onto train 16 (Q050-100)", verified with `git log --oneline -8 -- src/gui/AccessibleMode.cpp`; EXIT=0).

## Evidence (this session)
- Fallback uses the message-named source, not the bare source: `src/gui/AccessibleMode.cpp:258` — `QAccessibleEvent event(announcementSource(source, message), QAccessible::Alert);` (reported revision had `QAccessibleEvent event(source, QAccessible::Alert);`).
- The live region is named with the message: `src/gui/AccessibleMode.cpp:200-214` (`liveRegion()`, one-pixel label, comment: "Its name is the message being announced, which is what a pre-6.8 alert makes the screen reader read") and `src/gui/AccessibleMode.cpp:241-243` — `region->setText(message); region->setAccessibleName(message); region->show();`.
- Reuse shortcut: `src/gui/AccessibleMode.cpp:236` — `if (shown->text(QAccessible::Name) == message) { return source; }`; `src/gui/AccessibleMode.cpp:238-239` returns the bare source only when there is no window to host the region.
- Qt >= 6.8 path unaffected: `src/gui/AccessibleMode.cpp:251-255` — `QAccessibleAnnouncementEvent event(source, message);`.
- Contract documented: `include/AccessibleWidgets.h:109-110` and `include/AccessibleWidgets.h:113-116` (`announcementSource()` declaration).
- Callers inherit the fix: `src/gui/AccessibleAnnouncements.cpp:193-195` — `announceTransition()` delegates to `announceStatus()`; XY-pad refusal at `src/gui/XyPad.cpp:417`, plus `src/gui/ArrangerClipKeys.cpp:121,128,142,294,350,361`, `src/gui/ArrangerRulerLanes.cpp:495`, `src/gui/CompSwipeStrip.cpp:521,530`, `src/gui/ItemListPanel.cpp:391,460` all route through it. This is the only `QAccessible::Alert` construction in `src/` (fff grep; the other hit is the test's capture handler at `tests/src/gui/MixerMeteringTest.cpp:199`).

## Regression test (existing)
- `tests/src/gui/MixerMeteringTest.cpp:927` `theAlertSourceCarriesTheMessage()` — line 937: `QCOMPARE(iface->text(QAccessible::Name), message);`; also checks re-naming on the next message (line 940-941) and reuse of a label already showing the message (line 944).
- `tests/src/gui/MixerMeteringTest.cpp:1056` `theAnnouncementIsEmittedToTheAccessibilityLayer()` — installs `recordAccessibilityEvent` (lines 191-204), sets `QAccessible` active, uses `Repeat::Allow` (line 1066) to bypass the debounce without sleeps, then `QCOMPAREs s_emitted` to `{message}` (line 1069).

## Commands run (EXIT codes)
All build/test logs in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p8-261.r1/logs/`.
- `cmake --build build --target MixerMeteringTest -j4 > logs/build-1.log 2>&1; echo EXIT=$?` -> EXIT=0 (local Qt is 6.12.0 via `qmake6 -v`, so the >=6.8 branch compiles here; the fallback is exercised through `announcementSource()` directly).
- `QT_QPA_PLATFORM=offscreen ./tests/MixerMeteringTest theAlertSourceCarriesTheMessage theAnnouncementIsEmittedToTheAccessibilityLayer` (from `build/`) -> EXIT=0, both PASS (`logs/test-1.log`, "Totals: 4 passed, 0 failed").
- RED proof: temporarily replaced the live-region branch in `announcementSource()` with `return source;` (the original bug), rebuilt (`logs/build-red2.log`, EXIT=0), reran `theAlertSourceCarriesTheMessage` -> EXIT=1, FAIL at `MixerMeteringTest.cpp(934)` `'source != QCoreApplication::instance()' returned FALSE` (`logs/test-red.log`). First RED build attempt (`logs/build-red.log`) failed to compile with -Werror unused-function; fixed by referencing the helpers, not by changing the test.
- Restored the file with `git checkout -- src/gui/AccessibleMode.cpp` (clean tree, EXIT=0), rebuilt (`logs/build-green.log`, EXIT=0), reran both tests -> EXIT=0, both PASS (`logs/test-green.log`).
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p8-261` -> EXIT=0, RESULT: PASS (`logs/feature-check.log`); 0 changed files, so no new complexity/file-length items.
- `git log --oneline -8 -- src/gui/AccessibleMode.cpp` -> EXIT=0, top commit `1e12a726b7`.

## Self-check
- No product code changed: `git status --porcelain` clean after restore (EXIT=0); the fix already exists on this branch, so there is no `fix.patch` to apply/reverse — RED was proven by temporarily reintroducing the original bare-source behaviour and restoring via checkout.
- Test is deterministic: no sleeps or races added; the existing test uses `Repeat::Allow` to bypass the debounce and an installed update handler as the synchronisation seam.
- No realtime/undo/project-format impact: GUI-thread widget work guarded by `QAccessible::isActive()` at `src/gui/AccessibleMode.cpp:250`; no control commands added.
- Sibling paths checked: `announceTransition()` callers listed above all inherit the fix; only one `QAccessible::Alert` construction exists in `src/`.
- Registration: no new or modified product files, so `tests/fork-sources.txt` / `tests/upstream-modifications.txt` are untouched; feature_check PASS confirms this.
- Caveat noted (not the reported case): pre-6.8 politeness is dropped (`Q_UNUSED(politeness)` at line 257), inherent to the Alert fallback; and when no window exists (line 239) the bare source is returned. The reported XY-pad case has a window.

## Other findings
None.
