FALSE-POSITIVE

## Evidence

The finding concerns simultaneous access by different control callers to the clipboard and audition bookkeeping. Both sets of handlers already run on the application thread. `ControlRegistry::invoke` and `invokeInProcess` enter the same dispatcher (`src/core/ControlRegistry.cpp:238–240`, `include/ControlRegistry.h:150–158`). The dispatcher calls `runHandler` inside `runOnUiThread` regardless of the command's mutating flag (`src/core/ControlRegistry.cpp:271–287`). The handler itself runs at `src/core/ControlRegistry.cpp:458–463,524–529`.

`runOnUiThread` runs inline on the application thread and uses a blocking queued invocation on the application object for a caller on another thread (`src/core/ControlRegistry.cpp:219–230`). Qt delivers the invocation to the receiving thread while the caller waits. The executable creates the application object for GUI and core-only runs before starting the control server (`src/core/main.cpp:763–765,1476–1486`), so these surfaces have an application object when they dispatch. [Qt 6.8 QMetaObject documentation](https://doc.qt.io/qt-6.8/qmetaobject.html#invokeMethod)

- The clipboard and its length are defined in the file-local scope at `src/core/ControlCommandsRange.cpp:56–78`. I checked `range.copy`, `range.paste` and the `range.duplicate` handler that calls the same copy and paste helpers (`src/core/ControlCommandsRange.cpp:296–360,570–579`). The range response reads the clipboard count through `rangeJson()` in set, get, clear and edit responses (`src/core/ControlCommandsRange.cpp:71–78,125–149,543–553`).
- The audition start and stop handlers register with the same dispatcher (`src/core/ControlCommandsRange.cpp:518–540`). Starting a replacement calls stop synchronously inside the start handler. Saving, restoring and clearing the mute list and updating the transport all happen within those handlers (`src/core/ControlCommandsRange.cpp:383–444`).
- The POSIX socket and Windows named-pipe paths both call `dispatchLine`, which invokes the registry (`src/core/ControlServer.cpp:414,550–566`, `src/core/ControlServerWin32.cpp:640–665`). Collaboration host calls use the same wire dispatcher (`src/core/CollabSessionSync.cpp:151–163`). The MCP tool sends its command through the socket client (`tools/mcp-zene-control/zene_control/tools.py:144–159`, `tools/mcp-zene-control/zene_control/protocol.py:92–102,159–171`).
- Project Lua queues `RegistryCall`, which `ScriptDawEdit` applies through the registry (`src/core/ScriptCommandBridge.cpp:274–307,367–370`, `src/core/ScriptDawEdit.cpp:315–317`). Controller Lua also invokes the registry (`src/core/ControllerScript.cpp:437–449`).
- The arranger audition gesture invokes the registry on press, release, cancellation and tool change (`src/gui/ArrangerOverlays.cpp:70–77,175–201,209–221`). The Range menu actions call `runCommand`, which invokes the registry (`src/gui/MenuBarExtras.cpp:129–141`, `src/gui/CommandRun.cpp:129–142,152–159`). The folder summary copy and paste path uses the same registry (`src/gui/tracks/FolderSummaryLane.cpp:61–69,189–196`). The direct handler calls I found in record tools and note batching are limited to punch and allowlisted note operations (`src/core/ControlCommandsRecordTools.cpp:66–72,108–130`, `src/core/ControlCommandsNoteAcross.cpp:66–72,253–258,277–293`).

The handoff came from `795c207ea6`, an ancestor of both `c81813954a` (clipboard) and `c762b651ce` (audition), as shown by blame and ancestry checks below.

## Commands

The evidence and gate logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-11.r1/logs`.

| Command | Exit | Log |
| --- | ---: | --- |
| `git blame -L 219,230 -- src/core/ControlRegistry.cpp` | 0 | `evidence-1.log` |
| `git blame -L 68,69 -- src/core/ControlCommandsRange.cpp` | 0 | `evidence-1.log` |
| `git blame -L 383,390 -- src/core/ControlCommandsRange.cpp` | 0 | `evidence-1.log` |
| `git merge-base --is-ancestor 795c207ea6 c81813954a` | 0 | `evidence-1.log` |
| `git merge-base --is-ancestor 795c207ea6 c762b651ce` | 0 | `evidence-1.log` |
| `FEATURE_CHECK_LOG_DIR=/home/kruzzzzy/.config/kads/zene/state/runs/new-p19-11.r1/logs/gates-1 python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p19-11` | 0 | `gates-1.log` |

All eight feature gates passed, including registration, complexity and file length.

## Self-check

- **Regression and determinism.** The false-positive closure uses the dispatcher and caller evidence above. The regression matrix, test additions, rebuild, red/green runs and patch reversal were skipped under procedure step 2. TSan and platform builds were not run.
- **Acceptance and completeness.** The socket, MCP, Lua and GUI call paths above account for the control callers in the finding. The range and audition siblings share the same dispatch. The file-local calls inside duplicate and replacement audition execute within the already-dispatched handler. This was verified by source inspection.
- **Undo and reversibility.** Paste and duplicate checkpoint the covered tracks as one step (`src/core/ControlCommandsRange.cpp:103–133,339–360`). Their `TrueInverse` entries and the `NotMutating` entries for copy and audition are in `src/core/ControlReversibilityTableArranger.cpp:56,66–69,117–120`. This commit contains only this report.
- **Audio thread.** This documentation-only commit adds no runtime work. The existing handoff targets the application object's thread.
- **Saved data and limits.** The commit contains no changes to serialization, project loading, command validation or limits.
- **Verdict evidence.** `src/core/ControlRegistry.cpp:219–230,271–287` is the shared handoff for the commands in the finding. The ancestry checks establish it was in place when both sets of handlers were introduced.
