/*
 * ControlCommandsControllerMap.cpp - controller.map / unmap: bind a parameter to a MIDI controller, or free it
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
 *
 */

/*! WF-124 (0.5.0 L13): making and removing a MIDI mapping without MIDI learn - controller.map binds
 *  a parameter (addressed the automation way, track + parameter, or by the full display name the
 *  mapping list shows) to control-change N on channel C, the way learn and a controller template
 *  bind (bindMidiController); controller.unmap frees it. Each is one undo step (an action step that
 *  re-resolves a PRESERVED target - the mapped model itself while it lives, else its track +
 *  parameter slot, else its display name - so it survives the model being rebuilt without ever
 *  resolving a shared display name to the wrong (or no) control; cluster new-p17-268 round 2). */

#include <QPointer>

#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlCommandDef.h"
#include "ControlCommandsSongControllerShared.h"
#include "ControlEdit.h"
#include "ControlMixerSupport.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiLearn.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"

namespace lmms
{

using namespace control;

namespace
{

//! A mixer channel's fader or pan, by the name 'param' gives it.
AutomatableModel* channelKnob(const QString& channel, const QString& name, ControlResult* error)
{
	MixerChannel* found = control::resolveMixerChannel(channel, error);
	if (found == nullptr) { return nullptr; }
	if (name == QLatin1String("volume")) { return &found->m_volumeModel; }
	if (name == QLatin1String("pan")) { return &found->m_panModel; }
	*error = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("a mixer channel's 'param' is volume or pan, not '%1'").arg(name));
	return nullptr;
}

//! `index` + `param`: a song controller's own knob. With a track beside them, `index` is songcontroller.connect's own.
bool namesSongControllerKnob(const QJsonObject& args)
{
	return args.contains(QStringLiteral("index")) && args.contains(QStringLiteral("param")) && !args.contains(QStringLiteral("track"));
}

} // namespace

AutomatableModel* controllerMapParameter(const QJsonObject& args, ControlResult* error)
{
	ControlResult ignored;
	ControlResult* out = error != nullptr ? error : &ignored;
	const QString track = args.value(QStringLiteral("track")).toString();
	if (namesSongControllerKnob(args)) { return songcontroller::resolveKnob(args, out); }
	if (args.contains(QStringLiteral("param")))
	{
		const QString name = args.value(QStringLiteral("param")).toString();
		return track.startsWith(QLatin1String("ch-")) ? channelKnob(track, name, out) : trackKnob(track, name, out);
	}
	if (args.contains(QStringLiteral("track")))
	{
		ControlTarget target;
		AutomationParameter parameter;
		return resolveAutomationParameter(args, &target, &parameter, out) ? parameter.model : nullptr;
	}
	const QString name = args.value(QStringLiteral("target")).toString();
	AutomatableModel* model = ControllerSurface::instance().resolveTarget(name);
	if (model == nullptr)
	{
		// resolveTarget() answers nullptr for an ambiguous name as well as
		// for an absent one; the two refusals say different things, and
		// "no parameter named" for a name two parameters share would send
		// the caller looking for a parameter that is plainly there.
		const int matches = ControllerSurface::instance().countTargetMatches(name);
		if (matches > 1)
		{
			*out = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("the name '%1' is ambiguous: %2 parameters in this project "
					"share it, so naming it cannot pick one; give track + parameter instead")
					.arg(name).arg(matches));
		}
		else
		{
			*out = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no parameter named '%1' (give track + parameter, "
				"or the name controller.surface_state shows)").arg(name));
		}
	}
	return model;
}

QJsonObject controllerMapAddress(const QJsonObject& args)
{
	QJsonObject address;
	for (const char* key : {"track", "param", "parameter", "target"})
	{
		if (args.contains(QLatin1String(key))) { address.insert(QLatin1String(key), args.value(QLatin1String(key))); }
	}
	if (namesSongControllerKnob(args)) { address.insert(QStringLiteral("index"), args.value(QStringLiteral("index"))); }
	return address;
}

namespace
{

//! track + param of a track's own knob, or of a mixer channel's volume or pan; empty for any other model.
QJsonObject knobAddress(const AutomatableModel* model)
{
	const auto address = [](const QString& owner, const QString& name) {
		return QJsonObject{{QStringLiteral("track"), owner}, {QStringLiteral("param"), name}};
	};
	Mixer* mixer = Engine::mixer();
	for (int i = 0; i < static_cast<int>(mixer->numChannels()); ++i)
	{
		const MixerChannel* channel = mixer->mixerChannel(i);
		if (model == &channel->m_volumeModel) { return address(channelIdOf(channel), QStringLiteral("volume")); }
		if (model == &channel->m_panModel) { return address(channelIdOf(channel), QStringLiteral("pan")); }
	}
	// A track's own knob has the track above it, directly or through its envelopes, arpeggio or MIDI port.
	for (Model* above = model->parentModel(); above != nullptr; above = above->parentModel())
	{
		auto* track = dynamic_cast<Track*>(above);
		if (track == nullptr) { continue; }
		const QString name = trackKnobName(track, model);
		return name.isEmpty() ? QJsonObject() : address(trackIdOf(track), name);
	}
	return {};
}

} // namespace

QJsonObject controllerAddressOf(const AutomatableModel* model)
{
	if (const QJsonObject knob = songcontroller::knobAddress(model); !knob.isEmpty()) { return knob; }
	if (const QJsonObject knob = knobAddress(model); !knob.isEmpty()) { return knob; }
	ParameterAddress device;
	if (!addressableParameterForModel(model, &device)) { return {}; }
	return {{QStringLiteral("track"), device.target}, {QStringLiteral("parameter"), device.parameter.id()}};
}

namespace
{

/*! A MIDI mapping as one undo step has to put it back: the control-change and its two options. The takeover POINT is part of
 *  the binding too, and so is where the control stood. A binding made from a command's own arguments has neither (-1):
 *  it stands where its parameter is, which is its takeover point as well. */
struct MidiBinding
{
	int channel = -1;
	int controller = -1;
	bool softTakeover = false;
	bool feedback = false;
	float takeoverTarget = -1.0f;
	float position = -1.0f;
};

MidiController* bindTo(AutomatableModel* model, const MidiBinding& binding)
{
	MidiController* bound = bindMidiController(model, binding.channel, binding.controller, binding.position);
	bound->setSoftTakeoverEnabled(binding.softTakeover);
	// The flag first, then the point: setSoftTakeoverTarget() rearms against the enabled state it finds.
	bound->setSoftTakeoverTarget(binding.takeoverTarget >= 0.0f ? binding.takeoverTarget : bound->position());
	bound->setFeedbackEnabled(binding.feedback);
	return bound;
}

/*! The parameter a map/unmap recorded for its undo step, preserved so undo and redo reach the
 *  SAME parameter even when its display name is shared. Three spellings, strongest first:
 *  the model itself (a QPointer: exact while it lives, null once it is gone), its address -
 *  track + param or track + parameter, which survives the model being rebuilt and names one
 *  parameter however many controls share a display name - and finally the display name (only
 *  ever resolved when it is unique, see resolveUndoTarget). */
struct UndoTarget
{
	QString name;
	QJsonObject address;
	QPointer<AutomatableModel> model;
};

//! The preserved target for @a model: the caller's own address when it gave one, else the one controllerAddressOf() finds.
UndoTarget captureUndoTarget(AutomatableModel* model, const QJsonObject& args)
{
	return {model->fullDisplayName(),
		args.contains(QStringLiteral("target")) ? controllerAddressOf(model) : controllerMapAddress(args), model};
}

//! The live model @a target now means, or nullptr. Identity first (the very model that was
//! mapped), then its address (a rebuilt model in the same place), then its name - which
//! resolves only when unique, so a shared name never guesses. A target whose model, address
//! and name are all gone answers nullptr and the undo step changes nothing.
AutomatableModel* resolveUndoTarget(const UndoTarget& target)
{
	if (!target.model.isNull()) { return target.model.data(); }
	if (!target.address.isEmpty())
	{
		if (AutomatableModel* model = controllerMapParameter(target.address, nullptr)) { return model; }
	}
	return ControllerSurface::instance().resolveTarget(target.name);
}

void bindTarget(const UndoTarget& target, const MidiBinding& binding)
{
	if (AutomatableModel* model = resolveUndoTarget(target)) { bindTo(model, binding); }
}

void unbindTarget(const UndoTarget& target)
{
	if (AutomatableModel* model = resolveUndoTarget(target)) { model->setControllerConnection(nullptr); }
}

//! The MIDI binding @a model has now, or a channel of -1.
MidiBinding bindingOf(const AutomatableModel* model)
{
	ControllerConnection* connection = model->controllerConnection();
	auto* midi = connection != nullptr ? dynamic_cast<MidiController*>(connection->getController()) : nullptr;
	if (midi == nullptr) { return {}; }
	return {midi->midiPort().inputChannel(), midi->midiPort().inputController(), midi->softTakeoverEnabled(), midi->feedbackEnabled(),
		midi->softTakeoverTarget(), midi->position()};
}

/*! What @a model was connected to before a map replaced it (W1): a MIDI binding, or a song controller - an LFO, a peak
 *  follower - that the connection does not own. Undoing the map must put EITHER back; before W1 only the MIDI one came
 *  back, and a replaced LFO connection was lost. The song controller is GUARDED: a controller deleted since is skipped
 *  (its connection could not come back), never dereferenced. */
struct PreviousConnection
{
	MidiBinding midi;
	QPointer<Controller> song;
};

PreviousConnection previousOf(const AutomatableModel* model)
{
	PreviousConnection out{bindingOf(model), nullptr};
	ControllerConnection* connection = model->controllerConnection();
	Controller* controller = connection != nullptr ? connection->getController() : nullptr;
	const bool songOwned = controller != nullptr && out.midi.channel < 0 && controller->type() != Controller::ControllerType::Dummy;
	if (songOwned) { out.song = controller; }
	return out;
}

//! Puts @a previous back on @a target (after the map's own binding was taken off).
void restoreTarget(const UndoTarget& target, const PreviousConnection& previous)
{
	AutomatableModel* model = resolveUndoTarget(target);
	if (model == nullptr) { return; }
	if (previous.midi.channel >= 0) { bindTo(model, previous.midi); }
	else if (!previous.song.isNull()) { model->setControllerConnection(new ControllerConnection(previous.song.data())); }
}

//! How an inverse addresses @a target: by its preserved address when it has one (unambiguous
//! however many controls share the display name), else by name.
QJsonObject unmapArgsOf(const UndoTarget& target)
{
	return !target.address.isEmpty() ? target.address : QJsonObject{{QStringLiteral("target"), target.name}};
}

//! controller.map's arguments that bind @a target as @a binding: the inverse of a change that replaced or removed it.
QJsonObject mapArgsOf(const UndoTarget& target, const MidiBinding& binding)
{
	QJsonObject args = unmapArgsOf(target);
	args.insert(QStringLiteral("channel"), binding.channel);
	args.insert(QStringLiteral("controller"), binding.controller);
	args.insert(QStringLiteral("soft_takeover"), binding.softTakeover);
	args.insert(QStringLiteral("feedback"), binding.feedback);
	return args;
}

/*! controller.map's transaction. A mapping that replaced a MIDI one is undone by mapping the old one again, and one that
 *  replaced nothing by unmapping; one that replaced a song controller's connection (an LFO) has no command that reconnects
 *  it, so its inverse is the recorded step itself - control.undo - and the before-state names the controller. */
QJsonObject mapTransaction(const UndoTarget& target, const PreviousConnection& old)
{
	const QString name = target.name;
	const QString mechanism = QStringLiteral("action checkpoint: the recorded undo step puts the previous binding back");
	if (old.midi.channel >= 0)
	{
		return transactionPayload({{QStringLiteral("control"), name}}, QStringLiteral("controller.map"), mapArgsOf(target, old.midi), true, mechanism);
	}
	if (!old.song.isNull())
	{
		return transactionPayload({{QStringLiteral("control"), name}, {QStringLiteral("connected_to"), old.song->name()}},
			QStringLiteral("control.undo"), {}, true, mechanism + QStringLiteral(" - the connection to the song controller it "
				"replaced, re-made on the same controller"));
	}
	return transactionPayload({{QStringLiteral("control"), name}}, QStringLiteral("controller.unmap"), unmapArgsOf(target),
		true, mechanism);
}

ControlResult mapControl(const QJsonObject& args)
{
	ControlResult error;
	AutomatableModel* model = controllerMapParameter(args, &error);
	if (model == nullptr) { return error; }
	const MidiBinding binding{args.value(QStringLiteral("channel")).toInt(1), args.value(QStringLiteral("controller")).toInt(),
		args.value(QStringLiteral("soft_takeover")).toBool(), args.value(QStringLiteral("feedback")).toBool()};
	const int channel = binding.channel;
	const int controller = binding.controller;
	const UndoTarget target = captureUndoTarget(model, args);
	const QString name = target.name;
	const PreviousConnection old = previousOf(model);
	addUndoStep([target, old]() {
		unbindTarget(target);
		restoreTarget(target, old);
	}, [target, binding]() { bindTarget(target, binding); });
	bindTo(model, binding);
	Engine::getSong()->setModified();
	QJsonObject result{{QStringLiteral("control"), name}, {QStringLiteral("channel"), channel}, {QStringLiteral("controller"), controller}};
	result.insert(QStringLiteral("__transaction"), mapTransaction(target, old));
	return ControlResult::success(result);
}

ControlResult unmapControl(const QJsonObject& args)
{
	ControlResult error;
	AutomatableModel* model = controllerMapParameter(args, &error);
	if (model == nullptr) { return error; }
	const MidiBinding old = bindingOf(model);
	if (old.channel < 0) { return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("that parameter has no MIDI mapping")); }
	const UndoTarget target = captureUndoTarget(model, args);
	const QString name = target.name;
	addUndoStep([target, old]() { bindTarget(target, old); }, [target]() { unbindTarget(target); });
	model->setControllerConnection(nullptr);
	Engine::getSong()->setModified();
	QJsonObject result{{QStringLiteral("control"), name}};
	result.insert(QStringLiteral("__transaction"), transactionPayload({{QStringLiteral("control"), name}}, QStringLiteral("controller.map"),
		mapArgsOf(target, old), true, QStringLiteral("action checkpoint: the recorded undo step binds the parameter again")));
	return ControlResult::success(result);
}

void add(ControlRegistry& registry, const char* verb, const QString& description, const QJsonObject& args,
	ControlResult (*handler)(const QJsonObject&))
{
	control::defineCommandWithSchema(registry, QStringLiteral("controller.") + QLatin1String(verb), description, args, true, handler);
}

} // namespace

void registerControllerMapCommands(ControlRegistry& registry)
{
	const QJsonObject which{{QStringLiteral("track"), stringProperty()}, {QStringLiteral("parameter"), stringProperty()},
		{QStringLiteral("param"), stringProperty()}, {QStringLiteral("target"), stringProperty()}, {QStringLiteral("index"), integerProperty()}};
	QJsonObject mapArgs = which;
	mapArgs.insert(QStringLiteral("channel"), integerProperty(1, 16));
	mapArgs.insert(QStringLiteral("controller"), integerProperty(0, 127));
	mapArgs.insert(QStringLiteral("soft_takeover"), booleanProperty());
	mapArgs.insert(QStringLiteral("feedback"), booleanProperty());
	add(registry, "map", QStringLiteral("Map a parameter to a MIDI controller without learn: the parameter as automation.* "
		"addresses it (track + parameter), one of a track's own knobs as track.param_list names it (track + param), a mixer "
		"channel's fader or pan ('track' its ch-<n> id, 'param' volume or pan), an LFO controller's knob ('index' and 'param' as "
		"songcontroller.param_set takes them), or by the name controller.surface_state shows "
		"('target', which cannot tell two tracks of one name apart); control-change "
		"'controller' (0..127) on 'channel' (1..16, default 1), listening on every MIDI input; 'soft_takeover' and "
		"'feedback' as controller.soft_takeover / feedback set them. Replaces a mapping the parameter had. One undo step."),
		objectSchema(mapArgs, {QStringLiteral("controller")}), mapControl);
	add(registry, "unmap", QStringLiteral("Remove a parameter's MIDI mapping (addressed as controller.map takes it). One undo step."),
		objectSchema(which), unmapControl);
}

} // namespace lmms
