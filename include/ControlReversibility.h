/*
 * ControlReversibility.h - the SPEC A16 reversibility contract of the agent
 *                          control surface: the classification of every
 *                          registered command, and the shared undo-step helper.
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

#ifndef LMMS_CONTROL_REVERSIBILITY_H
#define LMMS_CONTROL_REVERSIBILITY_H

#include <functional>

#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include "lmms_export.h"

namespace lmms
{

class JournallingObject;

namespace control
{

//! SPEC A16's classification of a command, one value per registered command.
//!
//!   TrueInverse   a live JournallingObject checkpoint restores it: the
//!                 engine's own ProjectJournal replays the object's saved XML.
//!                 This covers the plain (one object), the composite (many
//!                 objects restored as ONE step) and the action (a recorded
//!                 undo action that runs when the stack unwinds) checkpoint.
//!   Snapshot      no live object can be restored. The inverse is a *bounded
//!                 recorded state* - a container snapshot, a file revision, a
//!                 scalar - and it is either replayed by a recorded inverse
//!                 command or named as the documented manual fallback.
//!   Irreversible  no inverse exists in this engine, by nature of the command
//!                 (out-of-band mutation, destruction of state that is not
//!                 captured). An undo attempt must FAIL, typed, never pretend.
//!   NotMutating   the command changes no project state; there is nothing to
//!                 reverse. (A command is not "reversible" for doing nothing.)
//!                 A non-mutating WRAPPER that changes clips only through a nested
//!                 mutating command (range.consolidate, arrangement.nudge) is NOT
//!                 here: a successful call changes project state, so its row is
//!                 true_inverse with the nested step as mechanism, while its
//!                 registration stays non-mutating (its record is the nested
//!                 call's).
enum class ReversibilityClass
{
	NotMutating,
	TrueInverse,
	Snapshot,
	Irreversible,
};

//! Wire name of \p cls ("not_mutating" | "true_inverse" | "snapshot" |
//! "irreversible"); the string an agent reads in a transaction record.
LMMS_EXPORT QString reversibilityClassName(ReversibilityClass cls);
//! Parses a wire name; NotMutating for anything unknown.
LMMS_EXPORT ReversibilityClass reversibilityClassFromName(const QString& name);

//! One row of the contract table, in its raw (static) form; the strings are
//! UTF-8 literals so the table can live in a data-only translation unit.
struct ReversibilityRow
{
	const char* command;
	ReversibilityClass cls;
	const char* reason;
	const char* mechanism;
	const char* fallback; //!< empty string when the inverse is automatic
	bool reversible;      //!< the class's default verdict for a call that succeeds
	//! The COALESCING declaration (Zene Studio, bounded undo): the argument
	//! name(s) - comma-separated - whose VALUES identify the thing a gesture is
	//! being made on, or nullptr for a command that never coalesces. Two
	//! consecutive calls of the same command with the same target values are
	//! ONE undo step; see docs/UNDO-BOUNDS.md and include/ProjectJournal.h.
	//! It is declared in the TABLE rather than in each command's handler so the
	//! whole coalescing contract can be read (and anti-drift-test) as data.
	const char* coalesceTarget;
};

/*! The rows of THE classification table. It is THREE literal blocks, split by
 *  WHAT THE INVERSE IS, and the first block is itself in two files along the
 *  same seam (within true_inverse the inverse is either the engine's own live
 *  object checkpoint or a recorded ACTION checkpoint):
 *
 *    ControlReversibilityTable.cpp         true_inverse - LIVE object checkpoint
 *    ControlReversibilityTableAction.cpp   true_inverse - ACTION checkpoint
 *    ControlReversibilityTableTrackFolder.cpp
 *                                          the folder-track group's rows (two
 *                                          live-checkpoint, five action), joined
 *                                          into the block above
 *    ControlReversibilityTableSnapshot.cpp  snapshot (a bounded recorded state,
 *                                           replayed by an inverse command or
 *                                           named as the manual fallback)
 *    ControlReversibilityTablePassive.cpp   irreversible + not_mutating
 *
 *  This function returns the true_inverse block JOINED across its files, so
 *  a caller still reads ONE block with ONE row count. ReversibilityTable's
 *  constructor reads all of them, so the contract is still read, and tested, as
 *  one table; the files are separate because this fork's file-length ratchet
 *  measures a file as a unit, and the true_inverse block alone had grown past
 *  the 500-line limit twice.
 */
LMMS_EXPORT const ReversibilityRow* reversibilityRowTable(int* rowCount);
//! The ACTION half of the first block: the true_inverse rows whose inverse is a
//! recorded operation rather than a live object checkpoint. Joined into
//! reversibilityRowTable(); not read by the constructor on its own.
LMMS_EXPORT const ReversibilityRow* reversibilityActionRowTable(int* rowCount);
/*! The LIVE-checkpoint half of the contract table, in a translation unit of its
 *  own: moved out of ControlReversibilityTable.cpp by the 0.3.0-alpha wave-2
 *  merge train, because that file is at the file-length ratchet's cap and a
 *  split is the recorded remedy rather than a re-anchor. The rows are unchanged.
 */
LMMS_EXPORT const ReversibilityRow* reversibilityLiveRowTable(int* rowCount);
//! The folder-track GROUP's rows (owner items 3+20+21): two live-checkpoint rows
//! and five recorded-action rows. Joined into reversibilityRowTable() as well,
//! so the block's class still comes from each row and not from its file.
LMMS_EXPORT const ReversibilityRow* reversibilityTrackFolderRowTable(int* rowCount);
//! The `vca.*` GROUP's twelve mutating rows (OWNER-31 item 11, phase-locked
//! multitrack edit groups): six live-checkpoint rows - the group's fader, mute
//! and solo models, the composite solo step, and the clip checkpoints a locked
//! edit takes - and six recorded-action rows for the state that is not a model
//! (a name, a membership list, a lock flag, a group's existence). Joined into
//! reversibilityRowTable() for the same reason the folder rows are: the block's
//! class comes from each row, not from its file. The group's two reads are
//! `not_mutating` and live with the other passive rows, because the table's
//! blocks are split by what the inverse IS and not by command group.
LMMS_EXPORT const ReversibilityRow* reversibilityVcaRowTable(int* rowCount);
//! The 0.3.0 verb wave's three LIVE-checkpoint rows (clip.trim, clip.slip,
//! note.probability_set). Joined into reversibilityRowTable() for the same
//! reason the folder rows are - the block's class comes from each row, not from
//! its file - and because the true_inverse half's own file sits at the file
//! ratchet. render.stems is NOT here: it is not_mutating and lives with the
//! other not_mutating rows in ControlReversibilityTablePassive.cpp.
LMMS_EXPORT const ReversibilityRow* reversibilityVerbRowTable(int* rowCount);
//! The 0.3.0 note/scale/device wave's fifteen rows (board task #648; feature-list
//! rows 11, 66 and 81): seven LIVE-checkpoint rows (the note randomisation, transform
//! and slide verbs, and scale.snap_notes), four recorded-ACTION rows (the Song's MIDI
//! seed, the scale group's root/scale context and the MPE input flag - none of them a
//! JournallingObject) and four not_mutating readers. Joined into
//! reversibilityRowTable() for the same reason the routing and scan-and-crash rows are:
//! the block's class comes from each row, not from its file.
LMMS_EXPORT const ReversibilityRow* reversibilityNoteScaleRowTable(int* rowCount);
//! The chain-preset GROUP's four recorded-action rows (OWNER-31 item 2: the
//! preset store is a file tree outside the project, so each command records the
//! undo step for its own file operation). Joined into the action half by
//! reversibilityActionRowTable(), and through it into reversibilityRowTable(),
//! for the same reason the folder rows are: the block's class comes from each
//! row, not from its file.
LMMS_EXPORT const ReversibilityRow* reversibilityChainRowTable(int* rowCount);
//! The MIDI controller auto-reconnection GROUP's recorded-action row (0.3.0
//! feature-list row 18, OWNER-31 item 7: midi.reconnect_set is true_inverse
//! through a recorded step, because MidiPort::loadSettings only ever
//! SUBSCRIBES the ports a restored element names and never detaches one it
//! does not, so a checkpoint of the Track could not take a binding back off).
//! Joined into the action half by reversibilityActionRowTable(), and through it
//! into reversibilityRowTable(). The group's three not_mutating rows are in the
//! passive file with every other read-only id.
LMMS_EXPORT const ReversibilityRow* reversibilityMidiReconnectRowTable(int* rowCount);
//! The STRUCTURAL group's four recorded-action rows (task #664, feature row 75):
//! a created track, a reordered track, a deleted track restored WITH its clips
//! and a removed device re-instantiated with its settings - the operations
//! whose inverse carries a captured document whose measured size is charged to
//! the undo stack's byte budget. Joined into the action half by
//! reversibilityActionRowTable(), and through it into reversibilityRowTable(),
//! for the same reason the chain rows are: the block's class comes from each
//! row, not from its file.
LMMS_EXPORT const ReversibilityRow* reversibilityStructureRowTable(int* rowCount);
//! The second block: the snapshot rows.
LMMS_EXPORT const ReversibilityRow* reversibilitySnapshotRowTable(int* rowCount);
/*! The routing surface's rows: the pdc / routing / bus / port groups (feature
 * rows 27-29) and the mixer group's routing verbs. A GROUP's rows, whatever their
 * class - the class comes from each row, not from the file, exactly as
 * reversibilityTrackFolderRowTable's do. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityRoutingRowTable(int* rowCount);
/*! The plugin scan-cache group's and the crash-reporter group's rows (feature
 * rows 46 and 54). A GROUP's rows, whatever their class - the class comes from
 * each row, not from the file, exactly as reversibilityRoutingRowTable's do.
 * Joined into reversibilityRowTable(): the passive block is at 477 of the 500
 * lines the file-length ratchet allows and the live block at 499, so the rows
 * land here rather than in either.
 */
LMMS_EXPORT const ReversibilityRow* reversibilityScanAndCrashRowTable(int* rowCount);
/*! The `mastering.*` group's three rows (feature rows 25 and 72): one
 *  recorded-action true_inverse row (mastering.run writes files in a directory
 *  outside the project) and the group's two not_mutating inspectors. A GROUP
 *  file on the same seam as the folder, vca and routing files - the class comes
 *  from each row, not from its file. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityMasteringRowTable(int* rowCount);
/*! The `detect.*` group's three rows (feature row 34): one recorded-action
 *  true_inverse row (detect.apply writes the tempo map AND the project's own
 *  `<detected-key>` field, neither of which a live checkpoint reaches) and the
 *  group's two not_mutating inspectors. A GROUP file on the same seam as the
 *  folder, vca, routing and mastering files - the class comes from each row, not
 *  from its file. Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityDetectRowTable(int* rowCount);
/*! The `meter.*` group's three rows (feature row 24 of docs/FEATURE-LIST-0.3.0.md,
 *  "LUFS / loudness metering"): one recorded-action true_inverse row (meter.arm
 *  writes the live tap's armed flag) and the group's two not_mutating inspectors
 *  (meter.get_state reads the tap's published snapshot, meter.measure_file reads
 *  and hashes a rendered file). A GROUP file on the same seam as the folder,
 *  vca, routing, scan/crash and mastering files - the class comes from each row,
 *  not from its file. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityMeterRowTable(int* rowCount);
/*! The render/export preset store's four rows (feature rows 70 and 71): three
 *  recorded-action true_inverse rows (the store and the applied selection are
 *  both outside the project, so each command records the checkpoint for its own
 *  file/DEFAULT operation) and the group's one not_mutating read. A GROUP file on
 *  the same seam as the folder, vca, routing and mastering files - the class
 *  comes from each row, not from its file. NONE of the four is typed-irreversible;
 *  the file states that and names the verbs' manual fallbacks for the bounded
 *  undo stack. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityExportPresetRowTable(int* rowCount);
/*! The recording engine surface's ten rows (0.3.0, feature rows 14, 16 and 64):
 *  `record.arm_track` / `record.disarm_track` / `record.disarm_all` /
 *  `record.get_state` / `record.input_get_state` / `record.input_set` /
 *  `record.retro_capture_arm` / `record.retro_capture_status` /
 *  `record.retro_capture_to_take`, and the RE-CLASSIFIED `track.set_arm` - which
 *  used to be one of the four documented refusals in the passive block and is now
 *  a real arm verb whose take file outlives the capture, so it records no
 *  inverse. A GROUP file on the same seam as the
 *  mastering and scan-and-crash files. Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityRecordingRowTable(int* rowCount);
/*! The `revisions.*` group's three rows (feature-list row 76, OWNER-31 item 30:
 *  the in-app revision timeline over the artefacts this engine already writes -
 *  the keep-3 rotation, `<file>.bak`, the autosave and the project's own git
 *  history). Two `not_mutating` reads (the timeline itself, and the structural
 *  comparison of two documents) and ONE recorded-action `true_inverse` writer
 *  (`revisions.restore`: the live file is rotated into the keep-3 set before the
 *  staged revision replaces it, so control.undo restores revision 0 - or removes
 *  the file the restore created when there was none). No irreversible row: the
 *  one path that could be one, a live file over the policy's per-revision cap,
 *  is a typed REFUSAL before any write. A GROUP file on the same seam as the
 *  recording and mastering files - the class comes from each row, not from its
 *  file. Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityRevisionsRowTable(int* rowCount);
/*! The `interchange.*` group's four rows (feature row 33: the Standard MIDI
 *  File conductor track). A GROUP file on the same seam as the mastering rows
 *  above - the class comes from each row, not from the file it lives in - and
 *  it lands here because ControlReversibilityTable.cpp is at 499 of the 500
 *  lines the file-length ratchet allows. Three of the four rows are
 *  not_mutating (the export writes a file outside the session and the two
 *  readers only read); interchange.smf_import replaces the tempo map and is a
 *  recorded-action true_inverse row, the same mechanism the
 *  transport.tempo_map_* commands use. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityInterchangeRowTable(int* rowCount);
/*! The `chord.*` group's nine rows (feature row 35, docs/CHORD-TRACK.md): the
 *  three reads are not_mutating, the four track edits are recorded-action
 *  true_inverse rows (the track is project state no Song checkpoint carries)
 *  and the two generators are live-checkpoint true_inverse rows (they write
 *  notes into a MidiClip, whose own checkpoint restores them). A GROUP file on
 *  the same seam as the folder, vca, routing and mastering files - the class
 *  comes from each row, not from its file. Joined into
 *  reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityChordRowTable(int* rowCount);
/*! The `project.*` reference group's three rows (feature row 38): the two
 *  inspectors of a project FILE (missing-asset detection and content hashing,
 *  both not_mutating) and the one writer (project.relink, a recorded-action
 *  true_inverse row). A GROUP file on the same seam as the folder, vca, routing
 *  and mastering files - the class comes from each row, not from this file.
 *  Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityArchiveRowTable(int* rowCount);
/*! The `plugin.host_chunking` row (feature row 82, CODE-4): the chunking
 *  contract both plugin host paths keep, and the counters the audio path
 *  increments. A single not_mutating row in its own file so the plugin group's
 *  rows can land where their own lane has room; the class comes from each row,
 *  not from its file, exactly as reversibilityScanAndCrashRowTable's do.
 *  Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityHostChunkingRowTable(int* rowCount);
/*! The `wasm.pool` and `wasm.render_offline` rows (feature row 73, CODE-5): the
 *  shared worker pool's counters, and the deterministic offline render whose
 *  verdict is measured against this build's own run-to-run floor. In its own
 *  file because the passive block that carries the rest of the wasm.* rows is at
 *  the file-length cap. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityWasmRenderRowTable(int* rowCount);
/*! The `plugin.host_notes` row (feature row 79, board task #669): the CLAP
 *  note path (clap.note-ports -> the plug-in's input event list) and the CLAP
 *  instrument's audio-output configuration, together with the counters the
 *  audio path increments. A single not_mutating row in its own file, the same
 *  seam as reversibilityHostChunkingRowTable above and for the same reason -
 *  the plugin group's rows land where their own lane has room, and the class
 *  comes from the row, not from the file.
 *  Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityClapInstrumentRowTable(int* rowCount);
/*! The `dawproject.*` group's four rows (feature row 37: DAWproject import /
 *  export). Three not_mutating (the convention read, the export that writes a
 *  file OUTSIDE the session, and the reader) and one recorded-action
 *  true_inverse row: dawproject.import REPLACES the whole session, so its inverse
 *  is a captured document - every track's own XML taken while the track was still
 *  alive, the mixer strips, the tempo map and the two globals - recreated through
 *  the project loader's own path. A GROUP file on the same seam as the
 *  interchange, chord and archive files above - the class comes from each row,
 *  not from its file. Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityDawProjectRowTable(int* rowCount);
//! The third block: the irreversible and the not_mutating rows.
LMMS_EXPORT const ReversibilityRow* reversibilityPassiveRowTable(int* rowCount);
/*! The `stem.*` group's eight rows (feature row 26, board task #653): the
 *  offline stem-separation engine's read verb, its four job verbs, its two
 *  model-store verbs and `stem.tracks_create`. Seven are not_mutating; the
 *  eighth, `stem.tracks_create`, edits the project (four SampleTracks, one undo
 *  step) and is a recorded-action true_inverse. A GROUP file on the same seam
 *  as the folder, vca, routing, scan/crash and mastering files - and, like the
 *  passive block itself, a file split off a block because the file-length
 *  ratchet reads a file as a unit. Joined into the passive block's rows by
 *  ReversibilityTable's constructor. The array is EMPTY without
 *  LMMS_HAVE_STEM_SPLIT: the ids do not exist in that configuration, and a row
 *  naming an unregistered command is a failure in the other direction
 *  (ReversibilityContractTest).
 */
LMMS_EXPORT const ReversibilityRow* reversibilityStemRowTable(int* rowCount);
/*! The Session View completion halves' six rows (board task #641, the #596
 *  work): Follow Actions (session.follow_set / follow_get_state - the engine
 *  evaluates the chain a cell carries while it plays) and Arrangement Record
 *  (session.arrangement_record_arm / _status / _land, and the
 *  session.back_to_arrangement switch). Five are not_mutating - a plan install,
 *  two reads, an arm/disarm and one atomic reset request, none of which writes
 *  project state - and session.arrangement_record_land is a live-checkpoint
 *  true_inverse row: it creates arrangement clips over one composite journal
 *  checkpoint covering every touched track, the clip.add and
 *  midi.retro_capture_to_clip mechanism.
 *
 *  A GROUP file on the same seam as the recording, folder, vca and routing
 *  files - the class comes from each row, not from its file - and it exists
 *  because the two files the other session.* rows live in are at the
 *  file-length ratchet (include/ControlRegistry.h at 502 lines, and the passive
 *  block at its limit). Joined into reversibilityRowTable() by ONE entry.
 *  The array is unconditional since ARCH-4 S10 removed WANT_SESSION_VIEW: the
 *  ids exist in every configuration, and a row naming an unregistered command
 *  remains a failure in the other direction (ReversibilityContractTest). */
LMMS_EXPORT const ReversibilityRow* reversibilitySessionViewRowTable(int* rowCount);
/*! The sample-accurate automation GROUP's two rows (0.3.0, feature-list row 9,
 *  board task #646): `automation.ramp_set` (a live checkpoint on the automation
 *  clip whose flag it writes) and `automation.ramp_get` (a read of the ramps the
 *  audio thread published). A GROUP file on the same seam as the mastering,
 *  meter and recording files - the class comes from each row, not from its file
 *  - because src/core/ControlReversibilityTable.cpp sits ABOVE the file-length
 *  ratchet and a new row there would be growth this lane did not measure.
 *  Joined into reversibilityRowTable(). The file also carries the row's
 *  limitation line: every place sample accuracy cannot hold, including the
 *  parameters whose device never reads a per-sample value. */
LMMS_EXPORT const ReversibilityRow* reversibilityAutomationRampRowTable(int* rowCount);
/*! The `safestart.*` group's four rows (feature row 77, board task #666):
 *  `safestart.get_state` (not_mutating: it reads the marker, the acknowledgement
 *  and the session's own skipped instances, none of which is project state) and
 *  the group's three IRREVERSIBLE writers - acknowledge, clear and set_skip -
 *  each naming the fallback the engine leaves, because nothing here is a
 *  JournallingObject and no command writes a crash marker from a caller's bytes.
 *  A GROUP file on the same seam as the scan-and-crash, mastering and recording
 *  files: the class comes from each row, not from the file. Joined into
 *  reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilitySafeStartRowTable(int* rowCount);

//! One row of the contract table: what the command is, why, and what the
//! engine actually provides.
struct ReversibilityEntry
{
	QString command;                        //!< the registered command id
	ReversibilityClass cls = ReversibilityClass::NotMutating;
	QString reason;                         //!< why it is in this class
	QString mechanism;                      //!< the mechanism the engine provides
	//! For Irreversible rows (and Snapshot rows whose inverse is not
	//! automatic): what an agent or a human should do instead. Empty when the
	//! inverse is applied automatically.
	QString fallback;
	//! The class's default verdict: true when the mechanism applies the inverse
	//! by itself, false when the recorded state is a manual fallback only.
	bool reversible = false;
	//! The argument name(s), comma-separated, whose VALUES identify the target
	//! of a repeatable gesture ("clip", "channel", "target,plugin,name,index").
	//! Empty for a command that never coalesces, which is every command that is
	//! not a drag-shaped edit of one named thing.
	QString coalesceTarget;

	//! True when a run of this command on ONE target is a single undo step.
	bool coalesces() const { return !coalesceTarget.isEmpty(); }
};

//! THE classification table: one row for every registered command.
//!
//! It is a single file on purpose. A table spread over twelve command groups
//! cannot be reviewed as a table, and the point of this artifact is that an
//! agent (or a reviewer) can read the whole contract in one place. The
//! anti-drift test (tests/src/core/ReversibilityContractTest.cpp) asserts both
//! directions: every row names a registered command, and every registered
//! command has a row.
class LMMS_EXPORT ReversibilityTable
{
public:
	static ReversibilityTable& instance();

	//! The row for \p command; nullptr when the table has none (which the
	//! anti-drift test treats as a failure, not as "nothing to do").
	const ReversibilityEntry* lookup(const QString& command) const;
	QStringList commandIds() const;
	QVector<ReversibilityEntry> entries() const;

private:
	ReversibilityTable();

	QHash<QString, ReversibilityEntry> m_entries;
};

// ---------------------------------------------------------------------------
// The transaction record (SPEC A16 deliverable 2): what the registry keeps per
// mutating command, and the bounds it keeps them within.
// ---------------------------------------------------------------------------

//! Default count cap for the transaction record list when no journal exists.
//! The live policy follows the journal's current configurable step cap
//! (ProjectJournal::maxUndoStates(), at most MaxUndoStateLimit), and a record
//! naming a retained journal step is never evicted by this count.
constexpr int MaxTransactionRecords = 100;
/*! Default byte budget for the transaction record list when no journal exists.
 *  The live policy follows the journal's current configurable byte budget
 *  (ProjectJournal::maxUndoBytes(), at most MaxUndoByteLimit). The record list
 *  and the stack are one history, and a record evicted while its step is still
 *  undoable takes the step out of reach of everything that names steps THROUGH
 *  the records: control.undo, control.history_jump and the Undo History panel's
 *  rows (ControlHistoryWalk.h). FIFO eviction therefore drops only records whose
 *  non-zero step has left journal retention (or unanchored step-0 records);
 *  when live-step records exceed the byte policy, older records have their
 *  before-state truncated (and their inverse reduced only when it cannot fit)
 *  while keeping command, step serial, reversibility and the journal inverse
 *  descriptor. Record retention is reconciled whenever the journal's caps
 *  change (ProjectJournal::setMaxUndoStates()/setMaxUndoBytes()). */
constexpr int MaxTransactionBytes = 16 * 1024 * 1024;

// ---------------------------------------------------------------------------
// The undo bound and the coalescing window (SPEC A16; task #623's "undo depth
// and drag coalescing"). The ENGINE's two caps live with the mechanism that
// enforces them (ProjectJournal::MAX_UNDO_STATES for the count,
// ProjectJournal::DefaultMaxUndoBytes for the bytes); what belongs here is the
// rule the CONTROL SURFACE adds on top, because coalescing is a command-surface
// grouping decision and not an engine one.
// ---------------------------------------------------------------------------

/*! The window, in milliseconds, inside which a run of the SAME command on the
 *  SAME target is ONE undo step. A drag is one gesture, not 200 edits: an agent
 *  that streams `clip.move` at 50 Hz must not leave 200 Ctrl+Z presses behind
 *  it, while two deliberate drags of the same clip seconds apart must stay two
 *  steps. 400 ms is longer than a drag's frame interval and shorter than a
 *  human's "I have stopped and started again" pause; it is DECLARED rather than
 *  tuned per client so undo granularity is reproducible between agents.
 *  control.set_undo_coalescing changes the live value, and 0 disables
 *  coalescing entirely (which reproduces the pre-0.3.0 behaviour exactly).
 *  See docs/UNDO-BOUNDS.md. */
constexpr int UndoCoalesceWindowMs = 400;
//! The largest window control.set_undo_coalescing accepts. Beyond a minute the
//! grouping stops describing a gesture, and the cap keeps a client from making
//! the undo stack's granularity unreproducible for everyone else.
constexpr int MaxUndoCoalesceWindowMs = 60000;

//! One undo step for a change that has no live object to restore - a created
//! or deleted track/channel/automation track, a scalar owned by a subsystem the
//! engine does not journal, a view selection.
//!
//! The step is pushed onto the engine's OWN undo stack (ProjectJournal), so an
//! agent's command and a user's Ctrl+Z are one history: the GUI's Edit->Undo
//! runs ProjectJournal::undo(), which runs \p undo. \p redo is the reverse, so
//! the GUI's redo is faithful too and not a silently-dropped step.
LMMS_EXPORT void addUndoStep(std::function<void()> undo,
	std::function<void()> redo = std::function<void()>());

//! One undo step covering SEVERAL live objects at once (SPEC A16 deliverable
//! 3: one agent command = one undoable step). Used where one agent action
//! writes more than one object - track.set_solo writes every track's mute.
//! Restoring them one checkpoint at a time would cost one Ctrl+Z each, i.e. N
//! undo steps for one command, which is the defect this exists to prevent.
LMMS_EXPORT void addUndoStep(const QVector<JournallingObject*>& journallingObjects);

/*! One undo step for a STRUCTURAL operation - one that creates or destroys the
 *  object rather than changing it - where the inverse is carried by a captured
 *  DOCUMENT (Zene Studio, task #664, feature row 75).
 *
 *  Same recorded pair as addUndoStep() above, with the one difference that
 *  matters: \a payloadBytes are the measured size of the document the closure
 *  holds, and they are COUNTED against the stack's byte budget. A deleted
 *  track's own XML is a bounded 64 KiB document, and an action step that carried
 *  it while counting as zero bytes would make the declared byte budget a lie -
 *  the stack would evict nothing no matter how many structural deletes it
 *  retained. A client that wants to know what an undo costs reads
 *  control.undo_depth's `retained_bytes`, which includes these.
 *
 *  \a payloadBytes may be 0 for a structural step with no document (a reorder:
 *  the state is the container's order, not a serialized value).
 *
 *  FALSE when no step was recorded - no journal at all, or a journal that is
 *  not journalling (ProjectJournal::addJournalStructure() refuses a step in
 *  both cases). The caller MUST take that answer for what it is: a step that
 *  was never pushed is not an inverse, and a caller that reports one anyway
 *  tells its own caller that the edit can be undone when the next undo would
 *  take back an OLDER edit instead.
 */
LMMS_EXPORT bool addStructuralUndoStep(std::function<void()> undo,
	std::function<void()> redo, qint64 payloadBytes);

//! TEST SEAM (AudioEngine::setAutomatableModelRegistrationFailureForTest precedent): arm a ONE-SHOT refusal of
//! a structural step, for tests that must drive a journalling-on refusal — un-journalling refuses EVERY step
//! from the first, so it cannot reach "the removal recorded, the recreation step refused" (new-p22-94 r3).
//! After \a allowSuccessfulSteps successful structural records, the next addStructuralUndoStep() returns false
//! (nothing pushed), then the seam disarms itself. A negative value disarms without firing. Test thread only.
LMMS_EXPORT void setStructuralRefusalForTest(int allowSuccessfulSteps);

/*! Records that a recorded ACTION step ran but could not finish its work, for
 *  control.undo / control.redo to report - and the two ends of that channel.
 *
 *  WHY A SIDE CHANNEL AND NOT A RETURN VALUE: a journal action's closure is
 *  `void` and `ProjectJournal::undo()`/`redo()` are `void`, so an action whose
 *  inverse fails has no way to hand a failure to the command that asked for the
 *  undo. That includes file restore actions such as `revisions.restore`, and
 *  bounded state changes such as the master loudness tap's arm flag. Without
 *  this record, either can answer `undone: true` over state it did not restore.
 *
 *  The SAME discipline as that channel, and the reason it is safe to trust:
 *  control.undo and control.redo clear the record before they unwind a step and
 *  read it after, so the reply describes exactly the step that just ran and a
 *  failure recorded by a GUI Ctrl+Z (which does not go through the command) can
 *  never be attributed to a later undo. The read consumes the record, so one
 *  failure is reported once. UI thread only, like every helper here.
 *
 *  \a reason is the recorded failure in the words the CALLER should read (what
 *  was not restored and why); the command wraps it with its own verb.
 */
LMMS_EXPORT void recordActionRestoreFailure(const QString& reason);
//! The recorded failure, or an empty string when the step that just ran
//! completed its work (the read clears the record).
LMMS_EXPORT QString takeActionRestoreFailure();
//! Drops a recorded failure without reporting it (see above).
LMMS_EXPORT void clearActionRestoreFailure();

/*! The automation-mode group's two rows (feature-list rows 10 and 63, board
 *  task #647): automation.mode_set (irreversible - runtime state with no
 *  persistence or undo) and automation.record_mode_set (true_inverse - the
 *  clip is a JournallingObject and the flag is restored by a live checkpoint).
 *  Joined into reversibilityRowTable(). */
LMMS_EXPORT const ReversibilityRow* reversibilityAutomationModesRowTable(int* rowCount);
/*! The mmpz-git depth group's four not_mutating rows (feature row 42, task #612):
 *  project.merge, project.diff, project.conflicts and project.audible_diff.
 *  A GROUP file on the same seam as the folder, vca, routing and mastering files.
 *  Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityMmpzGitRowTable(int* rowCount);
/*! The `controller.*` rows (feature row 19, board task #651): the MIDI
 *  controller surface's soft-takeover, LED/feedback output and mapping
 *  templates. Two not_mutating read verbs, and five snapshot rows with
 *  reversible=false - the surface flags live in the model's own <connection>
 *  element and the templates are files outside the project, so no
 *  ProjectJournal checkpoint holds a previous value and an undo attempt must
 *  FAIL, typed, naming the inverse command. Joined into reversibilityRowTable().
 */
LMMS_EXPORT const ReversibilityRow* reversibilityControllerRowTable(int* rowCount);
/*! The `oop.*` rows (feature row 80, board card #670): out-of-process plugin
 *  hosting beyond ZynAddSubFx. Two not_mutating reads (what this build can host,
 *  what the session's client processes have done) and three irreversible writers
 *  (the mode switch, a restart, the crash-count clear), each with its own reason
 *  and fallback. A GROUP file on the safestart/recording/routing seam, joined
 *  into reversibilityRowTable() by one entry.
 */
LMMS_EXPORT const ReversibilityRow* reversibilityOutOfProcessRowTable(int* rowCount);
/*! The `livecode.*` rows (board card #708): scheduled Lua evaluation - the bar,
 *  beat and transport hooks the Lua engine did not have. Two snapshot rows (the
 *  schedule that replaces one that was there, the unschedule that removes one)
 *  whose handler writes the definition into __transaction before the clock
 *  moves, and one not_mutating read. A GROUP file on the safestart/oop seam,
 *  joined into reversibilityRowTable() by one entry.
 */
LMMS_EXPORT const ReversibilityRow* reversibilityLivecodeRowTable(int* rowCount);

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_REVERSIBILITY_H
