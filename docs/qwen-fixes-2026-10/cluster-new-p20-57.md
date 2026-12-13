FALSE-POSITIVE

# Cluster new-p20-57 - "Mono LV2 instruments lose auxiliary output from the second processor"

## Verdict

The case the finding describes cannot happen. The finding assumes an LV2 instrument that both has
auxiliary (extra) output ports and is instantiated twice, once per stereo side. The LV2 host makes
these two states mutually exclusive. An output port becomes an auxiliary port only after the left
**and** right main outputs are taken. A second processor is created only when the right main output is
missing. So whenever `extraOutputCount() > 0` there is exactly one `Lv2Proc`. Using `control(0)` in
`Lv2Instrument::publishOutputBuses()` / `deliverOutputBuses()` (`plugins/Lv2Instrument/Lv2Instrument.cpp:243-272`)
covers every auxiliary port that exists.

The second half of the finding says a mono auxiliary port is published as a 1-channel bus and its
signal is copied into both frame channels. That is the core contract for mono buses, not an LV2 slip.
The shared `InstrumentOutputBuses::deliver()` does exactly the same thing for every host.

No product code or test is changed by this report.

## Evidence (all read this session)

### 1. Auxiliary ports exist only after both main outputs are filled

`src/core/lv2/Lv2Proc.cpp:1048-1071` (port-creation visitor, `visit(Lv2Ports::Audio&)`):

| File:line | Code |
| --- | --- |
| `src/core/lv2/Lv2Proc.cpp:1050` | `if (audio.mustBeUsed())` - optional and side-chain ports never take a slot |
| `src/core/lv2/Lv2Proc.cpp:1066` | `if (!portRef->m_left) { portRef->m_left = &audio; }` |
| `src/core/lv2/Lv2Proc.cpp:1067` | `else if (!portRef->m_right) { portRef->m_right = &audio; }` |
| `src/core/lv2/Lv2Proc.cpp:1069` | `else { m_proc->addExtraPort(audio); }` |
| `src/core/lv2/Lv2Proc.cpp:380-383` | `addExtraPort` pushes to `m_extraOutPorts` (output flow only) |
| `src/core/lv2/Lv2Proc.cpp:388-391` | `extraOutputCount()` returns `m_extraOutPorts.size()` |

Ports are assigned by position. The plug-in the finding describes ("a mono-output LV2 instrument
with one mono auxiliary output") has two must-be-used output ports, and the second one becomes
`m_outPorts.m_right`. The plug-in is then a stereo-output instrument with **no** extra ports. Auxiliary ports
start at the third output port.

### 2. A second processor is made only when the right output is missing

`src/core/lv2/Lv2ControlBase.cpp:100-114` (`Lv2ControlBase::init`):

| File:line | Code |
| --- | --- |
| `src/core/lv2/Lv2ControlBase.cpp:102` | `int channelsLeft = DEFAULT_CHANNELS; // LMMS plugins are stereo` |
| `src/core/lv2/Lv2ControlBase.cpp:106-108` | `channelsLeft -= std::max(1 + static_cast<bool>(newOne->inPorts().m_right), 1 + static_cast<bool>(newOne->outPorts().m_right));` |

If `outPorts().m_right` is set, the first processor subtracts 2 and the loop ends with one processor.
A second processor is created only when both `inPorts().m_right` and `outPorts().m_right` are null.
By section 1, a null `m_right` output means at most one output port, and so zero extra ports.

### 3. Effects (audio input) cannot have extra outputs at all

| File:line | Code |
| --- | --- |
| `src/core/lv2/Lv2Proc.cpp:67-70` | `tooManyOutputs(inputs, outputs)` is `outputs > 2 && inputs > 0` |
| `src/core/lv2/Lv2Proc.cpp:134-136` | such a plug-in gets `TooManyOutputChannels` |
| `src/core/lv2/Lv2Proc.cpp:173-176` | and its type is `Undefined` (not loadable); `inputs > 0` is `Effect`, otherwise `Instrument` |

The check counts ports with the same must-be-used rule (`Lv2Proc.cpp:111-124`), so the check and the
port creation agree. `reload()` (`Lv2ControlBase.cpp:127-130`) only reloads the existing processors and
does not change how many there are.

Combined: two processors means no extra ports, and extra ports means one processor. "Only the first
instance's auxiliary signal reaches the published bus" has no second instance's auxiliary signal to lose.

### 4. Mono-bus duplication is the shared contract

| File:line | Code |
| --- | --- |
| `src/core/InstrumentOutputBuses.cpp:318-320` | `const int right = layout.channels > 1 && ... ? layout.firstChannel + 1 : layout.firstChannel; interleave(block, channels[layout.firstChannel], channels[right], frames);` |
| `plugins/Lv2Instrument/Lv2Instrument.cpp:249` | `const int channels = port + 1 < extra ? 2 : 1;` - an odd trailing extra port is a 1-channel bus |
| `plugins/Lv2Instrument/Lv2Instrument.cpp:266-269` | `right = channels > 1 ? left + 1 : left` - the same duplication as the core path |

A 1-channel bus is delivered into a stereo `SampleFrame` block with the mono signal on both sides,
and the core does the same for every planar host. The LV2 path matches it. Doing anything else would be
a behaviour change outside any bug.

## Regression test

None. The configuration in the finding cannot be built (section 2), so no test can fail before a fix.
There are no LV2 plug-in fixtures in `tests/`: an fff search for `extraOutputCount`, `copyExtraOutputToCore`
and `MX-114` under `tests/` found only CLAP, VST3 and core routing tests.

## Commands

```
python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p20-57 > logs/gates-1.log 2>&1; echo EXIT=$?
EXIT=0
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS

python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p20-57 > logs/submit-1.log 2>&1; echo EXIT=$?
EXIT=1   (before commit: "commits on the branch" and "working tree clean" FAIL; report, tests, gates PASS)
```

`logs/` is `/home/kruzzzzy/.config/kads/zene/state/runs/new-p20-57.r1/logs`. No build or ctest was run,
because no product or test code changed.

## Self-check

- **Regression test fails without the fix and passes with it:** not applicable. This is a FALSE-POSITIVE
  verdict, so there is no product change to revert and no test. Sections 1-2 show why the configuration in the
  finding cannot be built.
- **The test is deterministic:** not applicable. No test was added.
- **The fix is at the cause and complete; callers and siblings checked:** no fix. The only readers of
  `extraOutputCount()` / `copyExtraOutputToCore()` are `plugins/Lv2Instrument/Lv2Instrument.cpp:246` and `:268-269`
  (fff search over `*.{cpp,h}`). Both use `control(0)`, which by sections 1-2 is the only processor that can have
  extra ports. `Lv2Effect` never has extra ports (section 3).
- **No collateral damage:** no product file changed (`git status` before the commit showed only this report).
  Old projects and saved data are untouched.
- **FALSE-POSITIVE evidence (file:line / contract):** `src/core/lv2/Lv2Proc.cpp:1066-1069` (auxiliary ports exist
  only after `m_left` and `m_right` are filled), `src/core/lv2/Lv2ControlBase.cpp:102-111` (a second processor
  is made only when `outPorts().m_right` is null), `src/core/lv2/Lv2Proc.cpp:67-70,173-176` (effects cannot have
  extra outputs), and `src/core/InstrumentOutputBuses.cpp:318-320` (a 1-channel bus is duplicated into both frame
  channels by the core contract).

Delegation: Haiku ran `feature_check.py` and reported the table and exit code (I checked the exit code
myself in `logs/gates-1.log`). The diagnosis was reading about 120 lines in four files, which was less
work than writing a request for it, so no Sonnet or DeepSeek task was needed. There was no fix, test or
build to hand down.

## Other findings

None.
