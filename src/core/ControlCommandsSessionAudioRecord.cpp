/*
 * ControlCommandsSessionAudioRecord.cpp - session.record_slot / _status / _land: record AUDIO into a
 *                                         launcher cell (0.5.0 L02, WF-055)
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

/*! The MIDI half of WF-055 is session.capture_to_slot (what was played goes into a new pattern). This is the
 *  AUDIO half, and it records FORWARD, the way a launcher records: session.record_slot arms an empty cell on
 *  an audio (sample) track's column and launches it, so the take starts on the launch quantisation's grid
 *  line; it ends on the cell's quantised stop (session.stop_slot) or after 'bars'; session.record_slot_land
 *  writes the take to a 24-bit WAV and makes it the cell's audio clip - one undo step. Arming and the
 *  recording itself are not project edits (a launch is not one); landing is. The engine half is
 *  include/SessionAudioRecorder.h; docs/SESSION-AUDIO-RECORD.md is the design record. */

#include <memory>
#include <vector>

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QString>

#include "AudioEngine.h"
#include "ControlCommandsSessionShared.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "MidiClient.h"
#include "MidiClock.h"
#include "RetroAudioCapture.h"
#include "SampleBuffer.h"
#include "SampleTrack.h"
#include "SessionAudioRecorder.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "TakeRecorder.h"

namespace lmms
{

using namespace control;
using namespace sessioncontrol;

namespace
{

QString stateName(SessionAudioRecorder::State state)
{
	switch (state)
	{
		case SessionAudioRecorder::State::Armed: return QStringLiteral("armed");
		case SessionAudioRecorder::State::Recording: return QStringLiteral("recording");
		case SessionAudioRecorder::State::Finishing: return QStringLiteral("finishing");
		case SessionAudioRecorder::State::Done: return QStringLiteral("done");
		case SessionAudioRecorder::State::Idle: break;
	}
	return QStringLiteral("idle");
}

//! @a body run while no period renders: what cancel() needs (include/SessionAudioRecorder.h).
template <typename Body>
void withEngineHeld(Body body)
{
	AudioEngine* engine = Engine::audioEngine();
	if (engine != nullptr) { engine->requestChangeInModel(); }
	body();
	if (engine != nullptr) { engine->doneChangeInModel(); }
}

//! What the MIDI clock master has told the external device for the capture span (Q050-277).
QJsonObject clockSpanState()
{
	const MidiClock::CaptureReport span = MidiClock::instance()->captureReport();
	return {{QStringLiteral("active"), span.active}, {QStringLiteral("start_tick"), static_cast<double>(span.startTick)},
		{QStringLiteral("stop_tick"), static_cast<double>(span.stopTick)}, {QStringLiteral("length_ticks"), static_cast<double>(span.lengthTicks)},
		{QStringLiteral("pulses"), static_cast<double>(span.pulses)}, {QStringLiteral("starts"), static_cast<double>(span.starts)},
		{QStringLiteral("stops"), static_cast<double>(span.stops)}, {QStringLiteral("refused"), static_cast<double>(span.refused)}};
}

QJsonObject recorderState(const SessionAudioRecorder& recorder)
{
	const double rate = recorder.sampleRate() > 0 ? static_cast<double>(recorder.sampleRate()) : 1.0;
	return {{QStringLiteral("state"), stateName(recorder.state())}, {QStringLiteral("track"), recorder.track()},
		{QStringLiteral("scene"), recorder.scene()}, {QStringLiteral("start_tick"), static_cast<double>(recorder.startTick())},
		{QStringLiteral("frames"), static_cast<double>(recorder.framesRecorded())},
		{QStringLiteral("target_frames"), static_cast<double>(recorder.targetFrames())},
		{QStringLiteral("seconds"), static_cast<double>(recorder.framesRecorded()) / rate},
		{QStringLiteral("dropped"), static_cast<double>(recorder.framesDropped())},
		{QStringLiteral("sample_rate"), static_cast<int>(recorder.sampleRate())},
		{QStringLiteral("latency_frames"), static_cast<int>(recorder.latencyFrames())},
		{QStringLiteral("clock_sync"), recorder.syncsClock()}, {QStringLiteral("clock"), clockSpanState()}};
}

//! Why cell (@a track, @a scene) cannot take a recording, or an empty string.
QString recordableProblem(const SessionModel& model, Song& song, int track, int scene)
{
	if (track >= static_cast<int>(song.tracks().size()))
	{
		return QStringLiteral("column %1 has no song track: a cell records through the song track at its column's position, "
			"and this song has %2").arg(track).arg(song.tracks().size());
	}
	if (dynamic_cast<SampleTrack*>(song.tracks()[static_cast<std::size_t>(track)]) == nullptr)
	{
		return QStringLiteral("column %1's track is not an audio (sample) track: audio records into a sample track's "
			"cells (session.capture_to_slot records what an instrument played)").arg(track);
	}
	if (!model.slot(track, scene).isEmpty())
	{
		return QStringLiteral("cell (track %1, scene %2) already holds a clip: record into an empty cell, or clear this one "
			"first (session.clear_slot)").arg(track).arg(scene);
	}
	return QString();
}

//! Drops the take in hand, whichever cell it is for, and stops that cell if it was launched for it.
ControlResult cancelRecording(Song& song)
{
	SessionScheduler& scheduler = song.sessionScheduler();
	SessionAudioRecorder& recorder = scheduler.audioRecorder();
	const int track = recorder.track();
	const int scene = recorder.scene();
	auto before = SessionAudioRecorder::State::Idle;
	// BUG 4: the stop is queued BEFORE the take is dropped, under the same hold, and a refused stop is not ignored.
	// Dropping first would throw the take away and leave its cell playing with the command reporting success; the
	// refusal leaves both in hand, and a retry (once the audio thread has drained the queue) cancels as usual.
	bool stopQueued = true;
	withEngineHeld([&]
	{
		before = recorder.state();
		// Finishing captures the remaining input after the cell has stopped.
		const bool stopsCell = before == SessionAudioRecorder::State::Armed
			|| before == SessionAudioRecorder::State::Recording;
		stopQueued = !stopsCell || scheduler.requestStop(track, scene, LaunchMode::Trigger, LaunchQuantisation::None);
		if (stopQueued) { recorder.cancel(); }
	});
	if (!stopQueued)
	{
		return ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("the stop queue is full: cell (track %1, scene "
			"%2) would keep playing, so nothing was cancelled and the take (still %3) is in hand: cancel again once the "
			"engine has drained it").arg(track).arg(scene).arg(stateName(before)));
	}
	QJsonObject result = recorderState(recorder);
	result.insert(QStringLiteral("cancelled"), before != SessionAudioRecorder::State::Idle);
	return ControlResult::success(result);
}

//! The take's length from 'bars' or 'steps' (a sixteenth note: MIDI Clock's own beat), in ticks; 0 with neither.
//! Fills @a unit with "bars", "steps" or "none". Both at once is a refusal (@a error).
tick_t lengthTicksOf(const Song& song, const QJsonObject& args, QString* unit, ControlResult* error)
{
	const bool hasBars = args.contains(QStringLiteral("bars"));
	const bool hasSteps = args.contains(QStringLiteral("steps"));
	if (hasBars && hasSteps)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("give the take's length as 'bars' or as 'steps' (sixteenth notes), not both"));
		return 0;
	}
	*unit = hasBars ? QStringLiteral("bars") : hasSteps ? QStringLiteral("steps") : QStringLiteral("none");
	if (hasBars) { return static_cast<tick_t>(args.value(QStringLiteral("bars")).toInt(0)) * song.ticksPerBar(); }
	if (hasSteps) { return static_cast<tick_t>(args.value(QStringLiteral("steps")).toInt(0)) * TicksPerMidiBeat; }
	return 0;
}

//! Why the MIDI clock cannot start and stop an external device for a take, or an empty string.
QString clockSyncProblem()
{
	MidiClock* clock = MidiClock::instance();
	if (!clock->masterEnabled())
	{
		return QStringLiteral("'clock_sync' needs the MIDI clock master on: set it with clock.master_set (enabled: true, and the "
			"'port' of the external synth), then record again");
	}
	if (!clock->masterPortReady())
	{
		// Two different reasons, told apart rather than folded into one: a client with no output device (the engine's
		// dummy) cannot be fixed by naming a port, and telling the caller to name one would send it round in circles.
		AudioEngine* audio = Engine::audioEngine();
		MidiClient* client = audio != nullptr ? audio->midiClient() : nullptr;
		if (client != nullptr && !client->hasOutputDevice())
		{
			return QStringLiteral("'clock_sync': this instance has no MIDI output device - the engine's MIDI client is the "
				"dummy one, whose output is discarded - so START and STOP would reach nobody. Choose a real MIDI client "
				"(settings.set audioengine/mididev; midi.device_list reports the one running) and name the external "
				"synth's port with clock.master_set 'port', then record again");
		}
		return QStringLiteral("'clock_sync': the MIDI clock master has no destination subscribed, so START and STOP would reach "
			"nobody: name the external synth's port with clock.master_set 'port'");
	}
	return QString();
}

ControlResult armAndLaunch(SessionModel& model, Song& song, int track, int scene, const QJsonObject& args)
{
	SessionScheduler& scheduler = song.sessionScheduler();
	SessionAudioRecorder& recorder = scheduler.audioRecorder();
	if (recorder.state() != SessionAudioRecorder::State::Idle)
	{
		return ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("a take is already in hand (%1, cell track %2 scene "
			"%3): land it (session.record_slot_land) or cancel it (session.record_slot cancel:true)")
			.arg(stateName(recorder.state())).arg(recorder.track()).arg(recorder.scene()));
	}
	ControlResult error;
	QString unit;
	const tick_t length = lengthTicksOf(song, args, &unit, &error);
	if (!error.ok) { return error; }
	const bool syncClock = args.value(QStringLiteral("clock_sync")).toBool();
	if (syncClock)
	{
		const QString problem = clockSyncProblem();
		if (!problem.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, problem); }
	}
	// 4927: the whole grid's content plus the launch must fit the bounded queue BEFORE the take is armed or anything
	// is published. The model thread is the queue's only producer, so room seen now is room for every push below;
	// without this a partly dropped publish still ended in a successful launch against incomplete content.
	if (!launchFitsQueue(model, song, 1, &error)) { return error; }
	AudioEngine* engine = Engine::audioEngine();
	recorder.arm(track, scene, length, engine->inputSampleRate(), engine->recordingLatencyFrames(), syncClock);
	const LaunchRequest request = launchRequestOf(model, model.slot(track, scene), args);
	const SessionClockContext ctx = clockOf(song);
	publishSessionSlotContent(scheduler, model);  // what launch_slot does first: a cleared cell renders nothing stale
	if (!scheduler.requestLaunch(track, scene, LaunchMode::Trigger, request.quantisation))
	{
		withEngineHeld([&recorder] { recorder.cancel(); });
		return ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("the launch queue is full; nothing was armed"));
	}
	QJsonObject result = recorderState(recorder);
	result.insert(QStringLiteral("quantisation"), quantisationName(request.quantisation));
	result.insert(QStringLiteral("scheduled_tick"), static_cast<int>(launchTickAt(request.quantisation, ctx)));
	result.insert(QStringLiteral("length_ticks"), static_cast<int>(length));
	result.insert(QStringLiteral("length_unit"), unit);
	return ControlResult::success(result);
}

ControlResult recordSlot(const QJsonObject& args)
{
	ControlResult error;
	SessionModel* model = sessionModelOrNull(&error);
	if (model == nullptr) { return error; }
	Song& song = *Engine::getSong();
	const int track = args.value(QStringLiteral("track")).toInt();
	const int scene = args.value(QStringLiteral("scene")).toInt();
	if (!gridContains(*model, track, scene, &error)) { return error; }
	if (args.value(QStringLiteral("cancel")).toBool()) { return cancelRecording(song); }
	const QString problem = recordableProblem(*model, song, track, scene);
	if (!problem.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, problem); }
	return armAndLaunch(*model, song, track, scene, args);
}

//! The take's path: @a file (absolute) or a new take in the user's Recordings folder; empty with @a error.
QString takePathOf(const QJsonObject& args, ControlResult* error)
{
	const QString file = args.value(QStringLiteral("file")).toString();
	if (!file.isEmpty() && !QFileInfo(file).isAbsolute())
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'file' must be absolute: the cell names the take by this path in the project"));
		return QString();
	}
	const QString path = file.isEmpty() ? TakeRecorder::defaultTakePath() : file;
	if (!QDir().mkpath(QFileInfo(path).absolutePath()))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the take's folder %1 cannot be made").arg(QFileInfo(path).absolutePath()));
		return QString();
	}
	return path;
}

//! What one landing put into the cell, and what its undo puts back.
struct Landed
{
	int track = 0;
	int scene = 0;
	QString path;
	QString name;
	QString session;  //!< the <session> block before
};

void applyLanded(const Landed& landed)
{
	const SessionModel before = Engine::getSong()->sessionModel();
	ClipSlot& slot = Engine::getSong()->sessionModel().slot(landed.track, landed.scene);
	slot.setAudioReference(landed.path);
	slot.setName(landed.name);
	syncLauncherFrom(before);  // Q050-489: the launcher hears the landed take (and its undo stops it)
}

ControlResult writeAndLand(SessionModel& model, SessionAudioRecorder& recorder, const QString& path, const QString& name)
{
	auto landed = std::make_shared<Landed>(Landed{recorder.track(), recorder.scene(), path, name, sessionBlockXml(model)});
	const int rate = static_cast<int>(recorder.sampleRate());
	const tick_t start = recorder.startTick();
	// The take is peeked, not given up: a failed write must leave it in hand for a retry (BUG 10).
	const std::shared_ptr<const SampleBuffer> take = recorder.finishedTake();
	if (take == nullptr || take->size() == 0)
	{
		recorder.takeFinished();  // no frames can never land: give the recorder up so another take can start
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the take holds no audio (the cell stopped "
			"on the line it started on): nothing was landed"));
	}
	const std::vector<SampleFrame> frames(take->data(), take->data() + take->size());
	std::uint64_t written = 0;
	QString why;
	if (!writeRetroAudioTake(path, frames, rate, &written, &why))
	{
		// Nothing was landed and the take is still in the recorder (Done): the destination can be fixed and
		// the same take landed again. It is given up below only once the WAV is on disk.
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("the take could not be written: %1; "
			"nothing was landed and the take stays in hand: fix the destination and land again").arg(why));
	}
	recorder.takeFinished();  // the WAV is on disk: the take is safe to give up now
	applyLanded(*landed);
	addUndoStep([landed] { restoreSessionBlockAndSync(*Engine::getSong(), landed->session); },
		[landed] { applyLanded(*landed); });
	Engine::getSong()->setModified();
	QJsonObject result{{QStringLiteral("slot"), clipSlotState(landed->track, landed->scene, model.slot(landed->track, landed->scene))},
		{QStringLiteral("file"), path}, {QStringLiteral("frames"), static_cast<double>(written)},
		{QStringLiteral("seconds"), static_cast<double>(written) / std::max(1, rate)},
		{QStringLiteral("sample_rate"), rate}, {QStringLiteral("start_tick"), static_cast<double>(start)}};
	result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("track"), landed->track},
		{QStringLiteral("scene"), landed->scene}}, QStringLiteral("control.undo"), {}, true, QStringLiteral("action checkpoint: "
		"the recorded undo step restores the <session> block (the take's WAV stays on disk); its redo points the cell at it again")));
	return ControlResult::success(result);
}

ControlResult landSlot(const QJsonObject& args)
{
	ControlResult error;
	SessionModel* model = sessionModelOrNull(&error);
	if (model == nullptr) { return error; }
	SessionAudioRecorder& recorder = Engine::getSong()->sessionScheduler().audioRecorder();
	if (recorder.state() != SessionAudioRecorder::State::Done)
	{
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("there is no finished take to land (the "
			"recorder is %1): session.record_slot records one, and it is finished once its cell has stopped")
			.arg(stateName(recorder.state())));
	}
	if (!gridContains(*model, recorder.track(), recorder.scene(), &error)) { return error; }
	if (!model->slot(recorder.track(), recorder.scene()).isEmpty())
	{
		// Checked before writeAndLand: a filled cell is refused before the take is written at all, so the
		// refusal leaves no WAV behind and the take stays in hand for a landing once the cell is cleared.
		return ControlResult::failure(ControlErrorKind::Refused, QStringLiteral("cell (track %1, scene %2) holds a clip now: it was "
			"filled while the take recorded, and landing would overwrite it. Nothing was landed and the take stays in hand: clear "
			"the cell (session.clear_slot) and land again, or drop the take (session.record_slot 'cancel': true)")
			.arg(recorder.track()).arg(recorder.scene()));
	}
	const QString path = takePathOf(args, &error);
	if (path.isEmpty()) { return error; }
	const QString name = args.value(QStringLiteral("name")).toString(QFileInfo(path).completeBaseName());
	return writeAndLand(*model, recorder, path, name);
}

void registerRecordSlot(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("session.record_slot");
	cmd.group = QStringLiteral("session");
	cmd.verb = QStringLiteral("record_slot");
	cmd.description = QStringLiteral("Record audio into an empty launcher cell ('track', 'scene') of an audio (sample) track's "
		"column: the cell is armed and launched, so the take starts on the launch quantisation's grid line ('quantisation', "
		"else the cell's own, else the session's). It takes the engine's stereo input, shifted by the recording round trip, "
		"until the cell stops - session.stop_slot's quantised stop, another cell on the column, session.stop_all - or for "
		"'bars' bars or 'steps' steps (sixteenth notes; give one of the two). 'clock_sync': true makes the MIDI clock master (set up with "
		"clock.master_set) send START when the take starts and STOP at its end - with exactly the span's clock pulses between - "
		"so an external synth plays exactly the take's length; refused while the master is off. session.record_slot_status follows it; session.record_slot_land makes it the cell's clip. "
		"'cancel': true drops the take in hand (whichever cell it is for) and stops its cell. Not a project edit: no transaction is recorded.");
	cmd.argsSchema = objectSchema({{QStringLiteral("track"), integerProperty(0, 255)}, {QStringLiteral("scene"), integerProperty(0, 511)},
		{QStringLiteral("bars"), integerProperty(1, 64)}, {QStringLiteral("steps"), integerProperty(1, 1024)},
		{QStringLiteral("clock_sync"), booleanProperty()}, {QStringLiteral("quantisation"), enumProperty(perClipQuantisationNames())},
		{QStringLiteral("cancel"), booleanProperty()}}, {QStringLiteral("track"), QStringLiteral("scene")});
	cmd.resultSchema = objectProperty();
	cmd.mutating = false;
	cmd.handler = recordSlot;
	registry.registerCommand(cmd);
}

void registerRecordSlotStatus(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("session.record_slot_status");
	cmd.group = QStringLiteral("session");
	cmd.verb = QStringLiteral("record_slot_status");
	cmd.description = QStringLiteral("Read the launcher cell's audio recording back: 'state' (idle, armed - waiting for its "
		"launch, recording, finishing - stopped and running on to its length, done - ready for session.record_slot_land), "
		"the cell, the grid line it started on, the frames taken and the length it will have, the frames a starved writer "
		"dropped, the sample rate and the round trip it was shifted by, whether the take drives the MIDI clock ('clock_sync') and what "
		"'clock' sent for it (the START and STOP ticks and the pulses between; 'refused' counts spans refused before START because "
		"earlier clock output had not yet left - such a take records unclocked). Read-only.");
	cmd.argsSchema = objectSchema();
	cmd.resultSchema = objectProperty();
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject&) {
		ControlResult error;
		if (sessionModelOrNull(&error) == nullptr) { return error; }
		return ControlResult::success(recorderState(Engine::getSong()->sessionScheduler().audioRecorder()));
	};
	registry.registerCommand(cmd);
}

void registerRecordSlotLand(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("session.record_slot_land");
	cmd.group = QStringLiteral("session");
	cmd.verb = QStringLiteral("record_slot_land");
	cmd.description = QStringLiteral("Land a finished launcher-cell take: write it as a 24-bit WAV ('file', absolute; a new "
		"take in the user's Recordings folder when left out) and make it the cell's audio clip, named 'name' (the file's "
		"name when left out). Refused until session.record_slot_status says done. One undo step: it puts the cell back; "
		"the WAV stays on disk.");
	cmd.argsSchema = objectSchema({{QStringLiteral("file"), stringProperty()}, {QStringLiteral("name"), stringProperty()}});
	cmd.resultSchema = objectProperty();
	cmd.mutating = true;
	cmd.handler = landSlot;
	registry.registerCommand(cmd);
}

} // namespace

void registerSessionAudioRecordCommands(ControlRegistry& registry)
{
	registerRecordSlot(registry);
	registerRecordSlotStatus(registry);
	registerRecordSlotLand(registry);
}

} // namespace lmms
