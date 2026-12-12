FALSE-POSITIVE

# Cluster new-p23-81: instrument "Open Editor" null editor window

## Verdict evidence
- `src/gui/shell/DeviceCard.cpp:403` calls `view->getInstrumentTrackWindow()->toggleVisibility(true)`; the view itself is null-checked at `DeviceCard.cpp:401-402`.
- `src/gui/tracks/InstrumentTrackView.cpp:266-274`: `getInstrumentTrackWindow()` creates the window on demand (`if (!m_window) { m_window = new InstrumentTrackWindow(this); }`) and returns `m_window`. It never returns null: plain `new` throws on failure instead of returning null.
- The finding's scenario (a track view exists but the editor window is not yet created) is the case the lazy creation handles. The same non-null contract is used without a check at `InstrumentTrackView.cpp:307` and `:333` (`toggleInstrumentWindow`), and at `src/gui/instrument/InstrumentTrackWindow.cpp:675-710`. `docs/INSTRUMENT-VIEW-SAFETY.md:38` documents it as "lazily `new InstrumentTrackWindow(this)`".
- No product change was made, so there is no regression test, and no proof of a red run exists. Adding a null check would be dead code.

## Commands
Only code reading with the fff tools (grep `getInstrumentTrackWindow`; read ranges of `InstrumentTrackView.cpp` and `DeviceCard.cpp`). No build or test was run because nothing changed.

## Self-check
- Verdict backed by file:line evidence above (no product code changed, so no gates apply to a fix).

Delegation: none. The job was a read-only verdict on two short functions, so writing a request would have cost more than doing it. No build or test run was needed.
- Regression test fails without / passes with the fix: not applicable, no fix and no test (FALSE-POSITIVE). No exit codes exist to report.
- Deterministic test: not applicable, no test was added.
- Fix complete across callers and siblings: no fix. The other callers (`InstrumentTrackView.cpp:307`, `:333`, `InstrumentTrackWindow.cpp:675-710`) rely on the same never-null contract.
- No collateral damage: no product code changed, so saved data and behaviour are untouched.
- Code showing the false positive: `src/gui/tracks/InstrumentTrackView.cpp:266-274` (lazy creation, never returns null); the view null-check is at `src/gui/shell/DeviceCard.cpp:401-402`.
