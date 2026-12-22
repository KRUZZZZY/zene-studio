/*
 * ControlCommandsController.cpp - the controller.* group: the engine half of
 *                                 MIDI controller surfaces (feature row 19 -
 *                                 soft-takeover, LED/feedback output and
 *                                 saveable mapping templates).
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <algorithm>
#include <initializer_list>
#include <utility>

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "AutomatableModel.h"
#include "ControlEdit.h"
#include "ControlAutomationSupport.h"
#include "ControlRegistry.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "MidiController.h"
#include "MidiLearn.h"
#include "MidiPort.h"
#include "Song.h"

namespace lmms
{

using namespace control;  // the shared vocabulary lives in ControlVocabulary.h

namespace
{

// ---------------------------------------------------------------------------
// The seam every command in this file goes through: the project's bound MIDI
// controls, addressed by the fullDisplayName() of the model each one drives.
// The name is not invented here - it is the one MidiLearn.cpp already stores on
// the port when it builds a binding (controller->midiPort().setName(
// target->fullDisplayName())), so a control learned through the menu, a control
// restored from a project file and a control this group creates all answer to
// the same address.
// ---------------------------------------------------------------------------

//! Every bound MidiController in the project, with the model it drives.
struct BoundControl
{
	ControllerConnection* connection = nullptr;
	MidiController* controller = nullptr;
	AutomatableModel* model = nullptr;
	QString name;  //!< the model's fullDisplayName(), or empty when orphaned
};

QVector<BoundControl> boundControls()
{
	QVector<BoundControl> result;
	for (ControllerConnection* connection : ControllerConnection::connections())
	{
		auto* controller = dynamic_cast<MidiController*>(connection->getController());
		if (controller == nullptr) { continue; }

		BoundControl bound;
		bound.connection = connection;
		bound.controller = controller;
		bound.model = ControllerSurface::modelOfConnection(connection);
		if (bound.model != nullptr) { bound.name = bound.model->fullDisplayName(); }
		result.append(bound);
	}
	return result;
}

//! The other bound control in @a all that answers to @a name too, or nullptr when \a bound is the only one - i.e. when
//! the name is unambiguous and the control can be resolved.
const BoundControl* otherBoundWithName(const QVector<BoundControl>& all, const BoundControl& bound,
	const QString& name)
{
	for (const BoundControl& other : all)
	{
		if (&other != &bound && other.name == name) { return &other; }
	}
	return nullptr;
}

//! The control an argument names. An empty \a spec means "the project's only
//! bound MIDI control", which is what a single-controller session wants; with
//! more than one bound control it is refused rather than guessed, because
//! picking one silently would write to a control the caller did not choose.
BoundControl findBoundControl(const QString& spec, ControlResult* error)
{
	const QVector<BoundControl> all = boundControls();

	if (spec.isEmpty())
	{
		if (all.isEmpty())
		{
			*error = ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("this project has no MIDI-bound control: bind one with MIDI "
					"learn (midi.learn_toggle), or name one through controller.template_apply"));
			return BoundControl();
		}
		if (all.size() > 1)
		{
			QStringList names;
			for (const BoundControl& bound : all)
			{
				names.append(bound.name.isEmpty() ? QStringLiteral("<orphaned>") : bound.name);
			}
			*error = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("this project has %1 MIDI-bound controls and no 'control' was "
					"given: name one of %2").arg(all.size()).arg(names.join(QStringLiteral(", "))));
			return BoundControl();
		}
		return all.first();
	}

	for (const BoundControl& bound : all)
	{
		if (bound.name != spec) { continue; }

		// Two bound controls can answer to ONE name: Model::fullDisplayName()
		// is the display name under the parent's, so two identically named
		// devices in one track - or two copies of one device - collide. Which
		// one the caller meant is then unanswerable, and returning the first
		// would silently write to a control it did not choose. So the same
		// question the empty 'control' branch above refuses is refused here:
		// named, but ambiguously.
		const BoundControl* second = otherBoundWithName(all, bound, spec);
		if (second == nullptr) { return bound; }

		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("'%1' names %2 MIDI-bound controls, so which one to change is not "
				"answerable; nothing was changed. Rename one of them, or bind the one you mean "
				"through MIDI learn (midi.learn_toggle). The two bindings are CC %3/%4 and CC %5/%6")
				.arg(spec).arg(2)
				.arg(bound.controller->midiPort().inputChannel())
				.arg(bound.controller->midiPort().inputController())
				.arg(second->controller->midiPort().inputChannel())
				.arg(second->controller->midiPort().inputController()));
		return BoundControl();
	}

	// Distinguish "no such control" from "the control exists but is not bound
	// to MIDI": only the first is a name the caller got wrong.
	const bool exists = ControllerSurface::instance().resolveTarget(spec) != nullptr;
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		exists
			? QStringLiteral("'%1' is not driven by a MIDI controller: only a model whose "
				"ControllerConnection holds a MidiController can be soft-taken-over or fed "
				"back to").arg(spec)
			: QStringLiteral("no model in this project is named '%1'").arg(spec));
	return BoundControl();
}

//! The control 'track' + 'param' or 'parameter' names, as controller.map takes them and the listing gives them: with
//! that there is no second one of its name. Without 'track', the one 'control' names (findBoundControl).
BoundControl boundControlOf(const QJsonObject& args, ControlResult* error)
{
	if (!args.contains(QStringLiteral("track")) && !args.contains(QStringLiteral("index"))) { return findBoundControl(args.value(QStringLiteral("control")).toString(), error); }
	const AutomatableModel* model = controllerMapParameter(args, error);
	if (model == nullptr) { return {}; }
	for (const BoundControl& bound : boundControls())
	{
		if (bound.model == model) { return bound; }
	}
	*error = ControlResult::failure(ControlErrorKind::NotFound,
		QStringLiteral("'%1' is not driven by a MIDI controller").arg(model->fullDisplayName()));
	return {};
}

//! The arguments that put a flag back: the address the call gave, or the name.
QJsonObject sameControl(const QJsonObject& args, const BoundControl& bound, QJsonObject values)
{
	const QJsonObject address = controllerMapAddress(args);
	for (auto it = address.begin(); it != address.end(); ++it)
	{
		if (it.key() != QLatin1String("target")) { values.insert(it.key(), it.value()); }
	}
	if (!address.contains(QStringLiteral("param")) && !address.contains(QStringLiteral("track"))) { values.insert(QStringLiteral("control"), bound.name); }
	return values;
}

//! Rune W3: what a front end shows for a bound control. `control` is the model's fullDisplayName() - the key the
//! group's commands take - which is empty for a model with no named parent (a controller.map target on an
//! instrument); `display_name` is the model's own name, and `track` with `parameter` its surface address
//! (plugin.param_set's), when it has one, or with `param` a track's own knob or a mixer channel's volume or pan.
void insertControlAddress(QJsonObject* state, const AutomatableModel* model)
{
	state->insert(QStringLiteral("display_name"), model != nullptr ? model->displayName() : QString());
	if (model == nullptr) { return; }
	const QJsonObject address = controllerAddressOf(model);
	for (auto it = address.begin(); it != address.end(); ++it) { state->insert(it.key(), it.value()); }
}

//! One bound control's state, as every command in this group reports it.
QJsonObject controlState(const BoundControl& bound)
{
	QJsonObject state;
	state.insert(QStringLiteral("control"), bound.name);
	insertControlAddress(&state, bound.model);
	state.insert(QStringLiteral("channel"), bound.controller->midiPort().inputChannel());
	state.insert(QStringLiteral("controller"), bound.controller->midiPort().inputController());
	state.insert(QStringLiteral("soft_takeover"), bound.controller->softTakeoverEnabled());
	state.insert(QStringLiteral("captured"), bound.controller->softTakeoverCaptured());
	state.insert(QStringLiteral("takeover_target"),
		static_cast<double>(bound.controller->softTakeoverTarget()));
	state.insert(QStringLiteral("feedback"), bound.controller->feedbackEnabled());
	// The model's own value: what a feedback write is a picture of. Reported
	// even for a control whose model has gone, as 0. The accessor is a template
	// (AutomatableModel::value<T>()), so the element type is named.
	state.insert(QStringLiteral("value"),
		bound.model != nullptr ? static_cast<double>(bound.model->value<float>()) : 0.0);
	// The port's own counters, read at the client boundary - see MidiPort.h.
	state.insert(QStringLiteral("output_events_offered"),
		static_cast<double>(bound.controller->midiPort().outputEventsOffered()));
	state.insert(QStringLiteral("output_events_written"),
		static_cast<double>(bound.controller->midiPort().outputEventsWritten()));
	return state;
}


/*! Both verbs answer with the whole controlState() - measured (R6.3,
 *  ControlSuccessPathsTest) the first time either one was driven to success:
 *  each schema had declared only its own half, so every successful reply broke
 *  it. One shape, every key controlState() writes, plus the verb's own extra. */
QJsonObject controlStateSchema(std::initializer_list<std::pair<QString, QJsonObject>> extra = {})
{
	QJsonObject schema = objectSchema({
		{QStringLiteral("control"), stringProperty()},
		{QStringLiteral("display_name"), stringProperty()},
		{QStringLiteral("track"), stringProperty()},
		{QStringLiteral("parameter"), stringProperty()},
		{QStringLiteral("param"), stringProperty()},
		{QStringLiteral("index"), integerProperty()},
		{QStringLiteral("channel"), integerProperty(0, 16)},
		{QStringLiteral("controller"), integerProperty(-1, 127)},
		{QStringLiteral("soft_takeover"), booleanProperty()},
		{QStringLiteral("captured"), booleanProperty()},
		{QStringLiteral("takeover_target"), numberProperty()},
		{QStringLiteral("feedback"), booleanProperty()},
		{QStringLiteral("value"), numberProperty()},
		{QStringLiteral("changed"), booleanProperty()},
		{QStringLiteral("output_events_offered"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("output_events_written"), integerProperty(0, MaxSongLength)},
	});
	QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
	for (const auto& [key, property] : extra) { properties.insert(key, property); }
	schema.insert(QStringLiteral("properties"), properties);
	return schema;
}

QJsonObject softTakeoverSchema() { return controlStateSchema(); }

QJsonObject feedbackSchema()
{
	return controlStateSchema({{QStringLiteral("written"), booleanProperty()},
		{QStringLiteral("mode"), enumProperty({QStringLiteral("duplex"), QStringLiteral("not-duplex")})}});
}

void registerControllerSurfaceState(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("controller.surface_state");
	cmd.group = QStringLiteral("controller");
	cmd.verb = QStringLiteral("surface_state");
	cmd.description = QStringLiteral("Read-only: every control in this project that a MIDI "
		"controller drives, addressed by the model's fullDisplayName(), and by 'track' with 'parameter' (a "
		"device's) or 'param' (a track's own knob, a mixer channel's volume or pan), or by 'index' and 'param' (an LFO "
		"controller's knob), which tell two of one name apart. Each entry carries the "
		"MIDI channel and controller number, the soft-takeover flag and whether the hardware "
		"has already taken the control over ('captured'), the value the takeover waits for "
		"('takeover_target'), the LED/feedback flag and the port's two output counters. "
		"'output_events_written' is the count of control-changes this control's port actually "
		"handed to the MIDI client's output - the measurement the LED half is proved by, taken "
		"at the client boundary in MidiPort (include/MidiPort.h) and not self-reported by the "
		"command. This is how an agent reads a surface without a controller in hand.");
	cmd.argsSchema = objectSchema({});
	cmd.resultSchema = objectSchema({
		{QStringLiteral("count"), integerProperty(0, MaxSongLength)},
		{QStringLiteral("controls"), QJsonObject{{QStringLiteral("type"), QStringLiteral("array")}}},
	});
	// A13: no display, device or human - the connections and the ports exist in an
	// offscreen instance, so no `requires` is declared and the headless sweep
	// exercises it (the midi.retro_capture_status precedent).
	cmd.mutating = false;
	cmd.handler = [](const QJsonObject&) {
		const QVector<BoundControl> all = boundControls();
		QJsonArray controls;
		for (const BoundControl& bound : all) { controls.append(controlState(bound)); }

		QJsonObject result;
		result.insert(QStringLiteral("count"), controls.size());
		result.insert(QStringLiteral("controls"), controls);
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

//! The transaction whose inverse is the paired command, `applies: command` (the
//! crash.enable / crash.disable shape): the ControllerConnection is not a
//! JournallingObject, so no journal step holds the previous flag and target, and
//! control.undo dispatches controller.soft_takeover with the captured values.
//! \a restore is that command's arguments: they name the control the way the call did.
QJsonObject softTakeoverTransaction(const QString& control, const QJsonObject& restore, bool wasEnabled, float wasTarget)
{
	QJsonObject transaction = transactionPayload(
		QJsonObject{{QStringLiteral("control"), control},
			{QStringLiteral("soft_takeover"), wasEnabled},
			{QStringLiteral("takeover_target"), static_cast<double>(wasTarget)}},
		QStringLiteral("controller.soft_takeover"),
		restore,
		true,
		QStringLiteral("the flag is serialized in the project through the model's own "
			"<connection> element; the ControllerConnection is not a JournallingObject, "
			"so no ProjectJournal checkpoint holds the previous value and the inverse "
			"is the paired command controller.soft_takeover carrying the captured flag "
			"and target, which control.undo dispatches"));
	QJsonObject inverse = transaction.value(QStringLiteral("inverse")).toObject();
	inverse.insert(QStringLiteral("applies"), QStringLiteral("command"));
	transaction.insert(QStringLiteral("inverse"), inverse);
	return transaction;
}

/*! What a soft-takeover call asks the control for, read BEFORE anything is
 *  written: the flag, whether the call would write the takeover point at all,
 *  and the point it would leave the control on. Comparing this with the control
 *  is what makes a call the control already satisfies a no-op - the rule
 *  mixer.cue_send states as `if (after == before)` and comp.play_all_takes as
 *  `if (previous != enabled)`. Reading the request first is what lets the two
 *  commands below decide before the write instead of after it. */
struct SoftTakeoverRequest
{
	bool enabled = true;
	//! Whether the call writes the point: an explicit 'target', or the model's
	//! own value when the call turns the gate on. Otherwise the point is kept.
	bool retarget = false;
	float target = 0.0f;
};

SoftTakeoverRequest readSoftTakeoverRequest(const QJsonObject& args, const BoundControl& bound)
{
	SoftTakeoverRequest request;
	// No 'enabled' means "turn it on": the deterministic reading of a command
	// whose subject is the feature itself.
	request.enabled = args.contains(QStringLiteral("enabled"))
		? args.value(QStringLiteral("enabled")).toBool() : true;
	request.retarget = args.contains(QStringLiteral("target"))
		|| (request.enabled && bound.model != nullptr);
	if (!request.retarget) { return request; }

	if (args.contains(QStringLiteral("target")))
	{
		// The clamp MidiController::setSoftTakeoverTarget applies, so what is
		// compared below is the value a write would actually leave behind.
		request.target = std::clamp(
			static_cast<float>(args.value(QStringLiteral("target")).toDouble()), 0.0f, 1.0f);
		return request;
	}

	// Where the controller's travel gives the value the model holds now: the takeover point a user is aiming at.
	request.target = controllerPositionOf(*bound.model);
	return request;
}

void registerControllerSoftTakeover(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("controller.soft_takeover");
	cmd.group = QStringLiteral("controller");
	cmd.verb = QStringLiteral("soft_takeover");
	cmd.description = QStringLiteral("Turn soft-takeover on or off for one MIDI-bound control, "
		"and/or set the value it waits for. While soft-takeover is on, a hardware control that "
		"is bound to a control whose stored value differs from the knob's position is IGNORED: "
		"the model does not jump to wherever the knob happened to be. The hardware takes the "
		"control over the moment a control-change crosses the stored value (or lands within one "
		"MIDI step of it), and only then do that control-change and the ones after it move the "
		"model. Without 'target' the value the model holds now is used, which is the reading a "
		"user expects: the surface was in some position when the project was saved. 'control' "
		"names the model's fullDisplayName() (controller.surface_state lists the names), or 'track' "
		"with its 'param' or 'parameter' names it as controller.map does; an "
		"empty or absent 'control' means the project's only bound MIDI control. 'captured' "
		"reports whether the hardware has already taken over - it is reset by the first "
		"movement after enabling, which is what makes a fresh binding wait for the knob.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("control"), stringProperty()}, {QStringLiteral("track"), stringProperty()},
		{QStringLiteral("param"), stringProperty()}, {QStringLiteral("index"), integerProperty()}, {QStringLiteral("parameter"), stringProperty()},
		{QStringLiteral("enabled"), booleanProperty()},
		{QStringLiteral("target"), numberProperty()},
	});
	cmd.resultSchema = softTakeoverSchema();
	// SPEC A16: the flag is serialized in the project (MidiController::saveSettings
	// writes the 'softtakeover' attribute into the model's <connection> element), so
	// the command IS mutating - and the ControllerConnection is not a
	// JournallingObject, so the row is a snapshot whose inverse is the paired
	// command (applies=command, softTakeoverTransaction above).
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		const BoundControl bound = boundControlOf(args, &error);
		if (bound.controller == nullptr) { return error; }

		const bool wasEnabled = bound.controller->softTakeoverEnabled();
		const float wasTarget = bound.controller->softTakeoverTarget();
		const SoftTakeoverRequest request = readSoftTakeoverRequest(args, bound);

		// A call the control already satisfies changes nothing, so it marks the
		// project nothing and records no transaction: the before-state it would
		// carry is the state it finds, and a record for it would be a reversible
		// no-op on top of the last real change (BUG 12's rule, the one
		// ControlRegistry::changedNothing() applies to a snapshot row).
		const bool changed = request.enabled != wasEnabled
			|| (request.retarget && request.target != wasTarget);
		if (changed)
		{
			bound.controller->setSoftTakeoverEnabled(request.enabled);
			if (request.retarget) { bound.controller->setSoftTakeoverTarget(request.target); }
			if (Engine::getSong() != nullptr) { Engine::getSong()->setModified(); }
		}

		QJsonObject result = controlState(bound);
		result.insert(QStringLiteral("changed"), changed);
		if (changed)
		{
			result.insert(QStringLiteral("__transaction"),
				softTakeoverTransaction(bound.name, sameControl(args, bound, {{QStringLiteral("enabled"), wasEnabled},
					{QStringLiteral("target"), static_cast<double>(wasTarget)}}), wasEnabled, wasTarget));
		}
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}

/*! Whether a feedback call would change anything this command owns. Turning
 *  feedback ON performs up to three writes in MidiController::setFeedbackEnabled():
 *  the flag itself, the port's output MODE (a port that is not output-enabled is
 *  moved to Duplex, because a port that cannot carry the write would drop it),
 *  and the port's output CHANNEL (pointed at the channel the control receives
 *  on, or MidiPort::processOutEvent would filter the write out as "not the
 *  channel the user selected"). The flag and the port mode are serialized in the
 *  project, and so is the channel, so a call that would perform ANY of the three
 *  is a change - including a re-enable after the control was re-learned onto
 *  another channel: the flag is already on, but the output channel still points
 *  at the old one and the LED would light on the wrong channel. Read before the
 *  write, so a call that changes nothing writes nothing (the mixer.cue_send
 *  rule). */
bool feedbackWouldChange(const MidiController& controller, bool enabled)
{
	if (controller.feedbackEnabled() != enabled) { return true; }
	if (!enabled) { return false; }
	const MidiPort& port = controller.midiPort();
	return !port.isOutputEnabled()
		|| (port.inputChannel() > 0 && port.outputChannel() != port.inputChannel());
}

void registerControllerFeedback(ControlRegistry& registry)
{
	ControlCommand cmd;
	cmd.id = QStringLiteral("controller.feedback");
	cmd.group = QStringLiteral("controller");
	cmd.verb = QStringLiteral("feedback");
	cmd.description = QStringLiteral("Turn LED/feedback output on or off for one MIDI-bound "
		"control (named as controller.soft_takeover names it). With feedback on, every control-change that moves the model is written back "
		"to the controller as a control-change on the channel the hardware transmits on, so a "
		"motorised fader or a lit ring follows the value the project holds - including after a "
		"project load, a MIDI-learn binding or an automation step. Enabling it also moves the "
		"control's MIDI port to Duplex mode, because a port that is not output-enabled cannot "
		"carry the write; that port mode is serialized in the project, which is why this "
		"command records a transaction. 'written' reports whether THIS call's own feedback "
		"write was handed to the port's output path, and 'output_events_written' is the port's "
		"own count of control-changes that reached the MIDI client - 'written': false with a "
		"port that is not output-enabled is the honest answer, not an error. Without a real "
		"controller attached nothing consumes the bytes; the count is a write to the client, "
		"not a proof that a lamp lit.");
	cmd.argsSchema = objectSchema({
		{QStringLiteral("control"), stringProperty()}, {QStringLiteral("track"), stringProperty()},
		{QStringLiteral("param"), stringProperty()}, {QStringLiteral("index"), integerProperty()}, {QStringLiteral("parameter"), stringProperty()},
		{QStringLiteral("enabled"), booleanProperty()},
	});
	cmd.resultSchema = feedbackSchema();
	// SPEC A16: the flag AND the port mode are serialized in the project, so this
	// mutates; neither is inside a journal checkpoint, so the row is a snapshot with
	// reversible=false (ControlReversibilityTableController.cpp).
	cmd.mutating = true;
	cmd.handler = [](const QJsonObject& args) {
		ControlResult error;
		const BoundControl bound = boundControlOf(args, &error);
		if (bound.controller == nullptr) { return error; }

		const bool wasEnabled = bound.controller->feedbackEnabled();
		const MidiPort::Mode wasMode = bound.controller->midiPort().mode();
		// The measurement bracket: the port's own count of events that reached
		// the MIDI client, read before and after. 'written' is the delta, so it
		// is the port's number and not this handler's claim.
		const quint64 writesBefore = bound.controller->midiPort().outputEventsWritten();

		const bool wanted = args.contains(QStringLiteral("enabled"))
			? args.value(QStringLiteral("enabled")).toBool() : true;
		// A call the control already satisfies writes nothing - no feedback
		// control-change the hardware did not ask for, no dirty mark and no
		// transaction. What the control owns is the flag, the port mode and the
		// port's output channel (see feedbackWouldChange), so a re-enable that
		// has to realign the channel is still a change.
		const bool changed = feedbackWouldChange(*bound.controller, wanted);
		if (changed)
		{
			bound.controller->setFeedbackEnabled(wanted);
			if (Engine::getSong() != nullptr) { Engine::getSong()->setModified(); }
		}

		const quint64 writesAfter = bound.controller->midiPort().outputEventsWritten();

		QJsonObject result = controlState(bound);
		result.insert(QStringLiteral("changed"), changed);
		result.insert(QStringLiteral("written"), writesAfter > writesBefore);
		result.insert(QStringLiteral("mode"),
			bound.controller->midiPort().mode() == MidiPort::Mode::Duplex
				? QStringLiteral("duplex") : QStringLiteral("not-duplex"));
		if (changed)
		{
			result.insert(QStringLiteral("__transaction"),
				transactionPayload(
					QJsonObject{{QStringLiteral("control"), bound.name},
						{QStringLiteral("feedback"), wasEnabled},
						{QStringLiteral("port_mode"), static_cast<int>(wasMode)}},
					QStringLiteral("controller.feedback"),
					sameControl(args, bound, {{QStringLiteral("enabled"), wasEnabled}}),
					false,
					QStringLiteral("the flag and the port mode are serialized in the project "
						"through the model's own <connection> element; neither is inside a "
						"ProjectJournal checkpoint, so the inverse is the recorded command")));
		}
		return ControlResult::success(result);
	};
	registry.registerCommand(cmd);
}


} // namespace


void registerControllerSurfaceCommands(ControlRegistry& registry)
{
	registerControllerSurfaceState(registry);
	registerControllerSoftTakeover(registry);
	registerControllerFeedback(registry);
	// The four file verbs of the group live in their own translation unit, split
	// off at the file-length ratchet: they touch the template store and no
	// controller or model (src/core/ControlCommandsControllerTemplates.cpp).
	registerControllerTemplateCommands(registry);
}


} // namespace lmms
