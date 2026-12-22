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
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "Engine.h"
#include "MidiController.h"
#include "MidiLearn.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace
{

/*! The parameter a call names: track + parameter (as automation.* address it), else 'target' by name.
 *  The two forms are alternatives, so a call carrying both is refused before either is resolved:
 *  answering from 'track' alone dropped a supplied 'target' (naming another parameter, or nothing
 *  at all) without a word. A stray 'parameter' beside 'target' is the same dropped form. */
AutomatableModel* parameterOf(const QJsonObject& args, ControlResult* error)
{
	if (args.contains(QStringLiteral("target"))
		&& (args.contains(QStringLiteral("track")) || args.contains(QStringLiteral("parameter"))))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("give either 'target' or 'track' + 'parameter', not both: 'target' names "
				"the parameter by itself and would be ignored next to 'track'"));
		return nullptr;
	}
	if (args.contains(QStringLiteral("track")))
	{
		ControlTarget target;
		AutomationParameter parameter;
		return resolveAutomationParameter(args, &target, &parameter, error) ? parameter.model : nullptr;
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
			*error = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("the name '%1' is ambiguous: %2 parameters in this project "
					"share it, so naming it cannot pick one; give track + parameter instead")
					.arg(name).arg(matches));
		}
		else
		{
			*error = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no parameter named '%1' (give track + parameter, "
				"or the name controller.surface_state shows)").arg(name));
		}
	}
	return model;
}

/*! A MIDI mapping as one undo step has to put it back: the control-change and its two options. The takeover POINT is part of
 *  the binding too: a rebuilt MidiController starts at the default 0.0f, so restoring the flag without the point the user
 *  set leaves the fader snapping to the wrong value. A binding captured from a command's own arguments has no point to
 *  carry, and the default 0.0f is exactly what a fresh MidiController holds. */
struct MidiBinding
{
	int channel = -1;
	int controller = -1;
	bool softTakeover = false;
	bool feedback = false;
	float takeoverTarget = 0.0f;
};

MidiController* bindTo(AutomatableModel* model, const MidiBinding& binding)
{
	MidiController* bound = bindMidiController(model, binding.channel, binding.controller);
	bound->setSoftTakeoverEnabled(binding.softTakeover);
	// The flag first, then the point: setSoftTakeoverTarget() rearms against the enabled state it finds.
	bound->setSoftTakeoverTarget(binding.takeoverTarget);
	bound->setFeedbackEnabled(binding.feedback);
	return bound;
}

/*! The parameter a map/unmap recorded for its undo step, preserved so undo and redo reach the
 *  SAME parameter even when its display name is shared. Three spellings, strongest first:
 *  the model itself (a QPointer: exact while it lives, null once it is gone), its track +
 *  parameter slot (the automation addressing - survives the model being rebuilt, and names
 *  one parameter on one track however many controls share a display name), and finally the
 *  display name (only ever resolved when it is unique - see resolveUndoTarget). Round 1 of
 *  cluster new-p17-268 recorded only the name, which the unique-only resolver then answered
 *  nullptr for a shared name, silently making undo/redo no-ops on mappings that had been
 *  addressed unambiguously by track + parameter. */
struct UndoTarget
{
	QString name;
	QString track;
	QString parameter;
	QPointer<AutomatableModel> model;
};

//! The preserved target for @a model: the caller's own track + parameter when it addressed
//! the parameter that way, else the slot addressableParameterForModel() derives for it.
UndoTarget captureUndoTarget(AutomatableModel* model, const QJsonObject& args)
{
	UndoTarget target;
	target.name = model->fullDisplayName();
	target.model = model;
	if (args.contains(QStringLiteral("track")))
	{
		target.track = args.value(QStringLiteral("track")).toString();
		target.parameter = args.value(QStringLiteral("parameter")).toString();
		return target;
	}
	ParameterAddress address;
	if (addressableParameterForModel(model, &address))
	{
		target.track = address.target;
		target.parameter = address.parameter.id();
	}
	return target;
}

//! The live model @a target now means, or nullptr. Identity first (the very model that was
//! mapped), then its track + parameter slot (a rebuilt model in the same slot), then its
//! name - which resolves only when unique, so a shared name degrades to the slot/identity
//! answers above instead of guessing or vanishing. A target whose model, slot and name are
//! all gone answers nullptr and the undo step changes nothing, as before.
AutomatableModel* resolveUndoTarget(const UndoTarget& target)
{
	if (!target.model.isNull())
	{
		return target.model.data();
	}
	if (!target.track.isEmpty() && !target.parameter.isEmpty())
	{
		ControlResult error;
		ControlTarget resolved;
		AutomationParameter parameter;
		const QJsonObject args{{QStringLiteral("track"), target.track},
			{QStringLiteral("parameter"), target.parameter}};
		if (resolveAutomationParameter(args, &resolved, &parameter, &error))
		{
			return parameter.model;
		}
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
		midi->softTakeoverTarget()};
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

//! How an inverse addresses @a target: by its preserved track + parameter slot when it has
//! one (unambiguous however many controls share the display name), else by name.
void addressArgsOf(QJsonObject* args, const UndoTarget& target)
{
	if (!target.track.isEmpty() && !target.parameter.isEmpty())
	{
		args->insert(QStringLiteral("track"), target.track);
		args->insert(QStringLiteral("parameter"), target.parameter);
	}
	else
	{
		args->insert(QStringLiteral("target"), target.name);
	}
}

//! controller.map's arguments that bind @a target as @a binding: the inverse of a change that replaced or removed it.
QJsonObject mapArgsOf(const UndoTarget& target, const MidiBinding& binding)
{
	QJsonObject args;
	addressArgsOf(&args, target);
	args.insert(QStringLiteral("channel"), binding.channel);
	args.insert(QStringLiteral("controller"), binding.controller);
	args.insert(QStringLiteral("soft_takeover"), binding.softTakeover);
	args.insert(QStringLiteral("feedback"), binding.feedback);
	return args;
}

//! controller.unmap's arguments for @a target.
QJsonObject unmapArgsOf(const UndoTarget& target)
{
	QJsonObject args;
	addressArgsOf(&args, target);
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
	AutomatableModel* model = parameterOf(args, &error);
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
	AutomatableModel* model = parameterOf(args, &error);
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
		{QStringLiteral("target"), stringProperty()}};
	QJsonObject mapArgs = which;
	mapArgs.insert(QStringLiteral("channel"), integerProperty(1, 16));
	mapArgs.insert(QStringLiteral("controller"), integerProperty(0, 127));
	mapArgs.insert(QStringLiteral("soft_takeover"), booleanProperty());
	mapArgs.insert(QStringLiteral("feedback"), booleanProperty());
	add(registry, "map", QStringLiteral("Map a parameter to a MIDI controller without learn: the parameter as automation.* "
		"addresses it (track + parameter) or by the name controller.surface_state shows ('target'); control-change "
		"'controller' (0..127) on 'channel' (1..16, default 1), listening on every MIDI input; 'soft_takeover' and "
		"'feedback' as controller.soft_takeover / feedback set them. Replaces a mapping the parameter had. One undo step."),
		objectSchema(mapArgs, {QStringLiteral("controller")}), mapControl);
	add(registry, "unmap", QStringLiteral("Remove a parameter's MIDI mapping (addressed as controller.map takes it). One undo step."),
		objectSchema(which), unmapControl);
}

} // namespace lmms
