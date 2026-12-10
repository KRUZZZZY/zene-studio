FIXED

# Cluster new-p9-504 — Vestige manage window leaked by `closePlugin()`

## Verdict evidence

REAL, now fixed. `VestigeInstrument::closePlugin()` (`plugins/Vestige/Vestige.cpp:502-505`,
pre-fix) only assigned `p_subWindow = nullptr` without deleting the object. Every sibling
that ends the manage window deletes it:

- `VestigeInstrument::~VestigeInstrument()` — `delete p_subWindow;` (`Vestige.cpp:175-177`)
- `gui::VestigeInstrumentView::openPlugin()` (`Vestige.cpp:730-733`) — `delete m_vi->p_subWindow;`

The manage window is `gui::ManageVestigeInstrumentView`, created in `managePlugin()`
(`Vestige.cpp:637-638`) parented to the long-lived `_parent2` widget and holding a raw
`VestigeInstrument* m_vi` (`plugins/Vestige/Vestige.h:166`). `closePlugin()` is reached from
`reloadPlugin()` (`Vestige.cpp:267-271`), from `loadFile()` when a plugin is already loaded
(`Vestige.cpp:348-351`), from `loadFile()`'s load-failure path (`Vestige.cpp:364-372`), and
from the destructor (`Vestige.cpp:188`). On the reload/close paths the manage window survived
with its `m_vi` pointer after the instrument's plugin was gone; a later instrument removal
left it dereferencing freed memory. (`m_scrollArea` at `Vestige.cpp:484-488` is the same
null-only pattern, but it is owned by the manage view and destroyed with it once the view is
deleted; see `ManageVestigeInstrumentView::~ManageVestigeInstrumentView`, `Vestige.cpp:1147-1150`.)

Fix (one line, `plugins/Vestige/Vestige.cpp:504`): delete the manage view before clearing
the pointer, mirroring the destructor:

```diff
 	if( p_subWindow != nullptr )
 	{
+		delete p_subWindow;
 		p_subWindow = nullptr;
 	}
```

`ManageVestigeInstrumentView::~ManageVestigeInstrumentView()` (`Vestige.cpp:1130-1162`) already
nulls `m_vi->p_subWindow` and deletes `m_subWindow`/`m_scrollArea`/`knobFModel`, so deleting the
view from `closePlugin()` is re-entrancy-safe and complete. No header change, no realtime path
involved (`closePlugin()` runs on the GUI thread), no project-data change.

## Regression test

`tests/src/plugins/VestigeMidiHandoffTest.cpp` — new slot `closePluginDeletesTheManageWindow`
(the existing test target compiles `plugins/Vestige/Vestige.cpp` itself and relaxes `private`
access, `tests/CMakeLists.txt:2608-2627`). The real `ManageVestigeInstrumentView` cannot be
constructed in this harness — its constructor calls
`getGUI()->mainWindow()->addWindowedWidget(...)` (`Vestige.cpp:968`) — so a `QPointer`-watched
`QObject` sentinel stands in for `p_subWindow`, parented to a long-lived widget exactly as the
manage window is parented to `_parent2`. After `closePlugin()` the test asserts the pointer is
null **and** the watched object was destroyed. Deterministic: no timing, no sleeps. New function
CCN is within the limit (gate PASS below).

## Commands run (exit codes from this session)

| Step | Command | EXIT |
|---|---|---|
| Build test (RED) | `cmake --build build --target VestigeMidiHandoffTest -j4` | 0 (`build-1.log`) |
| RED run | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure` (from `build/tests`) | 8 (`test-1-red.log`) — `FAIL! ... 'watched.isNull()' returned FALSE` at `VestigeMidiHandoffTest.cpp:253`; other 6 tests passed |
| Build test (GREEN) | `cmake --build build --target VestigeMidiHandoffTest -j4` | 0 (`build-2-green.log`) |
| GREEN run | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure` | 0 (`test-2-green.log`) — 1/1 passed |
| 4b reverse | `git diff -- plugins/Vestige/Vestige.cpp > .../logs/fix.patch && git apply -R .../logs/fix.patch` | 0 |
| 4b rebuild (no fix) | `cmake --build build --target VestigeMidiHandoffTest -j4` | 0 (`build-3-redproof.log`) |
| 4b run (no fix) | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure` | 8 (`test-3-redproof.log`) |
| 4b re-apply | `git apply .../logs/fix.patch` | 0 |
| Rebuild product + test | `cmake --build build --target zene vestige VestigeMidiHandoffTest -j4` | 0 (`build-4-final.log`) |
| Final run | `ctest -R '^VestigeMidiHandoffTest$' --output-on-failure` | 0 (`test-4-green2.log`) — 1/1 passed |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | 0 (`feature-check-1.log`) — RESULT: PASS (8/8) |

Logs live in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-504.r1/logs/` (numbered
`build-*.log` / `test-*.log` / `feature-check-1.log`). The product `zene` binary rebuilt cleanly
with the fix — no collateral damage observed. `plugins/Vestige/Vestige.cpp` already carries an
`tests/upstream-modifications.txt` entry, so no registration change was needed (feature-check
`fork-sources` / `all-sources-reproduce` PASS unmodified).

## Self-check

- **Decision with evidence**: REAL. `plugins/Vestige/Vestige.cpp:502-505` (pre-fix) nulled
  `p_subWindow` without deleting, unlike the destructor (`:175-177`) and `openPlugin()` (`:730-733`).
- **Regression test fails without / passes with**: RED exit 8 (`test-1-red.log:18`), GREEN exit 0
  (`test-2-green.log`), and proven again in step 4b (exit 8 `test-3-redproof.log` with the fix
  reversed, exit 0 `test-4-green2.log` with it applied). Commands: `ctest -R
  '^VestigeMidiHandoffTest$' --output-on-failure` from `build/tests`; build via `cmake --build
  build --target VestigeMidiHandoffTest -j4`.
- **Deterministic**: the test stands a `QPointer`-watched `QObject` sentinel in for
  `p_subWindow`, calls `closePlugin()` synchronously, and asserts the pointer is null and the
  watched object was destroyed. No clock, sleep, race or injected timestamp involved; the seam
  is the `private`-relaxed member assignment the existing test file already uses
  (`VestigeMidiHandoffTest.cpp:53-55`).
- **Fix at the cause, siblings checked**: `closePlugin()` is the single chokepoint for
  reload/load-failure/destruction paths (`Vestige.cpp:267-271, 348-351, 364-372, 188`); the two
  other `p_subWindow` deleters already delete. Deleting the view here reuses its destructor,
  which owns `m_subWindow`/`m_scrollArea`/`knobFModel` cleanup (`Vestige.cpp:1130-1162`).
- **No collateral damage**: one `delete` added inside an existing null-guard; `zene` rebuilt
  (exit 0); all 7 test slots in the family pass; no save/load format touched; no new limit or
  check added, so no other caller can be rejected by it.
- **ALREADY-FIXED / FALSE-POSITIVE contract**: not applicable — verdict is FIXED (the bug was
  present at `Vestige.cpp:502-505` pre-fix, as shown above).
- **Realtime/undo/commands**: `closePlugin()` is GUI-thread only; nothing added to any
  audio-thread path; no control commands added.
- **Registration/gates**: `feature_check.py` exit 0, RESULT PASS (`feature-check-1.log`). No new
  file; test file already registered (`tests/fork-sources.txt`).
- **GUI change**: the changed entry point is plugin teardown, not a widget under `src/gui`; the
  regression test drives `closePlugin()` directly and asserts the manage window object is
  destroyed. A screenshot/recording of the manage window is not applicable — the window's own
  constructor requires a live main window (`Vestige.cpp:968`), unavailable in the offscreen
  test harness; this is the same limitation the existing `VestigeMidiHandoffTest` works around
  by driving the shipping button code paths directly.

## Other findings

- `VestigeInstrument::closePlugin()` also nulls `m_scrollArea` without deleting it
  (`Vestige.cpp:484-488`, with the `delete` commented out). This is safe only because the
  scroll area is owned by `ManageVestigeInstrumentView`, whose destructor deletes it — which
  the fix now reliably triggers. Left as is; noted for a future cleanup.
