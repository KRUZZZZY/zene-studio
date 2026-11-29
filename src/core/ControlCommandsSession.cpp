/*
 * ControlCommandsSession.cpp - the session.* (Session View) command group:
 *                              the grid, the slots and the scenes, plus the
 *                              launch engine's read-back (SPEC A11-A16,
 *                              SPEC-zene-studio A1/A2).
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

/* Why this group exists: SPEC A1 gives the Session View a data layer and a
 * scheduler on the audio path, and without a grid nothing reached either. This
 * half is the MODEL - the grid, the slots, the scenes, the quantisation and the
 * launch engine's read-back; the launch REQUESTS are in
 * ControlCommandsSessionLaunch.cpp. SessionModel is not a JournallingObject, so
 * each edit captures the whole <session> block and records ONE action
 * checkpoint that puts it back.
 */

#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "ControlCommandsSessionShared.h"
#include "ControlEdit.h"  // control::transactionPayload
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "PatternStore.h"
#include "SessionModel.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "DeprecationHelper.h"

namespace lmms
{

using namespace control;
using namespace sessioncontrol;

namespace
{

// ---------------------------------------------------------------------------
// the reversibility mechanism for a <session> block edit
// ---------------------------------------------------------------------------

// sessionBlockXml / restoreSessionBlock live in ControlCommandsSessionShared.h (0.5.0 L02: capture_to_slot uses them too).

/*! Records the edit as ONE action checkpoint on the engine's own ProjectJournal
 *  and returns the A16 transaction payload for the command's result. The step is
 *  on the journal on purpose: an agent's control.undo and a user's Ctrl+Z must be
 *  the same history, so the recorded inverse is a real undo step and not a
 *  private stack. `applies: journal` is explicit rather than implied, so the
 *  record cannot be read as naming a command that would restore it. */
QJsonObject recordSessionEdit(const QString& captured, const QJsonObject& before,
	const QString& what)
{
	// Called once the edit is made, so the block now is what a redo puts back (a step without one is a silently dropped redo).
	const QString edited = Engine::getSong() != nullptr ? sessionBlockXml(Engine::getSong()->sessionModel()) : QString();
	// Every closure resolves the Song when it RUNS, the same way the block restore does, so a
	// step never marks one Song while restoring into another. The restore marks the song too:
	// an undo leaves the same dirty state the edit set, not the flag of an undone edit.
	const auto restore = [](const QString& block) {
		Song* song = Engine::getSong();
		if (song != nullptr)
		{
			restoreSessionBlockAndSync(*song, block);  // Q050-489: and the launcher follows the grid back
			song->setModified();
		}
	};
	// The <session> block is project state the song persists, so an edit to it is an unsaved
	// change. Recorded here, on the one seam every <session> block edit already passes, because
	// SessionModel is not a JournallingObject and holds no Song back-pointer of its own: nothing
	// else marks the song.
	if (Song* song = Engine::getSong(); song != nullptr) { song->setModified(); }
	syncLauncherFrom(sessionModelOf(captured));  // Q050-489: a playing cell sounds (or stops for) what the edit left
	control::addUndoStep([restore, captured]() { restore(captured); }, [restore, edited]() { restore(edited); });
	// The inverse is the journal step just pushed: no registered command replays a
	// <session> block, so control.undo reaches it through the journal (it checks
	// inverse.applies for "command" and finds none) and the op names it (E19).
	return control::transactionPayload(before,
		QStringLiteral("control.undo"),
		QJsonObject(), true,
		QStringLiteral("ProjectJournal (action checkpoint): one control.undo or Ctrl+Z restores the "
			"captured <session> block (%1)").arg(what));
}

//! Captures the block, for a command that is about to edit it.
QString captureSession(const SessionModel& model)
{
	return sessionBlockXml(model);
}

// ---------------------------------------------------------------------------
// argument appliers - small enough that no one of them carries a command
// ---------------------------------------------------------------------------

bool applySlotReference(ClipSlot& slot, const QJsonObject& args, ControlResult* error)
{
	const QString type = args.value(QStringLiteral("type")).toString();
	if (type.isEmpty())
	{
		// No type: 'pattern' / 'source' are self-describing, and the model's
		// setters clear the other reference kind (SPEC A1 mutual exclusivity).
		if (args.contains(QStringLiteral("pattern")))
		{
			slot.setPatternReference(args.value(QStringLiteral("pattern")).toInt());
		}
		else if (args.contains(QStringLiteral("source")))
		{
			slot.setAudioReference(args.value(QStringLiteral("source")).toString());
		}
		return true;
	}
	if (type == QLatin1String("empty")) { slot.clear(); return true; }
	if (type == QLatin1String("midi"))
	{
		if (!args.contains(QStringLiteral("pattern")))
		{
			*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("type 'midi' needs 'pattern': the PatternStore id the slot references"));
			return false;
		}
		slot.setPatternReference(args.value(QStringLiteral("pattern")).toInt());
		return true;
	}
	if (type == QLatin1String("audio") && !args.value(QStringLiteral("source")).toString().isEmpty())
	{
		slot.setAudioReference(args.value(QStringLiteral("source")).toString());
		return true;
	}
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("'type' must be empty, midi or audio - and audio needs a non-empty 'source'"));
	return false;
}

// A midi reference names a PatternStore id, and that id must exist: the store is
// what a PatternTrack fills. The key choice mirrors applySlotReference (type empty
// or 'midi' reads 'pattern'); the check runs before any write, so a refusal leaves
// the grid as it was. Restored sessions are not checked here (SessionModel stays permissive).
bool checkSlotPatternExists(const QJsonObject& args, ControlResult* error)
{
	const QString type = args.value(QStringLiteral("type")).toString();
	if (!(type.isEmpty() || type == QLatin1String("midi")) || !args.contains(QStringLiteral("pattern"))) { return true; }
	const int id = args.value(QStringLiteral("pattern")).toInt();
	const int count = Engine::patternStore() != nullptr ? Engine::patternStore()->numOfPatterns() : 0;
	if (id >= 0 && id < count) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("pattern %1 is not in the PatternStore (it holds %2): add a pattern track; session.pattern_list lists the stored patterns").arg(id).arg(count));
	return false;
}

void applySlotLaunchSettings(ClipSlot& slot, const QJsonObject& args)
{
	if (args.contains(QStringLiteral("name"))) { slot.setName(args.value(QStringLiteral("name")).toString()); }
	if (args.contains(QStringLiteral("legato"))) { slot.setLegato(args.value(QStringLiteral("legato")).toBool()); }
	if (args.contains(QStringLiteral("mode"))) { slot.setLaunchMode(modeFromName(args.value(QStringLiteral("mode")).toString())); }
	if (args.contains(QStringLiteral("quantisation")))
	{
		slot.setLaunchQuantisation(quantisationFromName(args.value(QStringLiteral("quantisation")).toString()));
	}
}

//! The optional `follow_actions` argument of set_slot / set_scene: absent leaves @a chain
//! empty, present fills it; false (with @a error) when an entry is refused.
bool followActionsArg(const QJsonObject& args, int sceneCount,
	std::optional<std::vector<FollowAction>>* chain, ControlResult* error)
{
	if (!args.contains(QStringLiteral("follow_actions"))) { return true; }
	std::vector<FollowAction> parsed;
	QString reason;
	if (!followChainFromJson(args.value(QStringLiteral("follow_actions")), sceneCount, &parsed, &reason))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, reason);
		return false;
	}
	*chain = std::move(parsed);
	return true;
}

void applySlotShape(ClipSlot& slot, const QJsonObject& args)
{
	if (args.contains(QStringLiteral("loop_start"))) { slot.setLoopStart(args.value(QStringLiteral("loop_start")).toInt()); }
	if (args.contains(QStringLiteral("loop_length"))) { slot.setLoopLength(args.value(QStringLiteral("loop_length")).toInt()); }
	if (args.contains(QStringLiteral("gain_db"))) { slot.setGainDb(static_cast<float>(args.value(QStringLiteral("gain_db")).toDouble())); }
	if (args.contains(QStringLiteral("ram"))) { slot.setRamMode(args.value(QStringLiteral("ram")).toBool()); }
	if (args.contains(QStringLiteral("transpose"))) { slot.setTranspose(args.value(QStringLiteral("transpose")).toInt()); }
	if (args.contains(QStringLiteral("detune"))) { slot.setDetune(args.value(QStringLiteral("detune")).toInt()); }
	if (args.contains(QStringLiteral("warp"))) { slot.setWarp(args.value(QStringLiteral("warp")).toBool()); }
	if (args.contains(QStringLiteral("warp_bpm"))) { slot.setWarpBpm(args.value(QStringLiteral("warp_bpm")).toDouble()); }
}

} // namespace

// ---------------------------------------------------------------------------
// the commands
// ---------------------------------------------------------------------------

//! session.set_scene's tempo and time-signature fields: a value switches its override on; the
//! `*_override` flags (engine audit E37) switch it on or off, applied last.
void applySceneOverrides(Scene& sceneModel, const QJsonObject& args)
{
	if (args.contains(QStringLiteral("tempo")))
	{
		sceneModel.setTempo(args.value(QStringLiteral("tempo")).toDouble());
		sceneModel.setTempoEnabled(true);
	}
	if (args.contains(QStringLiteral("timesig_numerator")))
	{
		sceneModel.setTimeSigNumerator(args.value(QStringLiteral("timesig_numerator")).toInt());
		sceneModel.setTimeSigEnabled(true);
	}
	if (args.contains(QStringLiteral("timesig_denominator")))
	{
		sceneModel.setTimeSigDenominator(args.value(QStringLiteral("timesig_denominator")).toInt());
		sceneModel.setTimeSigEnabled(true);
	}
	// Engine audit E37: an override, once set, can be switched off again (it used to be
	// one-way: only `true` was ever written). Applied last, so {tempo, tempo_override:false}
	// stores the value and leaves it inactive.
	if (args.contains(QStringLiteral("tempo_override")))
	{
		sceneModel.setTempoEnabled(args.value(QStringLiteral("tempo_override")).toBool());
	}
	if (args.contains(QStringLiteral("timesig_override")))
	{
		sceneModel.setTimeSigEnabled(args.value(QStringLiteral("timesig_override")).toBool());
	}
}

void registerSessionGetState(ControlRegistry& registry)
{
	ControlCommand state;
	state.id = QStringLiteral("session.get_state");
	state.group = QStringLiteral("session");
	state.verb = QStringLiteral("get_state");
	state.description = QStringLiteral("The Session View: grid dimensions, the global launch "
		"quantisation, every non-empty clip slot with its launch settings, every scene override, "
		"and the launch engine's read-back (completed launches, the grid line the newest starts "
		"fired on, how many clips started on that one line), `columns`: every column that is "
		"launching, playing or stopping and the scene it is on, and `subscenes`: each sub-scene "
		"{subscene, name, scene, tracks} (session.subscene_create).");
	state.argsSchema = objectSchema();
	state.resultSchema = objectSchema({
		{QStringLiteral("grid"), objectProperty()},
		{QStringLiteral("quantisation"), stringProperty()},
		{QStringLiteral("slots"), arrayProperty()},
		{QStringLiteral("scenes"), arrayProperty()},
		{QStringLiteral("launch"), objectProperty()},
		{QStringLiteral("columns"), arrayProperty()},
		{QStringLiteral("subscenes"), arrayProperty()},
	});
	state.mutating = false;
	state.handler = [](const QJsonObject&) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const QJsonArray cells = clipSlots(*model);
		QJsonObject grid = gridState(*model, cells);
		Song* song = Engine::getSong();
		grid.insert(QStringLiteral("song_tracks"),
			static_cast<int>(song->tracks().size()));
		QJsonObject result;
		result.insert(QStringLiteral("grid"), grid);
		result.insert(QStringLiteral("quantisation"),
			quantisationName(model->globalLaunchQuantisation()));
		result.insert(QStringLiteral("slots"), cells);
		result.insert(QStringLiteral("scenes"), sceneStates(*model));
		result.insert(QStringLiteral("launch"), launchState(*song, song->sessionScheduler()));
		// R5.3: every column that is not idle - its phase and the scene it is on, the
		// engine's published reading (up to one audio period old).
		QJsonArray columns;
		for (int track = 0; track < SessionScheduler::PublishedColumns; ++track)
		{
			const SessionScheduler::ColumnState column = song->sessionScheduler().columnState(track);
			if (column.phase == SlotPhase::Idle) { continue; }
			columns.append(QJsonObject{{QStringLiteral("track"), track},
				{QStringLiteral("scene"), column.scene},
				{QStringLiteral("phase"), column.phase == SlotPhase::Playing ? QStringLiteral("playing")
					: column.phase == SlotPhase::LaunchPending ? QStringLiteral("launching")
					: QStringLiteral("stopping")}});
		}
		result.insert(QStringLiteral("columns"), columns);
		result.insert(QStringLiteral("subscenes"), subSceneStates(*model));  // 0.5.0 WF-064
		return ControlResult::success(result);
	};
	registry.registerCommand(state);
}


void registerSessionSetGrid(ControlRegistry& registry)
{
	ControlCommand grid;
	grid.id = QStringLiteral("session.set_grid");
	grid.group = QStringLiteral("session");
	grid.verb = QStringLiteral("set_grid");
	grid.description = QStringLiteral("Resize the Session View grid (column = a song track, "
		"row = a scene). Existing cells keep their content and position; new cells are empty; a playing "
		"cell the grid no longer holds stops. Reversible through the ProjectJournal (action checkpoint on the <session> block).");
	grid.argsSchema = objectSchema({
		{QStringLiteral("tracks"), integerProperty(0, 256)},
		{QStringLiteral("scenes"), integerProperty(0, 512)},
	}, {QStringLiteral("tracks"), QStringLiteral("scenes")});
	grid.resultSchema = objectSchema({
		{QStringLiteral("grid"), objectProperty()},
	});
	grid.mutating = true;
	grid.handler = [](const QJsonObject& args) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		model->setTrackCount(args.value(QStringLiteral("tracks")).toInt());
		model->setSceneCount(args.value(QStringLiteral("scenes")).toInt());
		QJsonObject result;
		result.insert(QStringLiteral("grid"), gridState(*model, clipSlots(*model)));
		result.insert(QStringLiteral("__transaction"),
			recordSessionEdit(captured, before, QStringLiteral("the previous grid dimensions")));
		return ControlResult::success(result);
	};
	registry.registerCommand(grid);
}


void registerSessionSetQuantisation(ControlRegistry& registry)
{
	ControlCommand quantisation;
	quantisation.id = QStringLiteral("session.set_quantisation");
	quantisation.group = QStringLiteral("session");
	quantisation.verb = QStringLiteral("set_quantisation");
	quantisation.description = QStringLiteral("Set the session's global launch quantisation - the "
		"grid line every slot whose own quantisation is 'global' waits for. Reversible through the "
		"ProjectJournal (action checkpoint on the <session> block).");
	quantisation.argsSchema = objectSchema({
		{QStringLiteral("quantisation"), enumProperty(quantisationNames())},
	}, {QStringLiteral("quantisation")});
	quantisation.resultSchema = objectSchema({
		{QStringLiteral("quantisation"), stringProperty()},
	});
	quantisation.mutating = true;
	quantisation.handler = [](const QJsonObject& args) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		model->setGlobalLaunchQuantisation(
			quantisationFromName(args.value(QStringLiteral("quantisation")).toString()));
		QJsonObject result;
		result.insert(QStringLiteral("quantisation"),
			quantisationName(model->globalLaunchQuantisation()));
		result.insert(QStringLiteral("__transaction"), recordSessionEdit(captured, before,
			QStringLiteral("the previous global launch quantisation")));
		return ControlResult::success(result);
	};
	registry.registerCommand(quantisation);
}


//! A scene's `color` argument: empty (clears it) or a colour name; false, with @a error, otherwise.
bool sceneColorValid(const QJsonObject& args, ControlResult* error)
{
	const QString color = args.value(QStringLiteral("color")).toString();
	if (color.isEmpty() || isValidColorName(color)) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'%1' is not a colour (\"#rrggbb\")").arg(color));
	return false;
}

//! A scene's `tempo` argument: a tempo override is a Song tempo, so it takes the engine's own range
//! (Song.h MinTempo..MaxTempo). Outside it, or not a number, false with @a error - before anything is
//! written. The project load does not apply this: a saved value is read back as it was stored.
bool sceneTempoValid(const QJsonObject& args, ControlResult* error)
{
	if (!args.contains(QStringLiteral("tempo"))) { return true; }
	const double tempo = args.value(QStringLiteral("tempo")).toDouble();
	if (tempo >= static_cast<double>(MinTempo) && tempo <= static_cast<double>(MaxTempo)) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("tempo %1 is outside the engine's %2..%3 BPM")
		.arg(tempo).arg(static_cast<double>(MinTempo)).arg(static_cast<double>(MaxTempo)));
	return false;
}

//! The Session View's BPM bound for a clip's warp tempo: the project reader keeps only a finite
//! value in (0, MaxWarpBpm] and falls back to the field's default outside it
//! (sessionSerialization::bpmAttribute, SessionModelPrivate.h). Spelled here rather than shared, as
//! FollowActionEditor.cpp spells the grid's MaxScenes - the two ends are pinned by their own tests.
constexpr double MaxWarpBpm = 4096.0;

//! A cell's `warp_bpm` argument: the tempo the clip was recorded at, which the bake divides by
//! (SessionAudioBake.cpp: warpSpeed = tempo / warpBpm). It used to be written through unchecked, so
//! nan or 1e30 reached that ratio and 0 or a negative silently switched warping off; and because the
//! reader keeps only (0, 4096], a stored 1e30 also came back as a different clip after a reload.
//! False, with @a error, for a value the reader would replace - before anything is captured or
//! written, as sceneTempoValid does for a scene's tempo.
bool slotWarpBpmValid(const QJsonObject& args, ControlResult* error)
{
	if (!args.contains(QStringLiteral("warp_bpm"))) { return true; }
	const double bpm = args.value(QStringLiteral("warp_bpm")).toDouble();
	if (std::isfinite(bpm) && bpm > 0.0 && bpm <= MaxWarpBpm) { return true; }
	*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("warp_bpm %1 is not a clip tempo: it must be finite and in (0, %2] BPM")
			.arg(bpm).arg(MaxWarpBpm));
	return false;
}

//! session.set_scene's writes: the follow chain, the name, the overrides, the colour - each only if supplied.
void applySceneEdits(Scene& scene, const QJsonObject& args, const std::optional<std::vector<FollowAction>>& chain)
{
	if (chain) { scene.setFollowActions(*chain); }
	if (args.contains(QStringLiteral("name"))) { scene.setName(args.value(QStringLiteral("name")).toString()); }
	applySceneOverrides(scene, args);
	if (args.contains(QStringLiteral("color")))
	{
		const QString color = args.value(QStringLiteral("color")).toString();
		scene.setColor(color.isEmpty() ? color : QColor(color).name());
	}
}

void registerSessionSetScene(ControlRegistry& registry)
{
	ControlCommand scene;
	scene.id = QStringLiteral("session.set_scene");
	scene.group = QStringLiteral("session");
	scene.verb = QStringLiteral("set_scene");
	scene.description = QStringLiteral("Set one scene's name and/or its tempo and time-signature "
		"overrides; a field that is supplied is written and its override switched on, a field that "
		"is not is left alone; `tempo_override` / `timesig_override` switch an override on or off "
		"(false keeps the stored value, inactive); `color` (\"#rrggbb\", empty clears it) colours the scene. `follow_actions` replaces the scene's own Follow Action chain ([] "
		"clears it); session.scene_follow_set arms it. Reversible through the ProjectJournal "
		"(action checkpoint).");
	scene.argsSchema = objectSchema({
		{QStringLiteral("scene"), integerProperty(0, 511)},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("tempo"), numberProperty()},
		{QStringLiteral("timesig_numerator"), integerProperty(1, 64)},
		{QStringLiteral("timesig_denominator"), integerProperty(1, 64)},
		{QStringLiteral("tempo_override"), booleanProperty()},
		{QStringLiteral("timesig_override"), booleanProperty()},
		{QStringLiteral("follow_actions"), arrayProperty()},
		{QStringLiteral("color"), stringProperty()},
	}, {QStringLiteral("scene")});
	scene.resultSchema = objectSchema({
		{QStringLiteral("scene"), objectProperty()},
	});
	scene.mutating = true;
	scene.handler = [](const QJsonObject& args) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const int index = args.value(QStringLiteral("scene")).toInt();
		if (index < 0 || index >= model->sceneCount())
		{
			return ControlResult::failure(ControlErrorKind::InvalidArgs,
				QStringLiteral("scene %1 is outside the grid's %2 scenes; session.set_grid resizes it")
					.arg(index).arg(model->sceneCount()));
		}
		std::optional<std::vector<FollowAction>> chain;
		if (!followActionsArg(args, model->sceneCount(), &chain, &error)) { return error; }
		if (!sceneColorValid(args, &error)) { return error; }
		if (!sceneTempoValid(args, &error)) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		Scene& sceneModel = model->scene(index);
		applySceneEdits(sceneModel, args, chain);
		QJsonObject result;
		result.insert(QStringLiteral("scene"), sceneState(index, sceneModel));
		result.insert(QStringLiteral("__transaction"),
			recordSessionEdit(captured, before, QStringLiteral("the previous scene settings")));
		return ControlResult::success(result);
	};
	registry.registerCommand(scene);
}


void registerSessionSetSlot(ControlRegistry& registry)
{
	ControlCommand slot;
	slot.id = QStringLiteral("session.set_slot");
	slot.group = QStringLiteral("session");
	slot.verb = QStringLiteral("set_slot");
	slot.description = QStringLiteral("Define one grid cell: a MIDI clip ('type':'midi' + "
		"'pattern'), an audio clip ('type':'audio' + 'source'), or empty ('type':'empty'); plus its "
		"launch mode, launch quantisation and playback settings, and `follow_actions`, the cell's "
		"persisted Follow Action chain ([] clears it; session.follow_set arms it). Only the fields "
		"supplied are written; a playing cell sounds its new content at once, and one emptied stops. Reversible through the ProjectJournal (action checkpoint on the <session> block).");
	slot.argsSchema = objectSchema({
		{QStringLiteral("track"), integerProperty(0, 255)},
		{QStringLiteral("scene"), integerProperty(0, 511)},
		{QStringLiteral("type"), enumProperty(slotTypeNames())},
		{QStringLiteral("pattern"), integerProperty(0, 0x7fffffff)},
		{QStringLiteral("source"), stringProperty()},
		{QStringLiteral("name"), stringProperty()},
		{QStringLiteral("mode"), enumProperty(modeNames())},
		{QStringLiteral("quantisation"), enumProperty(perClipQuantisationNames())},
		{QStringLiteral("legato"), booleanProperty()},
		{QStringLiteral("loop_start"), integerProperty(0, 0x7fffffff)},
		{QStringLiteral("loop_length"), integerProperty(0, 0x7fffffff)},
		{QStringLiteral("gain_db"), numberProperty()},
		{QStringLiteral("transpose"), integerProperty(-128, 128)},
		{QStringLiteral("detune"), integerProperty(-1200, 1200)},
		{QStringLiteral("warp"), booleanProperty()},
		{QStringLiteral("warp_bpm"), numberProperty()},
		{QStringLiteral("ram"), booleanProperty()},
		{QStringLiteral("follow_actions"), arrayProperty()},
	}, {QStringLiteral("track"), QStringLiteral("scene")});
	slot.resultSchema = objectSchema({
		{QStringLiteral("slot"), objectProperty()},
	});
	slot.mutating = true;
	slot.handler = [](const QJsonObject& args) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const int track = args.value(QStringLiteral("track")).toInt();
		const int scene = args.value(QStringLiteral("scene")).toInt();
		if (!gridContains(*model, track, scene, &error)) { return error; }
		if (!checkSlotPatternExists(args, &error)) { return error; }
		if (!slotWarpBpmValid(args, &error)) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		// Parsed BEFORE anything is written, so a refused chain leaves the slot as it was.
		std::optional<std::vector<FollowAction>> chain;
		if (!followActionsArg(args, model->sceneCount(), &chain, &error)) { return error; }
		ClipSlot& target = model->slot(track, scene);
		if (!applySlotReference(target, args, &error)) { return error; }
		applySlotLaunchSettings(target, args);
		applySlotShape(target, args);
		if (chain) { target.setFollowActions(*chain); }
		QJsonObject result;
		result.insert(QStringLiteral("slot"), clipSlotState(track, scene, target));
		result.insert(QStringLiteral("__transaction"), recordSessionEdit(captured, before,
			QStringLiteral("the previous content of slot (%1, %2)").arg(track).arg(scene)));
		return ControlResult::success(result);
	};
	registry.registerCommand(slot);
}


void registerSessionClearSlot(ControlRegistry& registry)
{
	ControlCommand clearSlot;
	clearSlot.id = QStringLiteral("session.clear_slot");
	clearSlot.group = QStringLiteral("session");
	clearSlot.verb = QStringLiteral("clear_slot");
	clearSlot.description = QStringLiteral("Empty one grid cell, whatever it held; if it is playing or "
		"queued it stops, as session.stop_slot stops it. Undo puts the clip back without launching it. Reversible "
		"through the ProjectJournal (action checkpoint on the <session> block).");
	clearSlot.argsSchema = objectSchema({
		{QStringLiteral("track"), integerProperty(0, 255)},
		{QStringLiteral("scene"), integerProperty(0, 511)},
	}, {QStringLiteral("track"), QStringLiteral("scene")});
	clearSlot.resultSchema = objectSchema({
		{QStringLiteral("slot"), objectProperty()},
	});
	clearSlot.mutating = true;
	clearSlot.handler = [](const QJsonObject& args) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const int track = args.value(QStringLiteral("track")).toInt();
		const int scene = args.value(QStringLiteral("scene")).toInt();
		if (!gridContains(*model, track, scene, &error)) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		ClipSlot& target = model->slot(track, scene);
		target.clear();
		QJsonObject result;
		result.insert(QStringLiteral("slot"), clipSlotState(track, scene, target));
		result.insert(QStringLiteral("__transaction"), recordSessionEdit(captured, before,
			QStringLiteral("the previous content of slot (%1, %2)").arg(track).arg(scene)));
		return ControlResult::success(result);
	};
	registry.registerCommand(clearSlot);
}


void registerSessionClear(ControlRegistry& registry)
{
	ControlCommand clear;
	clear.id = QStringLiteral("session.clear");
	clear.group = QStringLiteral("session");
	clear.verb = QStringLiteral("clear");
	clear.description = QStringLiteral("Empty the whole Session View: no grid, no slot, no scene "
		"override, default quantisation; every playing cell stops. A project that never used the session then re-saves "
		"byte-identically (the <session> block is dropped). Reversible through the ProjectJournal.");
	clear.argsSchema = objectSchema();
	clear.resultSchema = objectSchema({
		{QStringLiteral("grid"), objectProperty()},
	});
	clear.mutating = true;
	clear.handler = [](const QJsonObject&) {
		ControlResult error;
		SessionModel* model = sessionModelOrNull(&error);
		if (model == nullptr) { return error; }
		const QString captured = captureSession(*model);
		const QJsonObject before = gridState(*model, clipSlots(*model));
		model->clear();
		QJsonObject result;
		result.insert(QStringLiteral("grid"), gridState(*model, clipSlots(*model)));
		result.insert(QStringLiteral("__transaction"), recordSessionEdit(captured, before,
			QStringLiteral("the whole grid")));
		return ControlResult::success(result);
	};
	registry.registerCommand(clear);
}


/*! The model half of the group, in one place so the two halves read the same
 *  way (see ControlCommandsSessionLaunch.cpp for the other). One function per
 *  command, like every other group in this tree: a single registrar carrying
 *  seven commands' conditions measures CCN 17 and cannot be reviewed. */
void registerSessionCommands(ControlRegistry& registry)
{
	registerSessionGetState(registry);
	registerSessionSetGrid(registry);
	registerSessionSetQuantisation(registry);
	registerSessionSetScene(registry);
	registerSessionSetSlot(registry);
	registerSessionClearSlot(registry);
	registerSessionClear(registry);
}

} // namespace lmms
