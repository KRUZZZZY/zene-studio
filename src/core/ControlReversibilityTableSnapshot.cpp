/*
 * ControlReversibilityTableSnapshot.cpp - THE SPEC A16 classification table's
 *                                        SNAPSHOT block: one row per command
 *                                        whose inverse is a bounded recorded
 *                                        state rather than a live object.
 *
 * This file is data. It is the THIRD of the table's three literal blocks and it
 * carries no logic of its own:
 *
 *   ControlReversibilityTable.cpp         true_inverse - a live checkpoint on
 *                                        the engine's own ProjectJournal.
 *   THIS FILE                            snapshot - a bounded recorded state
 *                                        (a container snapshot, a file
 *                                        revision, a scalar) replayed by an
 *                                        inverse command, or named as the
 *                                        documented manual fallback.
 *   ControlReversibilityTablePassive.cpp  irreversible + not_mutating - the
 *                                        commands that have no inverse, or
 *                                        write nothing at all.
 *
 * ReversibilityTable's constructor reads all three and assembles ONE table, so
 * the contract is still read (and tested, by ReversibilityContractTest in both
 * directions) as a whole. The blocks are split by WHAT THE INVERSE IS, not by
 * command group, and the files are separate because this fork's file-length
 * ratchet measures a file as a unit: the true_inverse block alone had grown
 * past the 500-line limit, and splitting a table by the mechanism of its
 * inverse keeps each block readable as what it is.
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include "ControlReversibility.h"

namespace lmms
{
namespace control
{

namespace
{

using RC = ReversibilityClass;

//! A literal row: R(id, class, reversible, reason, mechanism, fallback).
#define R(id, cls, rev, reason, mechanism, fallback) \
	{ id, cls, reason, mechanism, fallback, rev, nullptr }

const ReversibilityRow kSnapshotRows[] = {
	// =====================================================================
	// snapshot - no live object can be restored. The inverse is a bounded
	// recorded state: a container snapshot, a file revision, or a scalar.
	// reversible=false means the recorded state is a MANUAL fallback: an undo
	// attempt is refused, typed, and names the fallback rather than
	// pretending.
	// =====================================================================
	R("project.save", RC::Snapshot, true,
		"the engine writes the project file in place and keeps no previous "
		"revision by default. DISAGREEMENT with A16-STATUS-MEASURED.md, which "
		"records this as reversible:false with no file-level inverse",
		"file revision: before the write, the existing file is rotated into a "
		"named retention set (keep-3: <file>.rev0, .rev1, .rev2, each capped at "
		"8 MiB, 24 MiB per project). The recorded inverse is the command "
		"project.restore_revision, which control.undo dispatches. File-level "
		"commands are deliberately NOT put on the GUI undo stack - see "
		"docs/A16-REVERSIBILITY.md - because a file is not project state. "
		"Recorded PER CALL: a first save has no revision to replace, so it "
		"registers NO inverse and reports reversible:false rather than naming a "
		"revision 0 that cannot exist (BUG-CTL-6)",
		""),
	R("project.open", RC::Snapshot, true,
		"loading a project replaces the whole session. A session with UNSAVED changes is "
		"captured whole first (Q050-044), so the open is one undo step; a session with none "
		"is already held by its file",
		"snapshot: the displaced session is captured as the document a save would build "
		"(audio files by reference, never copied) before anything loads, bounded by the undo "
		"stack's byte budget (control.set_undo_depth). Over the budget the open is REFUSED "
		"before either project changes. One undo step restores the displaced session and its "
		"file name; redo opens the project again. Recorded PER CALL: a session with no unsaved "
		"changes, or a partial load, registers no step and reports reversible:false with the "
		"reason, and the record still names the displaced file and its hash",
		"when reversible is false: reopen the file named in before.previous_file. The "
		"displaced session's own earlier undo steps are not carried back"),
	R("script.run", RC::Snapshot, true,
		"a Lua script mutates the engine through its own bindings, so the registry cannot know "
		"what it wrote. The project is therefore captured whole before the run (Q050-044)",
		"snapshot: the project as it was before the script (audio files by reference), bounded "
		"by the undo stack's byte budget (control.set_undo_depth); over the budget the run is "
		"REFUSED before the script executes. Everything the script changed is ONE undo step that "
		"restores the exact pre-script project; redo reapplies the run's result. The finer steps "
		"the script pushed (Lua addCheckPoint) are replaced by it. Recorded PER CALL: a script "
		"that changed nothing, or ran where no snapshot can be taken (a partial load), registers "
		"no step and reports reversible:false with the reason",
		"when reversible is false: nothing changed, or the project is a partial load - save the "
		"project first. A script's effects OUTSIDE the project (files it writes, the console) are "
		"not undone"),
	R("plugin.load", RC::Snapshot, false,
		"two branches: appending an EFFECT has an exact inverse (the instance "
		"is new and carries only defaults), but REPLACING an instrument does "
		"not - the replaced instrument and its parameter values are gone",
		"the effect branch pushes a STRUCTURAL action checkpoint that unloads "
		"the device it created (plugin.load of an effect is therefore one "
		"undoable step, and its redo re-instantiates the same catalogue entry). "
		"The instrument branch records the replaced plugin NAME only and is "
		"NOT reversible: replacing an instrument destroys its state",
		"the instrument branch: reload the previous instrument by dev-<n> "
		"(the transaction's before.plugin names it); its parameter values are "
		"NOT restored, so treat an instrument replacement as destructive"),
	R("mixer.remove_channel", RC::Snapshot, false,
		"the channel's full state is in the transaction's before-state, but "
		"there is no command that recreates a channel WITH state: "
		"mixer.add_channel always makes a default channel",
		"bounded container snapshot: before-state holds the removed channel's "
		"name, gain, mute/solo, sends and effects, so the state is not lost - "
		"only the automatic replay is missing. DISAGREEMENT with "
		"A16-STATUS-MEASURED.md in one respect: the doc lists this command "
		"under \"not exercised\", so its class was unmeasured; this row is the "
		"measurement",
		"recreate the channel with mixer.add_channel and re-apply name, gain, "
		"mute/solo and sends from before; the effects must be loaded again "
		"with plugin.load and their state XML re-applied"),
	R("plugin.state_save", RC::Snapshot, false,
		"the command writes a file OUTSIDE the project; the project is "
		"untouched, and the file's previous revision is recorded in "
		"before.previous_content (bounded)",
		"file-level snapshot: the replaced revision is in "
		"before.previous_content, bounded like every other state snapshot",
		"write before.previous_content back with plugin.state_save, or "
		"delete the file when before.replaced was false"),
	R("plugin.preset_save", RC::Snapshot, false,
		"the command writes a file OUTSIDE the project; the replaced revision "
		"is recorded in before.previous_content (bounded)",
		"file-level snapshot: the replaced revision is in "
		"before.previous_content",
		"write before.previous_content back with plugin.preset_save, or "
		"delete the file when before.replaced was false"),

	R("rack.remove_chain", RC::Snapshot, false,
		"the removed chain's effects and their settings are captured in the "
		"transaction's before-state. A rack APPENDS chains (Rack::addChain), so "
		"only its LAST chain can be put back at its own index; an inner chain "
		"would come back at the wrong place, which is why the class stays "
		"snapshot rather than claiming an inverse for every call",
		"the rack's LAST chain (W1, E19): a structural step re-creates it - the "
		"chain appended again, each device re-created in order from its own "
		"settings document (the path plugin.unload's undo takes), the selection "
		"put back - and the record says reversible: true. An inner chain, or a "
		"chain whose devices' settings exceed the 64 KiB bound: bounded container "
		"snapshot only - before-state holds the chain's state XML "
		"(EffectChain::saveState) or, over the bound, only its size",
		"for an inner chain: rack.add_chain, then plugin.load each device the "
		"captured XML names onto the new chain and plugin.state_load its state. "
		"A rack with more than one parallel chain does NOT get the removed "
		"chain's position back, so a selection that named a later chain has to "
		"be set again with rack.set_selected"),
	R("control.set_undo_depth", RC::Snapshot, false,
		"the depth cap is not project state, but LOWERING it evicts undo steps, and an evicted step is gone. A change that drops no steps is reversible; one that drops history is not, because restoring the previous cap cannot restore those steps",
		"snapshot: the transaction's before-state holds the previous caps. When no steps were dropped, its inverse command can restore them completely. When a cap change dropped steps, the record is irreversible and control.undo refuses it. The journal's byte budget is not stored twice: it is COMPUTED from the steps the stack retains (ProjectJournal::retainedBytes) and reported by control.undo_depth",
		"after a cap change drops history, control.undo refuses because the evicted steps cannot be recovered by restoring the cap. Raise the cap manually and re-drive any edits whose steps were evicted"),
	// WF-033: the project's own choice to save its undo history with it.
	R("project.set_undo_history", RC::Snapshot, true,
		"the setting is project state (saved in <z:undohistory>), but it is a choice about what a SAVE writes, not an edit of the music: it is recorded, not journalled, so toggling it never becomes one of the undo steps it decides about",
		"snapshot: the transaction's before-state holds the previous setting (on / off / default) and the recorded inverse is the command itself, so one control.undo puts it back",
		"turning it OFF drops the snapshots the session's steps carried; the inverse turns it back on but cannot recapture them - those steps stay unsaveable (docs/UNDO-HISTORY-PERSISTENCE.md)"),

	// CODE-6: the Lua memory budget. The instruction budget's sibling, and the
	// same shape: a bounded scalar the process holds, settable through the
	// surface, reported back by the command that runs the scripts it bounds.
	R("script.set_memory_budget", RC::Snapshot, true,
		"the budget is a bound on what a SCRIPT may hold - process state, not project state (the control.set_undo_depth precedent). Lowering it does not evict anything: a run already in flight keeps the budget it opened its Lua state with, and the next run is refused past the new cap",
		"snapshot: the transaction's before-state holds the previous budget and the recorded inverse is this command with that value, so one control.undo puts the cap back. The measurement is not stored twice: script.run reports the budget in force and what the run measured against it (memory_live_bytes, memory_peak_bytes, memory_refusals), read from the allocator's own count",
		"the inverse restores the CAP, not the runs it refused: a script the old budget aborted stays aborted, and re-running it is a new run under the restored cap. Raising the cap is also not retroactive to a run already executing - the worker reads the budget once, when it opens the state"),

	// The browser's tag commands (030/w10-browser): restored after a merge
	// resolution took the other side wholesale and dropped them. The A16 contract
	// test caught it - it requires a row for every registered command.
	//
	// Row order note: this block is scanned before true_inverse, so these
	// appear first in the assembled table. Nothing depends on it.
	R("browser.tag.add", RC::Snapshot, true,
		"the tag store is a user-config file, not a JournallingObject: there "
		"is no object checkpoint that holds a path's tag set, and the project "
		"journal is deliberately not used for state outside the project",
		"the recorded inverse is the paired COMMAND browser.tag.remove with "
		"this path and tag (`applies: command`), which control.undo dispatches "
		"through the registry; the tag set the edit started from is in the "
		"transaction's before-state, bounded by the store's own "
		"distinct-tag cap",
		""),
	R("browser.tag.remove", RC::Snapshot, true,
		"the same store and the same absence of a checkpoint; removing the "
		"LAST tag of a file drops its entry from the store, which a "
		"re-add recreates exactly",
		"the recorded inverse is the paired COMMAND browser.tag.add with this "
		"path and tag (`applies: command`), dispatched by control.undo; the "
		"the tag set the edit started from is in the transaction's before-state",
		""),
	// 0.5.0 L11 (WF-007): the category facet's two verbs, beside the tag edits.
	// The same store document, the same absence of a JournallingObject, and the
	// inverse is the recorded COMMAND with the value the edit started from (the
	// wasm.load pattern: set restores the previous category, or clears when
	// there was none).
	R("browser.category.set", RC::Snapshot, true,
		"the category table lives in the tag store, a user-config file, not a "
		"JournallingObject: there is no object checkpoint that holds a path's "
		"category, and the project journal is deliberately not used for state "
		"outside the project",
		"the recorded inverse is the COMMAND that puts the previous category "
		"back - browser.category.set with it, or browser.category.clear when "
		"there was none (`applies: command`), dispatched by control.undo "
		"through the registry; before.category holds it, bounded by the tag "
		"label cap",
		""),
	R("browser.category.clear", RC::Snapshot, true,
		"the same store and the same absence of a checkpoint",
		"the recorded inverse is the COMMAND browser.category.set with the "
		"category the file carried (`applies: command`), dispatched by "
		"control.undo; before.category holds it",
		""),
#ifdef LMMS_HAVE_WASM
	// =====================================================================
	// The wasm.* group (item #614) - the WASM DSP sandbox's agent surface. A
	// hosted module is not project state: it lives in the host process, is
	// saved nowhere and is not a JournallingObject, so its inverse is a
	// recorded ACTION (the paired command) and never a checkpoint. The rows
	// travel with the sandbox: a build without the wasmtime C API compiles the
	// group out (src/core/ControlRegistry.cpp guards the registration with the
	// same #ifdef), so these three commands leave the registry and their rows
	// leave this table with them.
	// =====================================================================
	R("wasm.load", RC::Snapshot, true,
		"the hosted module is process state, not project state: it is not "
		"serialized, the project journal cannot hold it, and hosting a different "
		"module over one destroys the instance that was there - which is also "
		"why a refused load changes nothing (the host compiles into a fresh "
		"sandbox and commits only on success)",
		"the recorded inverse is the paired COMMAND - wasm.load with the path "
		"hosted before this call and its fuel budget (`applies: command`), or "
		"wasm.unload when nothing was hosted - which control.undo dispatches "
		"through the registry; before.path holds that path and before.fuel its "
		"budget. Re-hosting instantiates from a "
		"COLD memory image, so the module's own memory and its parameter slots "
		"are NOT restored (docs/WASM-EFFECT-ABI.md section 7)",
		""),
	R("wasm.unload", RC::Snapshot, true,
		"dropping the module releases its wasmtime store, and the instance with "
		"everything it held goes with it; nothing the project journal holds can "
		"bring that instance back",
		"the recorded inverse is the command wasm.load with the dropped module's "
		"path and its fuel budget (`applies: command`), dispatched by "
		"control.undo; before.path holds the path and before.fuel the budget",
		""),
	R("wasm.set_param", RC::Snapshot, true,
		"a parameter slot lives in the host's sandbox, not in an AutomatableModel: "
		"it is neither serialized with the project nor journalled, so no engine "
		"checkpoint can hold it",
		"the recorded inverse is the command wasm.set_param with the slot's "
		"previous value (`applies: command`) and before.value holds it, so one "
		"control.undo puts the host's own value back. A module is free to ignore "
		"host_get_param() entirely - there is no parameter ABI beyond the index - "
		"so what the inverse restores is the host's slot, not the module's "
		"behaviour",
		""),
#endif // LMMS_HAVE_WASM

	// =====================================================================
	// the take journal and its recovery offers (0.3.0, the recording
	// crash-recovery item). The journal is a side file beside a take and the
	// project journal holds nothing for it, so a row's inverse is either the
	// PAIRED COMMAND (`applies: command`), which control.undo dispatches through
	// the registry, or a recorded ACTION step that rewrites the side file as it
	// was: three rows are action steps because the forward command cannot carry
	// its own inverse - record.journal_begin writing OVER an existing journal
	// (the paired discard would delete a side file that was already there),
	// record.journal_update (a smaller frames_on_disk is REFUSED by its forward
	// monotonicity rule) and record.recovery_restore (the paired begin cannot
	// carry the recovered frame count and metadata). See
	// include/RecordingJournal.h for the bound each offer states.
	// =====================================================================
	R("record.journal_begin", RC::Snapshot, true,
		"the journal is a side file in the take's own directory: it is not "
		"project state, no object in the project holds it and the ProjectJournal "
		"cannot restore it",
		"with no journal there, the recorded inverse is the paired COMMAND "
		"(`applies: command`): record.recovery_discard, which removes the journal "
		"this call created. A journal that is already there and still protects an "
		"interrupted capture is REFUSED rather than replaced (writing a fresh one "
		"at frames_on_disk 0 dropped the offer to zero recoverable frames); "
		"retiring it with record.journal_finish or record.recovery_discard first "
		"is what a new capture of the same take costs. The one side file it still "
		"writes over is the `restored` tombstone record.recovery_restore/place "
		"leave behind, because this command IS that undo's inverse - and for that "
		"write the recorded inverse is ONE recorded ACTION step "
		"(control::addUndoStep), not a command: undoing it has to put the "
		"tombstone's contents back (its state, its journalled frame count and the "
		"take's own metadata), where the paired discard would delete a side file "
		"that was there before the call. A step that cannot write reports it, so "
		"control.undo refuses, typed, instead of claiming the journal was restored",
		""),
	R("record.journal_update", RC::Snapshot, true,
		"the frame count is one number in the same side file; the project journal "
		"holds nothing for it",
		"the recorded inverse is an action checkpoint holding the journal exactly as "
		"it was before the update (state, frame count, project, track, start "
		"position), which one control.undo writes back so the count returns to its "
		"previous value, and one control.redo writes the advanced count again. The "
		"count is monotonic on the forward path, so a caller replaying this command "
		"with a smaller number is REFUSED; the undo path is the only way it moves "
		"down, which is why it is a step and not the paired command",
		""),
	R("record.journal_finish", RC::Snapshot, true,
		"a clean stop REMOVES the journal; the file that is gone is the state, and "
		"nothing in the project records that it existed",
		"the recorded inverse is record.journal_begin with the journal that was "
		"removed (`applies: command`), carrying the take, its sample rate and its "
		"channel count; the frame count it restores is the one before.take names",
		""),
	R("record.recovery_restore", RC::Snapshot, true,
		"taking the offer rewrites the journal's state to 'restored' - the same "
		"side file again, not project state. The captured audio is NOT touched: "
		"the command resolves an offer, it does not move material",
		"the recorded inverse is an action checkpoint holding the journal exactly as "
		"it was (state, frame count, project, track, start position), which one "
		"control.undo writes back so the offer returns with the frames it recovered "
		"(record.journal_begin cannot carry the count), and one control.redo marks "
		"restored again",
		""),
	// MIDI clock, the SLAVE half (0.3.0). The class is `snapshot` and not
	// `true_inverse` on purpose, and the reason is the whole point of the row:
	// the CONFIGURATION the command sets is a bounded scalar set that a recorded
	// action restores exactly, but enabling tempo-follow makes the slave write
	// `Song::setTempo` every time the measured tempo leaves the dead band - a
	// TRAJECTORY of project-state writes spread over the follow, not one state.
	// No bounded recorded state covers a trajectory, so this is the weakest
	// class that tells the truth about the strongest write the command can cause,
	// the tempo a caller gets back is named in the transaction's before-state,
	// and the fallback says how to restore it. A row that claimed true_inverse
	// here would be claiming that one undo puts the tempo back.
	R("clock.slave_set", RC::Snapshot, true,
		"two halves with two different verdicts, and the row is the weaker of "
		"them: the mode / follow flag / source port / drift bound are a bounded "
		"scalar set a recorded action restores exactly, but a FOLLOWING slave "
		"writes the Song's tempo from the control thread as the measurement "
		"changes - a write per poll, which is a trajectory and not one state, "
		"and a trajectory is what no bounded recorded state covers",
		"action checkpoint for the CONFIGURATION: the recorded undo step restores "
		"the mode, the tempo-follow flag, the source port and the drift bound, and "
		"stops the follower's poll. The tempo a following slave wrote is NOT part "
		"of the inverse; what it was before the command is in the transaction's "
		"before-state (`tempo`), because a follower cannot un-follow the music "
		"that already played. A SOURCE SWITCH also forgets the measurement rather "
		"than moving it with the source (Q050-026), so an undone switch restores "
		"the port and waits for that port's own clock again",
		"the tempo itself: transport.set_tempo with the value the transaction's "
		"before-state reports (`tempo`), AFTER the follow flag is off, or the "
		"slave immediately overwrites it from the next measurement "
		"(docs/UNDO-BOUNDS.md - a scalar outside the project's journal is restored "
		"by the command that writes it)"),

};

constexpr int kSnapshotRowCount = static_cast<int>(sizeof(kSnapshotRows) / sizeof(kSnapshotRows[0]));

} // namespace

const ReversibilityRow* reversibilitySnapshotRowTable(int* rowCount)
{
	if (rowCount != nullptr) { *rowCount = kSnapshotRowCount; }
	return kSnapshotRows;
}

} // namespace control
} // namespace lmms
