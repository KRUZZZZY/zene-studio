FALSE-POSITIVE

# Cluster new-p21-18: `export.preset_add` omits `bytes` although its result schema declares it

new-p21-18: FALSE-POSITIVE

## The finding

> `src/core/ControlCommandsExportPresets.cpp:308`: result inserts `sha256`, `replaced` and `dir`, but not
> `bytes`; `preset_remove` does insert `bytes`. When a caller reads `result.bytes` after adding a preset, the
> field is missing.

## Verdict and evidence

The reply **does** carry `bytes`, and has since the command group was written. Line 308 is not a list of inserts;
it is the call that builds the result object the three inserts then extend:

- `src/core/ControlCommandsExportPresets.cpp:308` — `QJsonObject result = controlExportPresetJson(preset, true);`
  The `true` is `detailed`.
- `src/core/ControlExportPresetSupport.cpp:348-351` — inside `controlExportPresetJson`, the `if (detailed)` branch
  inserts the size: `out.insert(QStringLiteral("bytes"), static_cast<qint64>(info.size()));` where `info` is
  `QFileInfo(preset.path)`, i.e. the document just written. The same branch inserts `sha256`
  (`:355-359`), so both fields the finding asks for are already there.
- The contract is documented: `include/ControlExportPresetSupport.h:136-137` — "a `detailed` adds the document's
  own size and hash (what a caller compares after an undo)".
- The measured size and `bytes.size()` cannot disagree on this path: `writePresetDocument`
  (`src/core/ControlCommandsExportPresets.cpp:156`) writes exactly the `bytes` buffer the handler holds with
  `controlWriteFileBytes(path, bytes, true, error)` and only then returns, and the handler calls the detailed JSON
  builder after that. The finding's suggested insert (`bytes.size()`) would overwrite the same number with itself.
- History: `git blame` shows both `src/core/ControlCommandsExportPresets.cpp:308` and
  `src/core/ControlExportPresetSupport.cpp:348-351` come from commit `68e4eaab87` (2026-09-15), so no later fix
  added the field. The finding is a misreading of line 308, not a defect that was repaired after the patrol.

Runtime evidence, this session: the built `build/zene` was driven over the real control socket
(`QT_QPA_PLATFORM=offscreen`, shared `tests/control_socket_harness.py`), one `export.preset_add`, whole reply
printed. Log: `probe-preset-add-bytes.log`:

```
 "result": {
  "bit_depth": "24",
  "bytes": 164,
  ... "path": ".../renderpresets/probe bytes field.zrp", "replaced": false,
  "sample_rate": 48000,
  "sha256": "64f1221c42fcd6a0ec33cffd14ea7c404c19c3f437c6fe8f9e8079871e45fbdf",
  "stereo_mode": "stereo" }
DOCUMENT path='.../probe bytes field.zrp' size=164
RESULT HAS bytes: True value=164
VERDICT: reply carries bytes == the document size the command wrote
```

`bytes` is present, typed as a number, and equals the document the command wrote (164 bytes). The store was left
as it was found (`export.preset_remove` ok in the same log).

## Callers and siblings (definition of done 3)

Every command that saves a store document reports `bytes`, so the add command is not an outlier and there is
nothing to make consistent:

| command | schema declares `bytes` | supplied by |
| --- | --- | --- |
| `export.preset_add` | `ControlCommandsExportPresets.cpp:254` | `controlExportPresetJson(preset, true)` (`:308` → `ControlExportPresetSupport.cpp:348-351`) |
| `export.preset_remove` | `ControlCommandsExportPresets.cpp:432` | explicit insert `:480` |
| `chain.save` | `ControlCommandsChain.cpp:305` | `controlChainPresetJson(preset, true)` (`:345` → `ControlChainPresetSupport.cpp:567-571`) |
| `plugin.preset_save` | `ControlCommandsPluginPreset.cpp:210` | explicit insert `:241` |

`export.preset_list` builds each entry with `controlExportPresetJson(preset, true)`
(`src/core/ControlCommandsExportPresets.cpp:205`), so its entries carry `bytes` and `sha256` too; the existing
`RenderPresetMenuTest::aDetailedPresetListingCarriesTheDocumentHash`
(`tests/src/gui/RenderPresetMenuTest.cpp:185-190`) already compares a listing entry's `bytes` with the file, and it
could not pass if the builder omitted the field.

No product code changed: the commits on this branch hold this report and nothing else (`git show --stat`).

## Test matrix (procedure step 3)

Not applicable, and deliberately so: the verdict is FALSE-POSITIVE, there is no product change, so there is no
behaviour to pin with a red/green regression test and no audio-thread, exhaustion or reconfiguration path touched.
An added test that asserts the field exists would pass on the unmodified tree (the probe above shows it does),
which is exactly the "test that proves nothing" the brief sends back. Nothing was built or rebuilt.

## Commands run (EXIT codes read from this session's results)

- `QT_QPA_PLATFORM=offscreen timeout 300 python3 <logs>/probe_preset_add_bytes.py build/zene > <logs>/probe-preset-add-bytes.log 2>&1; echo EXIT=$?` → `EXIT=0` (reply shown above)
- `git blame -L 348,352 --date=short src/core/ControlExportPresetSupport.cpp` → EXIT=0 (`68e4eaab87 2026-09-15` for the `bytes` insert)
- `git blame -L 308,308 --date=short src/core/ControlCommandsExportPresets.cpp` → EXIT=0 (`68e4eaab87 2026-09-15` for the detailed call)
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > <logs>/feature-check-1.log 2>&1` → `RESULT: PASS`, `EXIT=0` (all eight rows PASS: fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology, doc-figures, complexity, file-length).
- Completion check: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-18 > <logs>/submit-check-3.log 2>&1` → `RESULT: PASS - submit`, `EXIT=0` (the five ASK items are answered in the Self-check section below).

Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p21-18.r1/logs/`.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it (exit codes).** Not
  applicable: the verdict is FALSE-POSITIVE and no product code changed, so there is no change to revert. The
  evidence is the other direction — the reply was measured on the unmodified tree and already carries the field
  (`probe-preset-add-bytes.log`, `EXIT=0`: `bytes: 164` equals the 164-byte document written). A red/green test
  cannot exist for a field that is present before and after.
- **The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected values it uses).**
  No test was added. The probe drives one command and compares two numbers (the reply's `bytes` and the document's
  size on disk); its only waits are the harness's bounded readiness polls (`tests/control_socket_harness.py`),
  which gate nothing in the assertion.
- **The fix is at the cause and complete: every caller and sibling of what you changed was checked and stays
  consistent.** Nothing was changed. The four store-save commands and the listing path were read for the same
  shape and all of them report `bytes` (table above: `export.preset_add` via
  `controlExportPresetSupport.cpp:348-351`, `export.preset_remove` `:480`, `chain.save` via
  `controlChainPresetSupport.cpp:567-571`, `plugin.preset_save` `:241`, `export.preset_list` entries `:205`), so
  the family is already consistent and no sibling needs the finding's insert.
- **No collateral damage: old projects and saved data still load as before, and any limit or check you added does
  not hit other callers that legitimately exceed it.** No file under `src/`, `include/`, `plugins/` or `tests/` was
  touched — the commit holds this report only (`git show --stat`), so the stored-document format, its reader and
  every load path are byte-for-byte what they were.
- **If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended contract that shows
  it.** `src/core/ControlCommandsExportPresets.cpp:308` builds the reply with
  `controlExportPresetJson(preset, true)`; `src/core/ControlExportPresetSupport.cpp:348-351` inserts
  `bytes` = `QFileInfo(detail path).size()` in that `detailed` branch; the contract is
  `include/ControlExportPresetSupport.h:136-137`; the runtime reply (`probe-preset-add-bytes.log`) carries
  `bytes: 164` for a 164-byte document. Both code lines come from commit `68e4eaab87`, so this was never a defect
  and never needed a later fix.
- **Gates:** `feature_check.py` prints `RESULT: PASS`, `EXIT=0` (`feature-check-1.log`).
- **Proof manifest:** `logs/proof.json`, one `code-reference` artifact naming the file and line above.

## Other findings

- None new. The `chain.save` / `plugin.preset_save` rows above were checked while looking for a sibling with the
  same gap; all of them supply `bytes`.
