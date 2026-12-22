/*
 * ControlCommandsTransport.cpp - the transport.* and track.* command groups.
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

#include <QJsonArray>
#include <QJsonObject>

#include "ControlEdit.h"
#include <algorithm>

#include "ControlRegistry.h"
#include "ControlTransportFrame.h"

#include "ControlReversibility.h"
#include "ControlTrackRole.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "SampleTrack.h"
#include "InputMonitor.h"
#include "MidiTakeRecorder.h"
#include "Song.h"
#include "Track.h"
#include "TrackFolder.h"
#include "EditLocks.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

void setTransportPosition(Song* song, tick_t ticks)
{
	song->setPlayPos(ticks);
	if (song->playMode() == Song::PlayMode::None)
	{
		// The stopped timeline is the transport readout, while the Song timeline
		// drives the arranger and the video window. A stopped seek moves both.
		song->setPlayPos(ticks, Song::PlayMode::Song);
	}
}

QString trackTypeName(Track::Type type)
{
	return control::trackTypeNameOf(type);
}

QJsonObject trackState(Track* track, int index)
{
	QJsonObject entry;
	entry.insert(QStringLiteral("id"), control::trackIdOf(track));
	entry.insert(QStringLiteral("index"), index);
	entry.insert(QStringLiteral("name"), track->name());
	entry.insert(QStringLiteral("type"), trackTypeName(track->type()));
	entry.insert(QStringLiteral("muted"), track->isMuted());
	entry.insert(QStringLiteral("soloed"), track->isSolo());
	control::insertSoloFields(&entry, track);  // Q050-521: solo reported apart from the mute
	entry.insert(QStringLiteral("locked"), EditLocks::instance().trackLocked(track->id()));  // Rune W2 (track.set_locked)
	// R2.1: the monitor mode, and - for an audio track that monitors - the frames its gate
	// has passed, the engine's own reading of whether the input is being heard.
	entry.insert(QStringLiteral("monitor"), monitorModeName(track->monitorMode()));
	if (const auto* sampleTrack = dynamic_cast<const SampleTrack*>(track))
	{
		entry.insert(QStringLiteral("monitor_frames"), sampleTrack->monitorHandle() != nullptr
			? static_cast<double>(sampleTrack->monitorHandle()->framesPassed()) : 0.0);
	}
	// The frozen take (freeze / bounce-in-place): whether this track plays a
	// render instead of its clips (freeze.track / freeze.region), the file, the
	// window it covers, and how many clips the freeze muted. `audio_ready` is
	// false for a take whose file has moved since it was frozen: the state is
	// still frozen but nothing sounds, and a caller must be able to see that.
	entry.insert(QStringLiteral("frozen"), track->isFrozen());
	entry.insert(QStringLiteral("frozen_audio"), track->frozenTake().path);
	entry.insert(QStringLiteral("frozen_audio_ready"), track->frozenAudioReady());
	entry.insert(QStringLiteral("frozen_start_ticks"),
		static_cast<qint64>(track->frozenTake().startTicks));
	entry.insert(QStringLiteral("frozen_end_ticks"),
		static_cast<qint64>(track->frozenTake().endTicks));
	entry.insert(QStringLiteral("frozen_muted_clips"),
		static_cast<int>(track->frozenTake().mutedClips.size()));
	if (track->frozenTakeFileMissing())
	{
		entry.insert(QStringLiteral("frozen_audio_missing"), true);
		entry.insert(QStringLiteral("frozen_recovery"), QStringLiteral("project.missing_assets then project.relink, "
			"or freeze.unfreeze (undoable)"));
	}
	// The folder relation and the visibility flag (owner items 3+20+21): the
	// parent folder's trk-<n>, empty at the container root, and whether this
	// track is part of the visible set. A folder reports its own mode, child
	// count and the two flags; folder_mode is empty for a track that is not a
	// folder.
	const TrackFolder* folder = track->type() == Track::Type::Folder
		? static_cast<const TrackFolder*>(track) : nullptr;
	entry.insert(QStringLiteral("folder"), track->parentFolder() != nullptr
		? control::trackIdOf(track->parentFolder()) : QString());
	entry.insert(QStringLiteral("visible"), track->isVisible());
	if (folder != nullptr)
	{
		entry.insert(QStringLiteral("folder_mode"), folder->isRouting()
			? QStringLiteral("routing") : QStringLiteral("group"));
		entry.insert(QStringLiteral("child_count"), folder->childCount());
		entry.insert(QStringLiteral("collapsed"), folder->isCollapsed());
		entry.insert(QStringLiteral("pinned"), folder->isPinned());
	}
	control::insertTrackRoleFields(&entry, track);  // Q050-283.2: role, and a neutral row's kept roles
	return entry;
}

} // namespace

double controlSubTickPosition(qint64 ticks, double frameOffset, double framesPerTick)
{
	if (!(framesPerTick > 0.0) || !(frameOffset > 0.0)) { return static_cast<double>(ticks); }
	// Strictly below one tick: 1 - 2^-20 of a tick is far finer than any display.
	constexpr double MaxFraction = 1.0 - 1.0 / 1048576.0;
	return static_cast<double>(ticks) + std::min(frameOffset / framesPerTick, MaxFraction);
}

QJsonObject controlTransportFrame()
{
	Song* song = Engine::getSong();
	// One published pair, not two fields read one after the other (Timeline::playHead).
	const Timeline::PlayHead head = song->getTimeline().playHead();
	const qint64 ticks = head.ticks;
	QJsonObject frame;
	frame.insert(QStringLiteral("playing"), song->isPlaying());
	frame.insert(QStringLiteral("paused"), song->isPaused());
	frame.insert(QStringLiteral("position_ticks"), ticks);
	frame.insert(QStringLiteral("position"), controlSubTickPosition(ticks, head.frameOffset,
		Engine::framesPerTick()));
	frame.insert(QStringLiteral("tempo"), song->getTempo());
	return frame;
}

void registerTransportCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.play");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("play");
		cmd.description = QStringLiteral("Start playback of the current song.");
		// Playback is audible output, so this one command refuses (typed,
		// 'requires') when the configured audio device failed to open and the
		// engine is running on the dummy device - the refusal names the backend.
		// Everything else stays usable headless: the model, render and save
		// (task #626).
		cmd.requiresDecl = QStringList{QStringLiteral("device")};
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("playing"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
		});
		cmd.handler = [](const QJsonObject&) {
			Song* song = Engine::getSong();
			song->playSong();
			QJsonObject result;
			result.insert(QStringLiteral("playing"), song->isPlaying());
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.record");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("record");
		cmd.description = QStringLiteral("Start playback in record mode - the header's Record button "
			"dispatches this: sample tracks with recording enabled capture, and automation clips "
			"armed for recording write, while it plays (Song::playAndRecord). Starting from a "
			"stopped transport only: while the song is already playing the record mode cannot be "
			"switched on mid-run, so this is refused, typed - stop first. transport.stop ends it. "
			"Audio capture on a record route is armed per track (track.set_arm) and runs on its own. "
			"Instrument tracks armed with track.set_midi_arm record the MIDI played into them alongside "
			"(Q050-054.1): 'midi_tracks' lists them, and Stop leaves their takes in the arrangement through "
			"record.midi_capture_commit - one MIDI clip per plain pass, a take lane per loop pass.");
		cmd.requiresDecl = QStringList{QStringLiteral("device")};
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("playing"), booleanProperty()},
			{QStringLiteral("recording"), booleanProperty()},
			{QStringLiteral("midi_tracks"), arrayProperty()},
		});
		cmd.handler = [](const QJsonObject&) {
			Song* song = Engine::getSong();
			if (song->isPlaying())
			{
				return ControlResult::failure(ControlErrorKind::Refused,
					QStringLiteral("the song is already playing; stop it before recording"));
			}
			song->playAndRecord();
			return ControlResult::success(QJsonObject{{QStringLiteral("playing"), song->isPlaying()},
				{QStringLiteral("recording"), song->isRecording()},
				{QStringLiteral("midi_tracks"), MidiTakeRecorder::instance()->sessionTracks()}});
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.stop");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("stop");
		cmd.description = QStringLiteral("Stop playback.");
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("playing"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
		});
		cmd.handler = [](const QJsonObject&) {
			Song* song = Engine::getSong();
			song->stop();
			QJsonObject result;
			result.insert(QStringLiteral("playing"), false);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.seek");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("seek");
		cmd.description = QStringLiteral("Move the play head to an absolute position in ticks.");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("ticks"), integerProperty(0, 0x7fffffff)}}, {QStringLiteral("ticks")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("position_ticks"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) {
			Song* song = Engine::getSong();
			const Song::PlayMode previousMode = song->playMode();
			const qint64 previous = static_cast<qint64>(song->getPlayPos().getTicks());
			const qint64 previousSong = static_cast<qint64>(song->getPlayPos(Song::PlayMode::Song).getTicks());
			const qint64 previousStopped = static_cast<qint64>(song->getPlayPos(Song::PlayMode::None).getTicks());
			const tick_t ticks = static_cast<tick_t>(args.value(QStringLiteral("ticks")).toDouble());
			// SPEC A16: the play head is engine state and not a JournallingObject,
			// so there is no object checkpoint to restore - but the inverse is a
			// bounded scalar, so it becomes ONE action step on the engine's own
			// undo stack (the same stack Ctrl+Z unwinds).
			control::addUndoStep(
				[song, previousMode, previous, previousSong, previousStopped]() {
					if (previousMode == Song::PlayMode::None)
					{
						song->setPlayPos(static_cast<tick_t>(previousStopped), Song::PlayMode::None);
						song->setPlayPos(static_cast<tick_t>(previousSong), Song::PlayMode::Song);
					}
					else
					{
						song->setPlayPos(static_cast<tick_t>(previous), previousMode);
					}
				},
				[song, ticks]() { setTransportPosition(song, ticks); });
			setTransportPosition(song, ticks);

			QJsonObject result;
			result.insert(QStringLiteral("position_ticks"), static_cast<qint64>(song->getPlayPos().getTicks()));
			QJsonObject before;
			before.insert(QStringLiteral("position_ticks"), previous);
			before.insert(QStringLiteral("song_position_ticks"), previousSong);
			before.insert(QStringLiteral("stopped_position_ticks"), previousStopped);
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"), before);
			// A stopped seek moves BOTH the stopped timeline and the Song timeline
			// (setTransportPosition above), so no single transport.seek replay can
			// restore both prior positions when they differ: it sets both to the
			// one tick it carries. The recorded action step restores each one
			// separately, so the reported inverse is control.undo - the same
			// shape ControlCommandsViewMemory.cpp reports for its list edits.
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("control.undo")},
					{QStringLiteral("args"), QJsonObject()}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"),
				QStringLiteral("action checkpoint: the play head is not a JournallingObject, so the "
					"recorded undo step calls Song::setPlayPos with each previous tick (the stopped "
					"and Song positions a stopped seek moved, or the position of the play mode the "
					"seek ran in)"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.set_tempo");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("set_tempo");
		cmd.description = QStringLiteral("Set the song tempo in BPM.");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("bpm"), integerProperty(MinTempo, MaxTempo)}}, {QStringLiteral("bpm")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("tempo"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) {
			Song* song = Engine::getSong();
			const int previous = song->getTempo();
			const int bpm = static_cast<int>(args.value(QStringLiteral("bpm")).toDouble());
			// A Song-level journal checkpoint gives the engine's own undo stack a
			// real inverse for this change (SPEC A16, ProjectJournal).
			song->addJournalCheckPoint();
			song->setTempo(bpm);

			QJsonObject result;
			result.insert(QStringLiteral("tempo"), song->getTempo());
			QJsonObject transaction;
			transaction.insert(QStringLiteral("before"), QJsonObject{{QStringLiteral("tempo"), previous}});
			transaction.insert(QStringLiteral("inverse"),
				QJsonObject{{QStringLiteral("op"), QStringLiteral("transport.set_tempo")},
					{QStringLiteral("args"), QJsonObject{{QStringLiteral("bpm"), previous}}}});
			transaction.insert(QStringLiteral("reversible"), true);
			transaction.insert(QStringLiteral("mechanism"), QStringLiteral("ProjectJournal (Song checkpoint)"));
			result.insert(QStringLiteral("__transaction"), transaction);
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("transport.get_state");
		cmd.group = QStringLiteral("transport");
		cmd.verb = QStringLiteral("get_state");
		cmd.description = QStringLiteral("Playback position and transport flags.");
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("playing"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
			{QStringLiteral("paused"), QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")}}},
			{QStringLiteral("position_ticks"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			// Q050-519: the play head between ticks - position_ticks plus the fraction of the tick played so far.
			{QStringLiteral("position"), numberProperty()},
			{QStringLiteral("tempo"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
			{QStringLiteral("master_volume"), numberProperty()},
		});
		cmd.handler = [](const QJsonObject&) {
			QJsonObject result = controlTransportFrame();
			result.insert(QStringLiteral("master_volume"), Engine::getSong()->masterVolume());
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("track.list");
		cmd.group = QStringLiteral("track");
		cmd.verb = QStringLiteral("list");
		cmd.description = QStringLiteral("Every track in the song container, with its stable trk-<n> id. "
			"The id is assigned at creation and persists in the project file. Addressing is scoped to "
			"the SONG container: a track inside a nested container (the <trackcontainer> a pattern "
			"track carries) is not reachable by id, exactly as it is not addressable by index.");
		cmd.argsSchema = objectSchema({});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("tracks"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
			{QStringLiteral("count"), QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
		});
		cmd.handler = [](const QJsonObject&) {
			QJsonArray tracks;
			const TrackContainer::TrackList& list = Engine::getSong()->tracks();
			for (int i = 0; i < static_cast<int>(list.size()); ++i)
			{
				tracks.append(trackState(list[i], i));
			}
			QJsonObject result;
			result.insert(QStringLiteral("tracks"), tracks);
			result.insert(QStringLiteral("count"), tracks.size());
			return ControlResult::success(result);
		};
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("track.get_state");
		cmd.group = QStringLiteral("track");
		cmd.verb = QStringLiteral("get_state");
		cmd.description = QStringLiteral("One track addressed by its trk-<n> id: the number the track "
			"was given at creation, which it keeps until it is deleted. A malformed id is "
			"invalid_args; a well-formed id naming no live track is not_found. The id names a song track "
			"or one of the Pattern Editor's own tracks (pattern.get_state lists those); `container` says "
			"which ('song' or 'pattern_editor') and `index` is the row in that container.");
		cmd.argsSchema = objectSchema(
			{{QStringLiteral("track"), stringProperty()}}, {QStringLiteral("track")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("id"), stringProperty()},
			{QStringLiteral("name"), stringProperty()},
			{QStringLiteral("type"), stringProperty()},
			{QStringLiteral("container"), enumProperty({QStringLiteral("song"), QStringLiteral("pattern_editor")})},
			{QStringLiteral("frozen"), booleanProperty()},
			{QStringLiteral("frozen_audio"), stringProperty()},
			{QStringLiteral("frozen_audio_ready"), booleanProperty()},
			{QStringLiteral("frozen_start_ticks"), integerProperty()},
			{QStringLiteral("frozen_end_ticks"), integerProperty()},
			{QStringLiteral("frozen_muted_clips"), integerProperty()},
			{QStringLiteral("frozen_audio_missing"), booleanProperty()},
			{QStringLiteral("frozen_recovery"), stringProperty()},
			{QStringLiteral("child_count"), numberProperty()},
			{QStringLiteral("collapsed"), booleanProperty()},
			{QStringLiteral("folder"), stringProperty()},
			{QStringLiteral("folder_mode"), stringProperty()},
			{QStringLiteral("index"), numberProperty()},
			{QStringLiteral("muted"), booleanProperty()},
			{QStringLiteral("muted_by_solo"), booleanProperty()},
			{QStringLiteral("muted_own"), booleanProperty()},
			{QStringLiteral("monitor"), enumProperty({QStringLiteral("off"), QStringLiteral("auto"), QStringLiteral("in")})},
			{QStringLiteral("monitor_frames"), numberProperty()},
			{QStringLiteral("pinned"), booleanProperty()},
			{QStringLiteral("soloed"), booleanProperty()},
			{QStringLiteral("visible"), booleanProperty()},
			{QStringLiteral("locked"), booleanProperty()},
			{QStringLiteral("role"), stringProperty()},
			{QStringLiteral("kept_roles"), arrayProperty()},
		});
		cmd.handler = [](const QJsonObject& args) {
			const QString id = args.value(QStringLiteral("track")).toString();
			// One resolver for every trk-<n> consumer: a malformed id is typed
			// invalid_args and a well-formed id that names no live track is
			// typed not_found, never a positional guess (SPEC-stable-ids.md).
			ControlResult error;
			// Rune W3: a Pattern Editor track too (pattern.get_state lists its id); `container` says which, and
			// `index` is the track's row in that container.
			bool inPatternEditor = false;
			Track* track = control::resolveSongOrPatternTrack(id, &error, &inPatternEditor);
			if (track == nullptr) { return error; }
			const TrackContainer::TrackList& list = track->trackContainer()->tracks();
			int index = -1;
			for (int i = 0; i < static_cast<int>(list.size()); ++i)
			{
				if (list[i] == track) { index = i; }
			}
			QJsonObject state = trackState(track, index);
			state.insert(QStringLiteral("container"), inPatternEditor ? QStringLiteral("pattern_editor") : QStringLiteral("song"));
			return ControlResult::success(state);
		};
		registry.registerCommand(cmd);
	}
}

} // namespace lmms
