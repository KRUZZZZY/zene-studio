FALSE-POSITIVE

new-p16-339: FALSE-POSITIVE

# Cluster new-p16-339 - "Compressor constructor initializes a different base"

## Verdict evidence (not a bug)

The finding is conditional: "If `DefaultEffect` is a distinct class, C++ rejects this initializer because it is not a
direct base." `DefaultEffect` is not a distinct class. It is a type alias for a specialisation of the `AudioPlugin`
class template, so the mem-initializer names the one direct base class and is well-formed.

- `include/AudioPlugin.h:394` - the class template itself:
  `template<class ParentT, AudioPortsSettings settings, class AudioPortsT> class AudioPlugin : public detail::AudioPlugin<...>`.
- `include/AudioPlugin.h:450` - `using AudioPluginExt = AudioPlugin<ParentT, settings, AudioPortsT<settings>>;`
- `include/AudioPlugin.h:462`-`470` -
  `using DefaultEffect = AudioPluginExt<Effect, AudioPortsSettings{ .kind = AudioDataKind::F32, .interleaved = true, .inputs = 2, .outputs = 2, .inplace = true, .buffered = false }>;`
  Expanding the two aliases, `DefaultEffect` **is** `AudioPlugin<Effect, AudioPortsSettings{...}, PluginAudioPorts<AudioPortsSettings{...}>>`,
  not a class derived from it.
- `include/AudioPlugin.h:211`-`225` - the `Effect` specialisation's constructor forwards to the base:
  `: Effect{desc, parent, key}`. The descriptor, parent and key therefore still reach `Effect`, so naming the alias'
  expansion skips no base and no initialisation.
- `plugins/Compressor/Compressor.h:41` - `class CompressorEffect : public DefaultEffect` (its only base).
- `plugins/Compressor/Compressor.cpp:67`-`69` - the constructor, today at line 68 (the finding's `~75` is historical):

  ```cpp
  CompressorEffect::CompressorEffect(Model* parent, const Descriptor::SubPluginFeatures::Key* key) :
  	AudioPlugin(&compressor_plugin_descriptor, parent, key),
  	m_compressorControls(this)
  ```

  Inside `CompressorEffect`'s scope, the unqualified `AudioPlugin` is the inherited injected-class-name of the direct
  base, which denotes exactly `AudioPlugin<Effect, AudioPortsSettings{...}, PluginAudioPorts<...>>` (C++20
  [class.base.init]/2: an unqualified mem-initializer-id is looked up in the constructor's class scope, and an id that
  names a direct base is well-formed). This is the same relation as `struct B : A { B() : A(...) {} }`.
- The form is not unique to the Compressor: `tests/src/plugins/SyntheticAudioPlugin.cpp:101`-`106` uses
  `class SyntheticEffect final : public DefaultEffect` with `AudioPlugin{&synthetic_plugin_descriptor, parent, key}`,
  and `AudioPlugin(...)` is the house form: fff grep `AudioPlugin( ` returns 39 matches in the tree, among them
  `plugins/Amplifier/Amplifier.cpp:54`, `plugins/Bitcrush/Bitcrush.cpp:61`,
  `plugins/StereoEnhancer/StereoEnhancer.cpp:59`, `plugins/TransientShaper/TransientShaper.cpp:83`, plus the header's
  own two constructors (`include/AudioPlugin.h:143` and `:218`). Only one definition of `DefaultEffect` exists in the
  tree (`include/AudioPlugin.h:462`).

## Reproduction attempt (the finding's `when`: "building the Compressor plugin ... fails")

The reported failure is a build failure, so I built exactly that target from the worktree's current sources:

| Command (worktree root) | EXIT | Evidence |
| --- | --- | --- |
| `cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p16-339 && { cmake --build build --target compressor -j4 > /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-339.r1/logs/build-1.log 2>&1; ec=$?; echo "EXIT=$ec" >> /home/kruzzzzy/.config/kads/zene/state/runs/new-p16-339.r1/logs/build-1.log; echo "BUILD-1 EXIT=$ec"; }` | 0 | `logs/build-1.log` ends with `[100%] Building CXX object plugins/Compressor/CMakeFiles/compressor.dir/Compressor.cpp.o`, `[100%] Linking CXX shared module ../libcompressor.so`, `[100%] Built target compressor`, `EXIT=0`; `build/plugins/libcompressor.so` is 4 748 984 bytes. |

The compile line carries `-Wall ... -Werror ... -std=gnu++20`
(`build/plugins/Compressor/CMakeFiles/compressor.dir/flags.make:9`), so the constructor produced no diagnostic of any
kind, not only no error. `Compressor.cpp.o` is compiled from the tree's current source (nothing is stale: the target had
never been built in this build tree before this run).

Not verified here: an MSVC or Qt 5 build of this file (this box is one GCC/Qt 6 lane). I did not guess a fix for a
build that does not fail.

## Regression test

None, and none is possible: the claim is a compile-time one, and the code compiles. The equivalent of a red/green pair
for a false positive is the build above - the target named in the finding builds with EXIT=0, so the reported failure
does not reproduce. Adding a test whose only assertion is "this file compiles" would duplicate the compiler, so the
choice is deliberate: no product file and no test file changed.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` could not produce its table in
this lane (see `## Other findings`): it aborted in `base_listings()` before running any gate, on its own
`git -C .../gate-baselines/tree checkout -q --detach 23cd3568d9a36b46186ada831ed4f536e29749f2`, which the lane's git
shim refuses (EXIT=1; `logs/feature-check-1.log`). I did not work around the guard. Instead I ran the eight gates it
wraps, one by one, in the worktree (`logs/gates-manual-1.log`):

| Gate | Command (worktree root) | EXIT |
| --- | --- | --- |
| fork-sources | `bash tests/fork-sources-gate.sh` | 0 |
| all-sources-reproduce | `bash tests/all-sources-reproduce.sh` | 0 |
| no-upstream-regression | `bash tests/no-upstream-regression-gate.sh` | 0 |
| check-namespace | `tests/scripted/check-namespace` | 0 |
| no-tautology | `bash tests/no-tautology-gate.sh` | 0 |
| doc-figures | `python3 tests/doc-figures-gate.py` | 0 |
| complexity | `bash tests/complexity-gate.sh --check` | 2 - `complexity-gate: lizard is not installed — run: pip install lizard`, so it produced no item at all; unmeasured, not red |
| file-length | `bash tests/file-length-gate.sh --check` | 0 - `PASS (check mode: no regressions; baseline not written)`; the four files over 500 code lines it lists (`src/core/ScriptBindings.cpp`, `src/core/ScriptEngine.cpp`, `plugins/Vst3Effect/Vst3Host.cpp`, `include/AudioPorts.h`) are pre-existing and are not files this change touches |

The two ratchet rows also cannot fire for this change by construction: the only file in `git diff <base>..HEAD` is this
report, a Markdown document, and both gates only report code items.

## Completion check

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-339 > <logs>/submit-1.log 2>&1; echo EXIT=$?`
-> EXIT=1 (`logs/submit-1.log`):

```
  PASS  commits on the branch
  PASS  working tree clean
  PASS  report docs/qwen-fixes-2026-10/cluster-new-p16-339.md
  PASS  tests added or changed - claim-only closure: independent QA must verify its cited code/contract
  FAIL  gates (feature_check.py)
RESULT: FAIL - 1 item(s) to fix before submitting
```

The single FAIL is the gate tool's own crash on the lane's git guard (see `## Gates` and `## Other findings`); it is not
a gate finding against this change, and it cannot be repaired from inside the lane without bypassing the guard or
hand-writing the tool's baseline cache, both of which the rules forbid. All five ASK items are answered below.

## Self-check

Answered against `submit_check.py`'s five ASK items for a fix lane:

1. *The regression test FAILS with the product change reverted and PASSES with it.* Not applicable: there is no product
   change to revert (`git diff --stat 23cd3568d9a36b46186ada831ed4f536e29749f2..HEAD` lists this report only). The
   disproof is that the build the finding predicts would fail succeeds (EXIT=0, `logs/build-1.log`), with `-Werror`.
2. *The test is deterministic: no wall-clock timing, sleeps or races.* Not applicable (no test added). The evidence is a
   compiler run over the current sources with fixed flags: it has no clock and no thread.
3. *The fix is at the cause and complete: every caller and sibling checked.* No fix. Siblings checked: the 39
   `AudioPlugin(...)` mem-initializers the grep finds in the tree (the plugin effect and instrument constructors that use
   the form, e.g. `plugins/Amplifier/Amplifier.cpp:54`, `plugins/Bitcrush/Bitcrush.cpp:61`,
   `plugins/StereoEnhancer/StereoEnhancer.cpp:59`, `plugins/TransientShaper/TransientShaper.cpp:83`, plus the header's
   own two constructors), the in-tree fixture
   `tests/src/plugins/SyntheticAudioPlugin.cpp:105`, the single definition of `DefaultEffect`
   (`include/AudioPlugin.h:462`), the `Effect` specialisation that forwards the arguments to `Effect`
   (`include/AudioPlugin.h:221`), and `CompressorEffect`'s single base clause (`plugins/Compressor/Compressor.h:41`).
   All are consistent; nothing is left half-renamed.
4. *No collateral damage: old projects and saved data still load as before.* Nothing in the product tree changed, so the
   Compressor's saved settings and audio path are byte-for-byte the code that shipped on the branch's base.
5. *FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.* `include/AudioPlugin.h:450` and
   `:462` define `DefaultEffect` as an alias for `AudioPlugin<Effect, ...>` (`:394`, `:211`-`:225`), so
   `plugins/Compressor/Compressor.cpp:68` initialises its only direct base; the target builds (`logs/build-1.log`,
   EXIT=0).

## Other findings

- The lane's gate tool cannot run: `feature_check.py`'s `base_listings()` runs
  `git -C <cache>/tree checkout -q --detach <base>`, and the Bunny git shim denies every `--detach` checkout
  (EXIT 97), so the tool dies with a traceback before printing a table for any base commit that is not already in
  `gate-baselines/`. Both this run's base (`23cd3568d9`) and the tool's own cache tree are in that situation. A lane
  cannot repair this without bypassing the guard, which the rules forbid; the queue can, by pre-seeding the cache
  outside the lane (a later worker can also drop a stale `gate-baselines/tree` and let the queue create it).
- `lizard` is absent from this machine's Python (`python3 -c "import lizard"` raises `ModuleNotFoundError`), so the
  complexity gate exits 2 without measuring anything (`tests/complexity-gate.sh:78`). Installing it is outside a lane's
  remit; the queue should `pip install lizard` in the image.
