/*
 * ControlCommandsSessionShared.h - what the two halves of the session.*
 *                                  command group share (SPEC A11-A16).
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

/* Why this header exists, and why it is private to src/core.
 *
 * The session.* group is the session MODEL edits (ControlCommandsSession.cpp)
 * and the LAUNCH requests (ControlCommandsSessionLaunch.cpp). Both halves need
 * the same three things: the names of the two closed vocabularies the data
 * layer persists (LaunchMode, LaunchQuantisation), the grid bounds check, and
 * the launch-selection rule that resolves Global against the session default.
 *
 * The alternative - one file - does not fit: the group plus its emitters is
 * over the 500-line file ratchet, and that ratchet is not moved for
 * convenience. The other alternative - each half carrying its own copy - is
 * the defect this codebase has already paid for four times (see the header of
 * ControlVocabulary.cpp: two lanes re-deriving the same helper, ending in a
 * duplicate-symbol link failure). So the shared half lives here, exactly as
 * SessionModelPrivate.h holds the session serialisation shared by
 * SessionModel.cpp and SessionClip.cpp.
 *
 * Nothing is exported: these are inline definitions in a private namespace, and
 * every name list is function-local so no translation unit depends on another
 * one's static initialisation order.
 */

#ifndef LMMS_CONTROL_COMMANDS_SESSION_SHARED_H
#define LMMS_CONTROL_COMMANDS_SESSION_SHARED_H

#include <cmath>
#include <functional>
#include <vector>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "SessionModel.h"
#include "SessionPlayback.h"
#include "SessionScheduler.h"
#include "Song.h"

namespace lmms
{
namespace sessioncontrol
{

// ---------------------------------------------------------------------------
// The closed vocabularies. Each list is in the ORDER of its enum, so the index
// IS the value and a name can never drift from what SessionModel serialises.
// ---------------------------------------------------------------------------

inline const QStringList& modeNames()
{
	static const QStringList names{
		QStringLiteral("trigger"), QStringLiteral("gate"),
		QStringLiteral("toggle"), QStringLiteral("repeat")};
	return names;
}

//! The session default's own vocabulary: "global" is excluded on purpose,
//! because a default that defers to itself has no meaning.
inline const QStringList& quantisationNames()
{
	static const QStringList names{
		QStringLiteral("none"),
		QStringLiteral("1/16"), QStringLiteral("1/8"),
		QStringLiteral("1/4"), QStringLiteral("1/2"),
		QStringLiteral("bar"),
		QStringLiteral("two_bars"), QStringLiteral("four_bars"),
		QStringLiteral("8_bars")};
	return names;
}

inline const QStringList& followActionNames()
{
	static const QStringList names{
		QStringLiteral("none"), QStringLiteral("stop"), QStringLiteral("play_again"),
		QStringLiteral("previous"), QStringLiteral("next"), QStringLiteral("first"),
		QStringLiteral("last"), QStringLiteral("any"), QStringLiteral("other"),
		QStringLiteral("jump")};
	return names;
}

/*! The per-clip quantisation vocabulary: the session default's set plus
 *  "global", which is only legal on a CLIP (a default that deferred to itself
 *  would mean nothing). Built by appending, NOT by adding two QStringLists:
 *  under Qt5 a QStringList sum resolves through QList<QString>'s own operator+
 *  and comes back as a QList<QString>, which is not a QStringList and does not
 *  convert to one, while under Qt6 the two are the same type. A Qt6-only
 *  compile is a red build on the five Qt5 jobs, so the construct is not used. */
inline const QStringList& perClipQuantisationNames()
{
	static const QStringList names = []() {
		QStringList list;
		list << QStringLiteral("global");
		list << quantisationNames();
		return list;
	}();
	return names;
}

//! The clip-content vocabulary (ClipSlot::Type), for session.set_slot's 'type'.
inline const QStringList& slotTypeNames()
{
	static const QStringList names = []() {
		QStringList list;
		list << QStringLiteral("empty") << QStringLiteral("midi") << QStringLiteral("audio");
		return list;
	}();
	return names;
}

inline QString modeName(LaunchMode mode)
{
	const int index = static_cast<int>(mode);
	return index >= 0 && index < modeNames().size() ? modeNames().at(index) : modeNames().at(0);
}

inline LaunchMode modeFromName(const QString& name)
{
	const int index = modeNames().indexOf(name);
	return index < 0 ? LaunchMode::Trigger : static_cast<LaunchMode>(index);
}

/*! A name and the value it means, IN ONE TABLE.
 *
 *  The previous pair of functions mapped a name by its INDEX in the vocabulary
 *  list and cast that index to the enumerator, which only worked while the list
 *  happened to be ordered by the enum's value. It is not: `four_bars` is 4 but
 *  sat third, so it parsed to the undefined value 3, no switch matched it, and
 *  `session.set_slot quantisation:"four_bars"` read back as "global" - measured,
 *  with a reproducing test (BUGS_FOUND.md section 9). One table instead of two
 *  index-coupled lists, and the test asserts every name round-trips.
 */
inline LaunchQuantisation quantisationFromName(const QString& name)
{
	static const QMap<QString, LaunchQuantisation> table{
		{QStringLiteral("global"),    LaunchQuantisation::Global},
		{QStringLiteral("none"),      LaunchQuantisation::None},
		{QStringLiteral("1/16"),      LaunchQuantisation::Sixteenth},
		{QStringLiteral("1/8"),       LaunchQuantisation::Eighth},
		{QStringLiteral("1/4"),       LaunchQuantisation::Quarter},
		{QStringLiteral("1/2"),       LaunchQuantisation::Half},
		{QStringLiteral("bar"),       LaunchQuantisation::Bar},
		{QStringLiteral("two_bars"),  LaunchQuantisation::TwoBars},
		{QStringLiteral("four_bars"), LaunchQuantisation::FourBars},
		{QStringLiteral("8_bars"),    LaunchQuantisation::EightBars}};
	const auto found = table.constFind(name);
	return found == table.constEnd() ? LaunchQuantisation::Global : found.value();
}

inline QString quantisationName(LaunchQuantisation value)
{
	static const QMap<LaunchQuantisation, QString> table{
		{LaunchQuantisation::Global,    QStringLiteral("global")},
		{LaunchQuantisation::None,      QStringLiteral("none")},
		{LaunchQuantisation::Sixteenth, QStringLiteral("1/16")},
		{LaunchQuantisation::Eighth,    QStringLiteral("1/8")},
		{LaunchQuantisation::Quarter,   QStringLiteral("1/4")},
		{LaunchQuantisation::Half,      QStringLiteral("1/2")},
		{LaunchQuantisation::Bar,       QStringLiteral("bar")},
		{LaunchQuantisation::TwoBars,   QStringLiteral("two_bars")},
		{LaunchQuantisation::FourBars,  QStringLiteral("four_bars")},
		{LaunchQuantisation::EightBars, QStringLiteral("8_bars")}};
	const auto found = table.constFind(value);
	return found == table.constEnd() ? QStringLiteral("global") : found.value();
}

// ---------------------------------------------------------------------------
// addressing a cell of the grid
// ---------------------------------------------------------------------------

inline SessionModel* sessionModelOrNull(ControlResult* error)
{
	Song* song = Engine::getSong();
	if (song == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("this instance has no song: no project is loaded, so there is no "
				"Session View to address"));
		return nullptr;
	}
	return &song->sessionModel();
}

/*! The session grid is its own model with its own dimensions, so every cell
 *  address is bounds-checked BEFORE the mutable slot() accessor is used:
 *  out-of-range writes land in a throwaway slot rather than corrupting the
 *  grid, and a caller that got an ok reply would never know. */
inline bool gridContains(const SessionModel& model, int track, int scene, ControlResult* error)
{
	if (track >= 0 && track < model.trackCount()
		&& scene >= 0 && scene < model.sceneCount())
	{
		return true;
	}
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("slot (track %1, scene %2) is outside the grid (%3 tracks x %4 scenes); "
			"session.set_grid resizes it").arg(track).arg(scene)
			.arg(model.trackCount()).arg(model.sceneCount()));
	return false;
}

// ---------------------------------------------------------------------------
// the ranges a slot edit takes
// ---------------------------------------------------------------------------

//! The Session View's BPM range for a clip's warp tempo, and the two ends have two different owners.
//! The upper end is the project reader's: it keeps only a finite value in (0, MaxWarpBpm] and falls
//! back to the field's default outside it (sessionSerialization::bpmAttribute, SessionModelPrivate.h).
//! The lower end is what the bake can use: it divides by this tempo (SessionAudioBake.cpp:
//! warpSpeed = tempo / warpBpm), so a tempo far below the engine's own minimum overflows that ratio -
//! at 120 BPM a warp_bpm of 1e-307 gives warpSpeed 1.2e309 (infinite) and stretched() then emits
//! max(1, frames/inf) = ONE frame - and no session tempo is below MinTempo (Song.h), so a clip
//! recorded slower than that could never play at its own rate anyway.
constexpr double MaxWarpBpm = 4096.0;
constexpr double MinWarpBpm = static_cast<double>(MinTempo);

//! session.set_slot's `warp_bpm` argument: the tempo the clip was recorded at, which the bake divides
//! by. It used to be written through unchecked, so nan or 1e30 reached that ratio, 0 or a negative
//! silently switched warping off, and a tiny positive made the ratio infinite while the reader keeps
//! only (0, 4096] (so a stored 1e30 also came back as a different clip after a reload). False, with
//! @a error, for a value outside that usable range or not a number - before anything is captured or
//! written, as sceneTempoValid does for a scene's tempo. One exception: the value @a slot already
//! holds passes, because a project saved before this check may carry one, the cell's form re-sends
//! every field (so refusing it would make that cell uneditable), nothing changes when it is written
//! back, and a caller cannot use it to introduce the value anywhere else. Lives in this half rather
//! than beside the call: ControlCommandsSession.cpp sits on the 500-line ratchet.
inline bool slotWarpBpmValid(const QJsonObject& args, const ClipSlot& slot, ControlResult* error)
{
	if (!args.contains(QStringLiteral("warp_bpm"))) { return true; }
	const double bpm = args.value(QStringLiteral("warp_bpm")).toDouble();
	const bool usable = std::isfinite(bpm) && bpm >= MinWarpBpm && bpm <= MaxWarpBpm;
	if (usable || (std::isfinite(bpm) && bpm == slot.warpBpm())) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("warp_bpm %1 is not a clip tempo: it must be finite and in (%2, %3] BPM")
			.arg(bpm).arg(MinWarpBpm).arg(MaxWarpBpm));
	return false;
}

//! The song's view of the clock, which is what the launch decision is made
//! against on the model thread (the audio thread re-reads it as its own).
inline SessionClockContext clockOf(Song& song)
{
	SessionClockContext ctx;
	ctx.positionTicks = song.getPlayPos(Song::PlayMode::Song).getTicks();
	ctx.ticksPerBar = song.ticksPerBar();
	ctx.transportRunning = song.isPlaying();
	return ctx;
}

// ---------------------------------------------------------------------------
// the launch-selection rule
// ---------------------------------------------------------------------------

//! The settings a launch actually uses: the slot's own unless the request
//! overrides them, with Global always resolved against the session default (the
//! only legal meaning of Global).
struct LaunchRequest
{
	LaunchMode mode = LaunchMode::Trigger;
	LaunchQuantisation quantisation = LaunchQuantisation::Bar;
};

inline LaunchRequest launchRequestOf(const SessionModel& model, const ClipSlot& slot,
	const QJsonObject& args)
{
	LaunchRequest request;
	request.mode = args.contains(QStringLiteral("mode"))
		? modeFromName(args.value(QStringLiteral("mode")).toString())
		: slot.launchMode();
	const LaunchQuantisation perClip = args.contains(QStringLiteral("quantisation"))
		? quantisationFromName(args.value(QStringLiteral("quantisation")).toString())
		: slot.launchQuantisation();
	request.quantisation = resolveQuantisation(perClip, model.globalLaunchQuantisation());
	return request;
}

// ---------------------------------------------------------------------------
// state emitters
//
// Shared because BOTH halves report slot state: the model half in
// session.get_state, the launch half as the echo of what it just launched. One
// emitter, so the two can never describe a slot differently.
// ---------------------------------------------------------------------------

inline QString clipSlotTypeName(const ClipSlot& slot)
{
	switch (slot.type())
	{
		case ClipSlot::Type::Midi:  return QStringLiteral("midi");
		case ClipSlot::Type::Audio: return QStringLiteral("audio");
		case ClipSlot::Type::Empty: break;
	}
	return QStringLiteral("empty");
}

inline QJsonObject followActionState(const FollowAction& action)
{
	const int type = static_cast<int>(action.type);
	const bool known = type >= 0 && type < followActionNames().size();
	QJsonObject state;
	state.insert(QStringLiteral("type"),
		known ? followActionNames().at(type) : followActionNames().at(0));
	state.insert(QStringLiteral("chance"), action.chance);
	state.insert(QStringLiteral("linked"), action.linked);
	state.insert(QStringLiteral("time_bars"), action.timeBars);
	state.insert(QStringLiteral("jump_to"), action.jumpTo);
	return state;
}

inline QJsonObject clipSlotState(int track, int scene, const ClipSlot& slot)
{
	QJsonObject state;
	state.insert(QStringLiteral("track"), track);
	state.insert(QStringLiteral("scene"), scene);
	state.insert(QStringLiteral("type"), clipSlotTypeName(slot));
	state.insert(QStringLiteral("name"), slot.name());
	state.insert(QStringLiteral("pattern"), slot.patternId());
	state.insert(QStringLiteral("source"), slot.audioSource());
	state.insert(QStringLiteral("mode"), modeName(slot.launchMode()));
	state.insert(QStringLiteral("quantisation"), quantisationName(slot.launchQuantisation()));
	state.insert(QStringLiteral("legato"), slot.legato());
	state.insert(QStringLiteral("loop_start"), slot.loopStart());
	state.insert(QStringLiteral("loop_length"), slot.loopLength());
	state.insert(QStringLiteral("gain_db"), static_cast<double>(slot.gainDb()));
	state.insert(QStringLiteral("transpose"), slot.transpose());
	state.insert(QStringLiteral("detune"), slot.detune());
	state.insert(QStringLiteral("warp"), slot.warp());
	state.insert(QStringLiteral("warp_bpm"), slot.warpBpm());
	state.insert(QStringLiteral("ram"), slot.ramMode());
	QJsonArray follow;
	for (const FollowAction& action : slot.followActions())
	{
		follow.append(followActionState(action));
	}
	state.insert(QStringLiteral("follow_actions"), follow);
	return state;
}

/*! A `follow_actions` array into a chain; false (with @a error) on an unknown type, an
 *  out-of-range field or a chain longer than the engine's table. One parser for
 *  session.set_slot, session.set_scene and session.scene_follow_set
 *  (ControlCommandsSessionFollow.cpp). */
bool followChainFromJson(const QJsonValue& value, int sceneCount, std::vector<FollowAction>* chain,
	QString* error);

inline QJsonObject sceneState(int index, const Scene& scene)
{
	QJsonObject state;
	state.insert(QStringLiteral("scene"), index);
	state.insert(QStringLiteral("name"), scene.name());
	state.insert(QStringLiteral("tempo_enabled"), scene.tempoEnabled());
	state.insert(QStringLiteral("tempo"), scene.tempo());
	state.insert(QStringLiteral("timesig_enabled"), scene.timeSigEnabled());
	state.insert(QStringLiteral("numerator"), scene.timeSigNumerator());
	state.insert(QStringLiteral("denominator"), scene.timeSigDenominator());
	state.insert(QStringLiteral("color"), scene.color());
	QJsonArray follow;
	for (const FollowAction& action : scene.followActions()) { follow.append(followActionState(action)); }
	state.insert(QStringLiteral("follow_actions"), follow);
	return state;
}

//! Every non-empty slot, one array, in (track, scene) order. `clips` in the grid
//! the model half reports is this array's size, so the two cannot disagree.
inline QJsonArray clipSlots(const SessionModel& model)
{
	QJsonArray array;
	for (int track = 0; track < model.trackCount(); ++track)
	{
		for (int scene = 0; scene < model.sceneCount(); ++scene)
		{
			const ClipSlot& slot = model.slot(track, scene);
			if (!slot.isEmpty()) { array.append(clipSlotState(track, scene, slot)); }
		}
	}
	return array;
}

//! NOTE the parameter is `entries`, not `slots`: Qt defines `slots` as a keyword
//! macro (Q_SLOTS), so a variable of that name is erased at preprocessing time -
//! the same trap SessionModel.cpp records for its own local.
inline QJsonObject gridState(const SessionModel& model, const QJsonArray& entries)
{
	QJsonObject grid;
	grid.insert(QStringLiteral("tracks"), model.trackCount());
	grid.insert(QStringLiteral("scenes"), model.sceneCount());
	grid.insert(QStringLiteral("clips"), entries.size());
	return grid;
}

inline QJsonArray sceneStates(const SessionModel& model)
{
	QJsonArray scenes;
	for (int scene = 0; scene < model.sceneCount(); ++scene)
	{
		scenes.append(sceneState(scene, model.scene(scene)));
	}
	return scenes;
}

/*! The launch engine's read-back - the half of the Session View a client cannot
 *  see in the model: how many clips have started, the grid line the newest start
 *  events fired on and HOW MANY fired on that one line, the audio clock when
 *  they were noticed, and WHICH cells' content was queued but never installed
 *  because the fixed content table was full (3537) - dropped_commands counts
 *  them, unpublished_cells names them. Every field comes from an atomic that is
 *  safe to read from the model thread (SessionScheduler.h); the audio thread's
 *  slot table is deliberately NOT read here. */
inline QJsonObject launchState(Song& song, const SessionScheduler& scheduler)
{
	const SessionClockContext ctx = clockOf(song);
	QJsonObject launch;
	launch.insert(QStringLiteral("transport_running"), ctx.transportRunning);
	launch.insert(QStringLiteral("position"), ctx.positionTicks);
	launch.insert(QStringLiteral("ticks_per_bar"), ctx.ticksPerBar);
	launch.insert(QStringLiteral("next_bar"), launchTickAt(LaunchQuantisation::Bar, ctx));
	launch.insert(QStringLiteral("completed_launches"),
		static_cast<double>(scheduler.completedLaunches()));
	launch.insert(QStringLiteral("processed_commands"),
		static_cast<double>(scheduler.processedCommands()));
	launch.insert(QStringLiteral("dropped_commands"),
		static_cast<double>(scheduler.droppedCommands()));
	QJsonArray unpublished;
	for (const SessionScheduler::RefusedContentCell& cell : scheduler.refusedContentCells())
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("track"), cell.track);
		entry.insert(QStringLiteral("scene"), cell.scene);
		entry.insert(QStringLiteral("pattern"), cell.patternId);
		unpublished.append(entry);
	}
	launch.insert(QStringLiteral("unpublished_cells"), unpublished);
	const std::uint64_t line = scheduler.lastStartLine();
	launch.insert(QStringLiteral("start_line"), static_cast<int>(startLineTick(line)));
	launch.insert(QStringLiteral("start_line_starts"), static_cast<int>(startLineStarts(line)));
	launch.insert(QStringLiteral("start_observed"),
		static_cast<int>(scheduler.lastStartObservedTick()));
	return launch;
}

//! The whole <session> block as text, for a command that is about to edit it (its undo restores it).
inline QString sessionBlockXml(const SessionModel& model)
{
	QDomDocument document;
	QDomElement holder = document.createElement(QStringLiteral("session-snapshot"));
	document.appendChild(holder);
	model.saveState(document, holder);
	return document.toString();
}

//! Put a block captured by sessionBlockXml() back.
inline void restoreSessionBlock(SessionModel& model, const QString& xml)
{
	QDomDocument document;
	if (!document.setContent(xml, false)) { return; }
	const QDomElement block = document.documentElement().firstChildElement(QStringLiteral("session"));
	if (!block.isNull()) { model.restoreState(block); }
}

//! The model a block captured by sessionBlockXml() describes (a scratch copy; the song's is not touched).
inline SessionModel sessionModelOf(const QString& xml)
{
	SessionModel model;
	restoreSessionBlock(model, xml);
	return model;
}

/*! Q050-489: tell the launcher what a change of the song's grid from @a before changed (syncSessionLauncher,
 *  include/SessionPlayback.h): the do-half of every <session> block edit. */
inline void syncLauncherFrom(const SessionModel& before)
{
	if (Song* song = Engine::getSong()) { syncSessionLauncher(song->sessionScheduler(), before, song->sessionModel()); }
}

//! Q050-489: put a captured block back AND tell the launcher what that changed - every undo and redo of a block edit.
inline void restoreSessionBlockAndSync(Song& song, const QString& xml)
{
	const SessionModel leaving = song.sessionModel();
	restoreSessionBlock(song.sessionModel(), xml);
	syncSessionLauncher(song.sessionScheduler(), leaving, song.sessionModel());
}

/*! Record an edit of the <session> block as one undo step: the block before (@a before, from sessionBlockXml) and
 *  after. @a rearm runs after the block is put back either way (what the scheduler must be told again). Shared by
 *  the perform verbs and the sub-scene verbs (0.5.0 L02). The launcher is synced each way (Q050-489).
 *
 *  An edit whose two blocks are IDENTICAL is no edit, and records nothing (cluster new-p11-50-port): a step that puts
 *  back what is already there sits ON TOP of the last real change, so the next control.undo spends itself on it
 *  while the edit the caller meant to take back stays applied - and the song is marked unsaved although nothing
 *  was touched. The model half's recordSessionEdit (ControlCommandsSession.cpp) answers the same question the same
 *  way. Nothing needs the launcher's sync either: the grid it would be told about is the one it already has. */
inline void recordSessionEdit(const QString& before, const SessionModel& model, const std::function<void()>& rearm = {})
{
	const QString after = sessionBlockXml(model);
	if (before == after) { return; }
	control::addUndoStep(
		[before, rearm]() { if (Song* song = Engine::getSong()) { restoreSessionBlockAndSync(*song, before); if (rearm) { rearm(); } } },
		[after, rearm]() { if (Song* song = Engine::getSong()) { restoreSessionBlockAndSync(*song, after); if (rearm) { rearm(); } } });
	syncLauncherFrom(sessionModelOf(before));
	Engine::getSong()->setModified();
}

/*! 0.5.0 WF-064: launch the non-empty cells of @a scene in @a columns (ascending; a column at or past
 *  @a launchable, the columns a launch can take over, is skipped), each exactly as session.launch_scene launches
 *  it - launchRequestOf(@a args): its own quantisation unless the call names one, Global resolved against the
 *  session's - and report whether they all resolved to one grid line (@a syncTick, @a inSync). The row is NOT
 *  marked as the launched scene: that is session.launch_scene's (ControlCommandsSessionLaunch.cpp). @a quantisation
 *  receives the first launched cell's resolved quantisation. 4928: @a allQueued is false when the bounded queue
 *  dropped a press partway through (the returned array then holds only the presses that queued, and the caller
 *  must refuse rather than report the rest as launched). */
QJsonArray launchCells(const SessionModel& model, Song& song, int scene, const std::vector<int>& columns, int launchable,
	const QJsonObject& args, int* syncTick, bool* inSync, LaunchQuantisation* quantisation, bool* allQueued);

/*! 4927: false, with @a error set to Busy, when the scheduler's bounded command queue cannot take the grid's
 *  content plus @a launches launch requests. Checked BEFORE anything is queued, so a refused launch queues nothing
 *  rather than launching against stale or missing cell content (ControlCommandsSessionLaunch.cpp). */
bool launchFitsQueue(const SessionModel& model, Song& song, std::size_t launches, ControlResult* error);

/*! 4927: the launch presses launchCells(@a model, ..., @a scene, @a columns, @a launchable) will issue: the columns
 *  it does not skip (inside the launchable range, holding a clip). Count THESE, not the columns offered, so a sparse
 *  scene is not refused for presses it never queues. */
std::size_t launchRequestCount(const SessionModel& model, int scene, const std::vector<int>& columns, int launchable);

//! The columns a launch can take over: the grid's, but no more than the song has tracks (ControlCommandsSessionLaunch.cpp).
int launchableColumnCount(const SessionModel& model, Song& song);

//! 0.5.0 WF-064: one sub-scene as session.get_state reports it.
inline QJsonObject subSceneState(int index, const SubScene& subScene)
{
	QJsonArray tracks;
	for (const int track : subScene.tracks) { tracks.append(track); }
	return {{QStringLiteral("subscene"), index}, {QStringLiteral("name"), subScene.name},
		{QStringLiteral("scene"), subScene.scene}, {QStringLiteral("tracks"), tracks}};
}

inline QJsonArray subSceneStates(const SessionModel& model)
{
	QJsonArray out;
	for (std::size_t i = 0; i < model.subScenes().size(); ++i) { out.append(subSceneState(static_cast<int>(i), model.subScenes()[i])); }
	return out;
}

} // namespace sessioncontrol
} // namespace lmms

#endif // LMMS_CONTROL_COMMANDS_SESSION_SHARED_H
