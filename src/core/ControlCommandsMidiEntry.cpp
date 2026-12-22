/*
 * ControlCommandsMidiEntry.cpp - what a front end arms and a MIDI device finishes: learning a mapping, entering steps
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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
 *
 */

/*! Two modes of the engine's own, so they work with no interface (`zene --engine`) and for any front end:
 *
 *  midi.learn_*          a parameter is named, the next control-change maps it. The mapping is made by `controller.map`
 *                        itself, so it is that command's undo step, that command's record and that command's
 *                        project_changed event: a front end subscribed to events hears of it with nothing new to parse.
 *                        (midi.learn_toggle is the interface's mode: it maps the control the user last touched.)
 *  note.step_input_set   a clip takes the MIDI keys of its track through `note.step_input`: keys held together are one
 *                        step, a chord, and one undo.
 *
 *  THREADS. All state here is the control thread's. A control-change reaches it through MidiLearn's lock-free slot,
 *  which a timer empties while a learn is on (the interface has its own such timer; whichever comes first takes it); a
 *  key through InstrumentTrack::midiNoteOn and midiNoteOff over QUEUED connections, as the note editor's step input does. */

#include <algorithm>

#include <QCoreApplication>
#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include "ControlCommandDef.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlStepInput.h"
#include "ControlVocabulary.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiLearn.h"
#include "Note.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace
{

constexpr int LearnPollMs = 20;

// ---------------------------------------------------------------- MIDI learn

struct Learn
{
	QJsonObject arguments;  //!< the parameter, as controller.map takes it
	QString control;        //!< its full name; empty when no learn is on
	QJsonValue last;        //!< what the last learn made, or null
	QString refusal;        //!< why the last learn made nothing
};

Learn& learning()
{
	static Learn state;
	return state;
}

QTimer* learnTimer()
{
	static QPointer<QTimer> timer;
	if (timer.isNull())
	{
		timer = new QTimer(QCoreApplication::instance());
		timer->setInterval(LearnPollMs);
		QObject::connect(timer.data(), &QTimer::timeout, timer.data(), []() {
			MidiLearn::instance()->applyPendingBinding();
			// The parameter went away, or the interface took the learn over: nothing is waited for any more.
			if (!MidiLearn::instance()->hasBinder())
			{
				learning().control.clear();
				learnTimer()->stop();
			}
		});
	}
	return timer.data();
}

QJsonObject learnJson()
{
	const Learn& state = learning();
	return {{QStringLiteral("learning"), !state.control.isEmpty()}, {QStringLiteral("control"), state.control},
		{QStringLiteral("last"), state.last}, {QStringLiteral("refusal"), state.refusal}};
}

void learned(int channel, int controller)
{
	Learn& state = learning();
	QJsonObject arguments = state.arguments;
	arguments.insert(QStringLiteral("channel"), std::max(1, channel));
	arguments.insert(QStringLiteral("controller"), controller);
	state.control.clear();
	const ControlResult mapped = ControlRegistry::instance()->invoke(QStringLiteral("controller.map"), arguments);
	state.refusal = mapped.ok ? QString() : mapped.errorMessage;
	state.last = QJsonValue();
	if (!mapped.ok) { return; }
	QJsonObject last;
	for (const char* key : {"control", "channel", "controller"}) { last.insert(QLatin1String(key), mapped.result.value(QLatin1String(key))); }
	state.last = last;
}

ControlResult learnStart(const QJsonObject& args)
{
	ControlResult error;
	AutomatableModel* model = controllerMapParameter(args, &error);
	if (model == nullptr) { return error; }
	learning() = Learn{args, model->fullDisplayName(), learning().last, QString()};
	MidiLearn::instance()->learnFor(model, learned);
	learnTimer()->start();
	return ControlResult::success(learnJson());
}

ControlResult learnCancel(const QJsonObject&)
{
	const bool was = !learning().control.isEmpty();
	if (was)
	{
		MidiLearn::instance()->setEnabled(false);
		learning().control.clear();
		learnTimer()->stop();
	}
	QJsonObject result = learnJson();
	result.insert(QStringLiteral("cancelled"), was);
	return ControlResult::success(result);
}

// ---------------------------------------------------------------- step input

struct StepEntry
{
	QString clip;
	int step = 12;    //!< a sixteenth, note.step_input's own default
	int length = 12;
	QMetaObject::Connection keys;
	QMetaObject::Connection releases;
	QJsonArray held;        //!< the pitches down since the last step went in: the chord being played
	QJsonArray velocities;  //!< how hard each was struck
};

//! As many pitches as note.step_input takes in one step.
constexpr int MaxChord = 32;

StepEntry& stepEntry()
{
	static StepEntry state;
	return state;
}

//! Stops taking keys; a chord still held is dropped with them.
void releaseKeys()
{
	StepEntry& state = stepEntry();
	QObject::disconnect(state.keys);
	QObject::disconnect(state.releases);
	state.keys = {};
	state.releases = {};
	state.held = {};
	state.velocities = {};
}

//! Whether the clip that takes the keys is still there; a deleted clip's track may live on, so this is asked, not assumed.
bool stepEntryOn()
{
	StepEntry& state = stepEntry();
	if (!state.keys) { return false; }
	ClipRef ref;
	ControlResult gone;
	if (resolveMidiClip(state.clip, &ref, &gone) != nullptr) { return true; }
	releaseKeys();
	return false;
}

QJsonObject stepEntryJson(const QString& clip)
{
	const StepEntry& state = stepEntry();
	const bool on = stepEntryOn();
	const QString shown = clip.isEmpty() ? state.clip : clip;
	return {{QStringLiteral("enabled"), on && shown == state.clip}, {QStringLiteral("clip"), shown},
		{QStringLiteral("cursor"), stepInputCursor(shown)}, {QStringLiteral("step"), state.step}, {QStringLiteral("length"), state.length}};
}

void enterHeld()
{
	StepEntry& state = stepEntry();
	const QJsonObject step{{QStringLiteral("clip"), state.clip}, {QStringLiteral("keys"), state.held},
		{QStringLiteral("velocities"), state.velocities}, {QStringLiteral("step"), state.step}, {QStringLiteral("length"), state.length}};
	state.held = {};
	state.velocities = {};
	ControlRegistry::instance()->invoke(QStringLiteral("note.step_input"), step);
}

/*! Keys held together are one step. The step goes in when the FIRST of them is let go, so the last one's release has
 *  nothing left to do, and a release that never arrives (an unplugged keyboard) costs no more than one step: the same key
 *  struck again, or a full chord, puts in what is held. */
void keyDown(const Note& note)
{
	if (!stepEntryOn()) { return; }
	StepEntry& state = stepEntry();
	if (state.held.contains(note.key()) || state.held.size() >= MaxChord) { enterHeld(); }
	state.held.append(note.key());
	state.velocities.append(static_cast<int>(note.getVolume()));
}

void keyUp(const Note& note)
{
	if (stepEntryOn() && stepEntry().held.contains(note.key())) { enterHeld(); }
}

ControlResult stepEntrySet(const QJsonObject& args)
{
	ClipRef ref;
	ControlResult error;
	MidiClip* clip = resolveMidiClip(args.value(QStringLiteral("clip")).toString(), &ref, &error);
	if (clip == nullptr) { return error; }
	const QString id = clipId(ref.id);
	const bool was = stepEntryOn() && stepEntry().clip == id;
	const bool on = args.value(QStringLiteral("enabled")).toBool(was);
	StepEntry& state = stepEntry();
	state.step = args.value(QStringLiteral("step")).toInt(state.step);
	state.length = args.value(QStringLiteral("length")).toInt(args.contains(QStringLiteral("step")) ? state.step : state.length);
	if (args.contains(QStringLiteral("position"))) { setStepInputCursor(id, args.value(QStringLiteral("position")).toInt()); }
	// A new step or cursor for the clip that has the keys keeps the chord being held, and turning a clip off that did
	// not have them leaves the one that has them alone.
	if (on != was) { releaseKeys(); }
	if (on && !was)
	{
		state.clip = id;
		state.keys = QObject::connect(clip->instrumentTrack(), &InstrumentTrack::midiNoteOn, QCoreApplication::instance(),
			[](const Note& note) { keyDown(note); }, Qt::QueuedConnection);
		state.releases = QObject::connect(clip->instrumentTrack(), &InstrumentTrack::midiNoteOff, QCoreApplication::instance(),
			[](const Note& note) { keyUp(note); }, Qt::QueuedConnection);
	}
	return ControlResult::success(stepEntryJson(id));
}

ControlResult stepEntryGet(const QJsonObject& args)
{
	return ControlResult::success(stepEntryJson(args.value(QStringLiteral("clip")).toString()));
}

} // namespace

void registerMidiEntryCommands(ControlRegistry& registry)
{
	defineCommandWithSchema(registry, QStringLiteral("midi.learn_start"), QStringLiteral("Map the parameter named - 'track' and "
		"'parameter' or 'param', 'index' and 'param', or 'target', as controller.map takes them - to the next MIDI controller that moves: any channel, any input. "
		"The mapping is made by controller.map, so it is one undo step and arrives as that command's project_changed event; the "
		"learn then ends. One learn at a time: another replaces it. Works with no interface. midi.learn_cancel ends it; "
		"midi.learn_get_state says what is waited for and what the last one mapped."),
		objectSchema({{QStringLiteral("track"), stringProperty()}, {QStringLiteral("parameter"), stringProperty()},
			{QStringLiteral("param"), stringProperty()}, {QStringLiteral("target"), stringProperty()},
			{QStringLiteral("index"), integerProperty()}, {QStringLiteral("soft_takeover"), booleanProperty()},
			{QStringLiteral("feedback"), booleanProperty()}}), false, learnStart);
	defineCommandWithSchema(registry, QStringLiteral("midi.learn_cancel"), QStringLiteral("End the learn midi.learn_start began; `cancelled` "
		"is false when none was on."), objectSchema({}), false, learnCancel);
	defineCommandWithSchema(registry, QStringLiteral("midi.learn_get_state"), QStringLiteral("Whether a learn midi.learn_start began is on "
		"(`learning`), the `control` it is for, what the `last` one mapped (`control`, `channel`, `controller`; null when none has) and, "
		"when the last mapping was refused, why (`refusal`)."), objectSchema({}), false,
		[](const QJsonObject&) { return ControlResult::success(learnJson()); });
	defineCommandWithSchema(registry, QStringLiteral("note.step_input_set"), QStringLiteral("Step entry from a MIDI keyboard, with no interface "
		"needed: while `enabled`, the keys the clip's track receives are entered through note.step_input - at the clip's step cursor, with "
		"`length` ticks, moving the cursor on by `step` (both 12, a sixteenth, until set; `length` follows a new `step` unless given). Keys "
		"held together are one step, a chord, each with its own velocity; it goes in when the first of them is let go. One undo step per step. One clip at a time: enabling another moves it. `position` puts the cursor somewhere, enabled or not: on by a "
		"step is a rest, back by one goes over the last step again. The note editor's own Step input mode is separate: use one of them."),
		objectSchema({{QStringLiteral("clip"), stringProperty()}, {QStringLiteral("enabled"), booleanProperty()},
			{QStringLiteral("step"), integerProperty(1, MaxSongLength)}, {QStringLiteral("length"), integerProperty(1, MaxSongLength)},
			{QStringLiteral("position"), integerProperty(0, MaxSongLength)}}, {QStringLiteral("clip")}), false, stepEntrySet);
	defineCommandWithSchema(registry, QStringLiteral("note.step_input_get"), QStringLiteral("The step cursor (`cursor`, ticks) of 'clip' - or, "
		"with none given, of the clip that takes the MIDI keys - whether that clip is `enabled`, and the `step` and `length` in force."),
		objectSchema({{QStringLiteral("clip"), stringProperty()}}), false, stepEntryGet);
}

} // namespace lmms
