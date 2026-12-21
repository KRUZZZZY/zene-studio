/*
 * ControlCommandsSongController.cpp - songcontroller.list / add / remove / param_set / connect / disconnect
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

// The song's controllers - the LFO and peak controllers of the Controller Rack, which any knob can be connected
// to - had no command: nothing in the surface called Song::addController or read Song::controllers(), and
// modulator.* is the fork's own modulator model, not these (Rune W7). The commands here list them, add,
// remove, rename and reorder them, write an LFO's knobs and connect or disconnect a parameter.
//
// Every write is ONE action step that addresses the controller by its place in the list and the parameter by the
// arguments that named it, never by pointer: an undo of `add` deletes the controller and a redo makes a new object,
// so a step holding the old one (or a journal checkpoint of one of its models) would reach freed memory or nothing.

#include <algorithm>
#include <cmath>
#include <cstddef>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

#include "AutomatableModel.h"
#include "ControlAutomationSupport.h"
#include "ControlCommandDef.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlReversibility.h"
#include "ControlVocabulary.h"
#include "Controller.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "Engine.h"
#include "Song.h"

namespace lmms
{

using namespace control;

namespace
{

using Type = Controller::ControllerType;

//! The names an LFO controller's knobs are saved under, in the order LfoController declares (and so creates) them.
const char* const LfoParamNames[] = {"base", "speed", "amount", "phase", "wave", "multiplier"};
constexpr int LfoParamCount = 6;

QString typeName(Type type)
{
	switch (type)
	{
		case Type::Lfo: return QStringLiteral("lfo");
		case Type::Peak: return QStringLiteral("peak");
		case Type::Midi: return QStringLiteral("midi");
		default: return QStringLiteral("dummy");
	}
}

/*! An LFO controller's knobs, in LfoParamNames' order; empty for any other controller (a peak controller's knobs are
 *  its Peak Controller effect's own: plugin.param_get reaches them). The models are the controller's direct children
 *  in the order it creates them; a count other than the six expected answers nothing rather than a wrong pairing. */
QVector<AutomatableModel*> lfoModels(const Controller* controller)
{
	if (controller->type() != Type::Lfo) { return {}; }
	QVector<AutomatableModel*> models;
	for (QObject* child : controller->children())
	{
		if (auto* model = dynamic_cast<AutomatableModel*>(child)) { models.append(model); }
	}
	return models.size() == LfoParamCount ? models : QVector<AutomatableModel*>();
}

QString kindOf(const AutomatableModel* model)
{
	return dynamic_cast<const IntModel*>(model) != nullptr ? QStringLiteral("int") : QStringLiteral("float");
}

QJsonObject paramJson(const QString& name, const AutomatableModel* model)
{
	return QJsonObject{{QStringLiteral("param"), name}, {QStringLiteral("display_name"), model->displayName()},
		{QStringLiteral("type"), kindOf(model)},
		{QStringLiteral("value"), static_cast<double>(model->value<float>())},
		{QStringLiteral("min"), static_cast<double>(model->minValue<float>())},
		{QStringLiteral("max"), static_cast<double>(model->maxValue<float>())},
		{QStringLiteral("step"), static_cast<double>(model->step<float>())}};
}

QJsonObject controllerJson(int index, const Controller* controller)
{
	QJsonArray params;
	const QVector<AutomatableModel*> models = lfoModels(controller);
	for (int i = 0; i < models.size(); ++i) { params.append(paramJson(QLatin1String(LfoParamNames[i]), models.at(i))); }
	return QJsonObject{{QStringLiteral("index"), index}, {QStringLiteral("name"), controller->name()},
		{QStringLiteral("type"), typeName(controller->type())},
		{QStringLiteral("connections"), controller->connectionCount()}, {QStringLiteral("params"), params}};
}

//! The controller at place \a index of the song's list, or nullptr.
Controller* controllerAt(int index)
{
	const ControllerVector& controllers = Engine::getSong()->controllers();
	return index >= 0 && index < static_cast<int>(controllers.size()) ? controllers.at(static_cast<std::size_t>(index)) : nullptr;
}

//! The controller `index` names; nullptr with \a error filled when there is none there.
Controller* resolveController(const QJsonObject& args, int* index, ControlResult* error)
{
	const QJsonValue given = args.value(QStringLiteral("index"));
	*index = given.isDouble() && std::floor(given.toDouble()) == given.toDouble() ? given.toInt(-1) : -1;
	Controller* controller = controllerAt(*index);
	if (controller == nullptr)
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("there is no controller at index %1 (the song has %2; songcontroller.list numbers them from 0)")
				.arg(given.toVariant().toString()).arg(Engine::getSong()->controllers().size()));
	}
	return controller;
}

ControlResult listControllers(const QJsonObject&)
{
	QJsonArray rows;
	const ControllerVector& controllers = Engine::getSong()->controllers();
	for (std::size_t i = 0; i < controllers.size(); ++i) { rows.append(controllerJson(static_cast<int>(i), controllers.at(i))); }
	return ControlResult::success({{QStringLiteral("count"), rows.size()}, {QStringLiteral("controllers"), rows}});
}

// ---------------------------------------------------------------------------
// add / remove
// ---------------------------------------------------------------------------

//! The controller's saved form (Controller::saveState), the document an undo or a redo makes it again from.
QString savedForm(Controller* controller)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("controllers"));
	doc.appendChild(parent);
	controller->saveState(doc, parent);
	return doc.toString(-1);
}

//! Makes the controller \a saved describes again, at place \a index.
void restoreAt(const QString& saved, int index)
{
	QDomDocument doc;
	doc.setContent(saved);
	Song* song = Engine::getSong();
	Controller* controller = Controller::create(doc.documentElement().firstChildElement(), song);
	if (controller != nullptr) { song->insertController(controller, static_cast<std::size_t>(index)); }
}

//! Removes the controller at \a index, unless a parameter is connected to it now (a step never drops a connection).
void removeAt(int index)
{
	Controller* controller = controllerAt(index);
	if (controller != nullptr && controller->connectionCount() == 0) { Engine::getSong()->removeController(controller); }
}

ControlResult addController(const QJsonObject& args)
{
	const QString type = args.value(QStringLiteral("type")).toString(QStringLiteral("lfo"));
	if (type != QLatin1String("lfo"))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("songcontroller.add makes an 'lfo' "
			"controller only (a peak controller comes with its Peak Controller effect: plugin.load), not '%1'").arg(type));
	}
	Song* song = Engine::getSong();
	Controller* controller = Controller::create(Type::Lfo, song);
	const QString name = args.value(QStringLiteral("name")).toString();
	if (!name.isEmpty()) { controller->setName(name); }
	song->addController(controller);
	const int index = static_cast<int>(song->controllers().size()) - 1;
	const QString saved = savedForm(controller);
	addUndoStep([index]() { removeAt(index); }, [saved, index]() { restoreAt(saved, index); });
	QJsonObject result = controllerJson(index, controller);
	result.insert(QStringLiteral("__transaction"), transactionPayload(QJsonObject{{QStringLiteral("index"), index}},
		QStringLiteral("songcontroller.remove"), QJsonObject{{QStringLiteral("index"), index}}, true,
		QStringLiteral("action checkpoint: the recorded undo step removes the controller again")));
	return ControlResult::success(result);
}

//! The typed refusal for removing \a controller, or an empty message when it may go.
QString removalRefusal(const Controller* controller)
{
	if (controller->type() != Type::Lfo)
	{
		return QStringLiteral("'%1' is a %2 controller, which songcontroller.remove does not remove (a peak controller goes "
			"with its Peak Controller effect: plugin.unload)").arg(controller->name(), typeName(controller->type()));
	}
	if (controller->connectionCount() > 0)
	{
		return QStringLiteral("'%1' has %2 connected parameter(s); removing it would drop them with no way back. "
			"Disconnect each first (songcontroller.disconnect)").arg(controller->name()).arg(controller->connectionCount());
	}
	return QString();
}

ControlResult removeController(const QJsonObject& args)
{
	ControlResult error;
	int index = -1;
	Controller* controller = resolveController(args, &index, &error);
	if (controller == nullptr) { return error; }
	const QString refusal = removalRefusal(controller);
	if (!refusal.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, refusal); }
	const QString saved = savedForm(controller);
	QJsonObject result = controllerJson(index, controller);
	const QJsonObject before = result;
	Engine::getSong()->removeController(controller);
	addUndoStep([saved, index]() { restoreAt(saved, index); }, [index]() { removeAt(index); });
	result.insert(QStringLiteral("removed"), true);
	result.insert(QStringLiteral("count"), static_cast<int>(Engine::getSong()->controllers().size()));
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, QStringLiteral("songcontroller.add"),
		QJsonObject{{QStringLiteral("type"), QStringLiteral("lfo")}, {QStringLiteral("name"), before.value(QStringLiteral("name"))}}, true,
		QStringLiteral("action checkpoint: the recorded undo step makes the controller again from its saved form, at "
			"the place it had")));
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// rename / move
// ---------------------------------------------------------------------------

void renameAt(int index, const QString& name)
{
	if (Controller* controller = controllerAt(index)) { controller->setName(name); emit controller->dataChanged(); }
}

ControlResult renameController(const QJsonObject& args)
{
	ControlResult error;
	int index = -1;
	Controller* controller = resolveController(args, &index, &error);
	if (controller == nullptr) { return error; }
	const QString name = args.value(QStringLiteral("name")).toString();
	if (name.trimmed().isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'name' must not be empty"));
	}
	const QString previous = controller->name();
	const bool changed = name != previous;
	if (changed)
	{
		renameAt(index, name);
		addUndoStep([index, previous]() { renameAt(index, previous); }, [index, name]() { renameAt(index, name); });
		Engine::getSong()->setModified();
	}
	QJsonObject result = controllerJson(index, controller);
	result.insert(QStringLiteral("previous"), previous);
	result.insert(QStringLiteral("changed"), changed);
	if (!changed) { return ControlResult::success(result); }
	const QJsonObject before{{QStringLiteral("index"), index}, {QStringLiteral("name"), previous}};
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, QStringLiteral("songcontroller.rename"), before,
		true, QStringLiteral("action checkpoint: the recorded undo step gives the previous name back")));
	return ControlResult::success(result);
}

void moveStep(int from, int to)
{
	Engine::getSong()->moveController(static_cast<std::size_t>(from), static_cast<std::size_t>(to));
}

ControlResult moveController(const QJsonObject& args)
{
	ControlResult error;
	int from = -1;
	Controller* controller = resolveController(args, &from, &error);
	if (controller == nullptr) { return error; }
	const int to = args.value(QStringLiteral("to")).toInt(-1);
	const int count = static_cast<int>(Engine::getSong()->controllers().size());
	if (to < 0 || to >= count)
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'to' is a place in the list, 0..%1").arg(count - 1));
	}
	const bool changed = from != to;
	if (changed)
	{
		moveStep(from, to);
		addUndoStep([from, to]() { moveStep(to, from); }, [from, to]() { moveStep(from, to); });
	}
	QJsonObject result = controllerJson(to, controller);
	result.insert(QStringLiteral("previous"), from);
	result.insert(QStringLiteral("changed"), changed);
	if (!changed) { return ControlResult::success(result); }
	const QJsonObject inverse{{QStringLiteral("index"), to}, {QStringLiteral("to"), from}};
	result.insert(QStringLiteral("__transaction"), transactionPayload(inverse, QStringLiteral("songcontroller.move"), inverse,
		true, QStringLiteral("action checkpoint: the recorded undo step moves the controller back to its place")));
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// param_set
// ---------------------------------------------------------------------------

//! The knob \a name of the controller at \a index, or nullptr.
AutomatableModel* paramModel(int index, const QString& name)
{
	Controller* controller = controllerAt(index);
	const QVector<AutomatableModel*> models = controller != nullptr ? lfoModels(controller) : QVector<AutomatableModel*>();
	for (int i = 0; i < models.size(); ++i)
	{
		if (name == QLatin1String(LfoParamNames[i])) { return models.at(i); }
	}
	return nullptr;
}

void writeParam(int index, const QString& name, float value)
{
	if (AutomatableModel* model = paramModel(index, name)) { model->setValue(value); }
}

//! invalid_args for a value the knob cannot take as given - not a number, not whole for a whole-number knob, or
//! outside its range. Nothing is clamped or rounded silently.
bool valueRefused(const QJsonValue& given, const AutomatableModel* model, ControlResult* error)
{
	const double value = given.toDouble();
	if (!given.isDouble() || !std::isfinite(value))
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'value' must be a number"));
		return true;
	}
	if (kindOf(model) == QLatin1String("int") && std::floor(value) != value)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' takes a whole number, got %2").arg(model->displayName()).arg(value));
		return true;
	}
	if (value < static_cast<double>(model->minValue<float>()) || value > static_cast<double>(model->maxValue<float>()))
	{
		*error = automatableRangeRefusal(model, value);
		return true;
	}
	return false;
}

ControlResult paramSet(const QJsonObject& args)
{
	ControlResult error;
	int index = -1;
	Controller* controller = resolveController(args, &index, &error);
	if (controller == nullptr) { return error; }
	const QString name = args.value(QStringLiteral("param")).toString();
	AutomatableModel* model = paramModel(index, name);
	if (model == nullptr)
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("controller %1 ('%2', %3) has no knob '%4' "
			"(an lfo has base, speed, amount, phase, wave, multiplier; other controllers have none here)")
			.arg(index).arg(controller->name(), typeName(controller->type()), name));
	}
	if (valueRefused(args.value(QStringLiteral("value")), model, &error)) { return error; }
	const float value = static_cast<float>(args.value(QStringLiteral("value")).toDouble());
	const float previous = model->value<float>();
	const bool changed = value != previous;
	if (changed)
	{
		model->setValue(value);
		addUndoStep([index, name, previous]() { writeParam(index, name, previous); },
			[index, name, value]() { writeParam(index, name, value); });
		Engine::getSong()->setModified();
	}
	QJsonObject result = paramJson(name, model);
	result.insert(QStringLiteral("index"), index);
	result.insert(QStringLiteral("previous"), static_cast<double>(previous));
	result.insert(QStringLiteral("changed"), changed);
	// The value the knob has: no step and no record (a record with an inverse and no step blocks control.undo).
	if (!changed) { return ControlResult::success(result); }
	const QJsonObject before{{QStringLiteral("index"), index}, {QStringLiteral("param"), name},
		{QStringLiteral("value"), static_cast<double>(previous)}};
	result.insert(QStringLiteral("__transaction"), transactionPayload(before, QStringLiteral("songcontroller.param_set"), before,
		true, QStringLiteral("action checkpoint: the recorded undo step writes the previous value back")));
	return ControlResult::success(result);
}

// ---------------------------------------------------------------------------
// connect / disconnect
// ---------------------------------------------------------------------------

//! The parameter a call names, as controller.map takes it: track + parameter (automation.*'s address), else 'target'
//! (the name controller.surface_state shows). \a error may be null: a step that finds nothing does nothing.
AutomatableModel* parameterOf(const QJsonObject& args, ControlResult* error)
{
	ControlResult ignored;
	ControlResult* out = error != nullptr ? error : &ignored;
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
		*out = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no parameter named '%1' (give track + "
			"parameter, or the name controller.surface_state shows)").arg(name));
	}
	return model;
}

//! The arguments of \a args that name the parameter, for a step to find it again.
QJsonObject addressOf(const QJsonObject& args)
{
	QJsonObject address;
	for (const char* key : {"track", "parameter", "target"})
	{
		if (args.contains(QLatin1String(key))) { address.insert(QLatin1String(key), args.value(QLatin1String(key))); }
	}
	return address;
}

//! The place in the song's list of the controller \a model is connected to, or -1 (no connection, or a MIDI mapping).
int connectedIndex(const AutomatableModel* model)
{
	ControllerConnection* connection = model->controllerConnection();
	if (connection == nullptr) { return -1; }
	const ControllerVector& controllers = Engine::getSong()->controllers();
	const auto found = std::find(controllers.begin(), controllers.end(), connection->getController());
	return found != controllers.end() ? static_cast<int>(found - controllers.begin()) : -1;
}

void connectStep(const QJsonObject& address, int index)
{
	AutomatableModel* model = parameterOf(address, nullptr);
	Controller* controller = controllerAt(index);
	if (model == nullptr || controller == nullptr || model->controllerConnection() != nullptr) { return; }
	model->setControllerConnection(new ControllerConnection(controller));
}

void disconnectStep(const QJsonObject& address, int index)
{
	AutomatableModel* model = parameterOf(address, nullptr);
	if (model != nullptr && connectedIndex(model) == index) { model->setControllerConnection(nullptr); }
}

QJsonObject connectionJson(const QJsonObject& address, const AutomatableModel* model, int index)
{
	QJsonObject result = address;
	result.insert(QStringLiteral("control"), model->fullDisplayName());
	result.insert(QStringLiteral("index"), index);
	result.insert(QStringLiteral("connected"), connectedIndex(model) == index && index >= 0);
	return result;
}

//! Why \a model cannot be connected to \a controller, or an empty message.
QString connectRefusal(const AutomatableModel* model, const Controller* controller)
{
	if (controller->type() == Type::Dummy)
	{
		return QStringLiteral("that place holds no controller (one the project file named could not be made)");
	}
	if (model->controllerConnection() != nullptr)
	{
		return QStringLiteral("'%1' is already connected to a controller or mapped to MIDI; take that off first "
			"(songcontroller.disconnect, controller.unmap)").arg(model->fullDisplayName());
	}
	if (controller->hasModel(model))
	{
		return QStringLiteral("'%1' is a knob of that controller, or of one it is driven by: the connection would feed "
			"the controller from itself").arg(model->fullDisplayName());
	}
	return QString();
}

ControlResult connectParameter(const QJsonObject& args)
{
	ControlResult error;
	int index = -1;
	Controller* controller = resolveController(args, &index, &error);
	if (controller == nullptr) { return error; }
	AutomatableModel* model = parameterOf(args, &error);
	if (model == nullptr) { return error; }
	const QString refusal = connectRefusal(model, controller);
	if (!refusal.isEmpty()) { return ControlResult::failure(ControlErrorKind::Refused, refusal); }
	const QJsonObject address = addressOf(args);
	model->setControllerConnection(new ControllerConnection(controller));
	addUndoStep([address, index]() { disconnectStep(address, index); }, [address, index]() { connectStep(address, index); });
	Engine::getSong()->setModified();
	QJsonObject result = connectionJson(address, model, index);
	result.insert(QStringLiteral("__transaction"), transactionPayload(address, QStringLiteral("songcontroller.disconnect"), address,
		true, QStringLiteral("action checkpoint: the recorded undo step takes the connection off again")));
	return ControlResult::success(result);
}

ControlResult disconnectParameter(const QJsonObject& args)
{
	ControlResult error;
	AutomatableModel* model = parameterOf(args, &error);
	if (model == nullptr) { return error; }
	const int index = connectedIndex(model);
	if (index < 0)
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("'%1' is not connected to a song controller "
			"(a MIDI mapping is controller.unmap's)").arg(model->fullDisplayName()));
	}
	const QJsonObject address = addressOf(args);
	model->setControllerConnection(nullptr);
	addUndoStep([address, index]() { connectStep(address, index); }, [address, index]() { disconnectStep(address, index); });
	Engine::getSong()->setModified();
	QJsonObject result = connectionJson(address, model, index);
	QJsonObject inverse = address;
	inverse.insert(QStringLiteral("index"), index);
	result.insert(QStringLiteral("__transaction"), transactionPayload(inverse, QStringLiteral("songcontroller.connect"), inverse,
		true, QStringLiteral("action checkpoint: the recorded undo step connects the parameter to the same controller again")));
	return ControlResult::success(result);
}

void add(ControlRegistry& registry, const char* verb, bool mutating, const QString& description, const QJsonObject& args,
	ControlResult (*handler)(const QJsonObject&))
{
	defineCommandWithSchema(registry, QStringLiteral("songcontroller.") + QLatin1String(verb), description, args, mutating, handler);
}

} // namespace

void registerSongControllerCommands(ControlRegistry& registry)
{
	const QString row = QStringLiteral(" A controller's row: `index` (its place in the list, from 0 - the number every "
		"other songcontroller.* command takes, and the one a saved connection names), `name`, `type` (lfo, peak, midi, "
		"dummy), `connections` (how many parameters it drives) and `params`.");
	const QString knobs = QStringLiteral(" An lfo's knobs: base (0..1), speed, amount (-1..1), phase (degrees), wave "
		"(0 sine, 1 triangle, 2 saw, 3 square, 4 moog saw, 5 exponential, 6 white noise, 7 user wave) and multiplier "
		"(0 x1, 1 x100, 2 /100) - the names the project file saves them under.");
	const QJsonObject index = integerProperty();
	const QJsonObject which{{QStringLiteral("track"), stringProperty()}, {QStringLiteral("parameter"), stringProperty()},
		{QStringLiteral("target"), stringProperty()}};

	add(registry, "list", false, QStringLiteral("The song's controllers - the Controller Rack's LFO controllers and the "
		"peak controllers its Peak Controller effects publish - in the order the project keeps them.") + row
		+ QStringLiteral(" `params` lists an lfo's knobs with `param`, `display_name`, `type` (float, int), `value`, "
		"`min`, `max` and `step`; it is empty for the other types (a peak controller's knobs are its effect's: "
		"plugin.param_get).") + knobs + QStringLiteral(" Read-only."), objectSchema({}), listControllers);
	add(registry, "add", true, QStringLiteral("Add an LFO controller at the end of the song's list ('type' is 'lfo', the "
		"default and the only one this makes; 'name' is optional - the engine numbers it otherwise). The reply is its "
		"row.") + row + QStringLiteral(" One undo step."),
		objectSchema({{QStringLiteral("type"), enumProperty({QStringLiteral("lfo")})}, {QStringLiteral("name"), stringProperty()}}),
		addController);
	add(registry, "remove", true, QStringLiteral("Remove the LFO controller at 'index'. Refused, with nothing removed, "
		"while a parameter is connected to it (disconnect each first: a removal would drop the connections with no way "
		"back) and for a controller that is not an lfo (a peak controller goes with its effect). The controllers after "
		"it move down one place. One undo step, which makes the controller again from its saved form at the same "
		"place."), objectSchema({{QStringLiteral("index"), index}}, {QStringLiteral("index")}), removeController);
	add(registry, "rename", true, QStringLiteral("Give the controller at 'index' the name 'name' (any type of controller). "
		"The reply is its row with `previous` and `changed`. One undo step; none when it already has that name."),
		objectSchema({{QStringLiteral("index"), index}, {QStringLiteral("name"), stringProperty()}},
			{QStringLiteral("index"), QStringLiteral("name")}), renameController);
	add(registry, "move", true, QStringLiteral("Move the controller at 'index' to place 'to' of the list; the ones between "
		"close up, and what each one drives stays as it is. The reply is its row at its new `index`, with `previous` (the "
		"place it had) and `changed`. One undo step; none when it is already there."),
		objectSchema({{QStringLiteral("index"), index}, {QStringLiteral("to"), index}},
			{QStringLiteral("index"), QStringLiteral("to")}), moveController);
	add(registry, "param_set", true, QStringLiteral("Set one knob of the LFO controller at 'index'.") + knobs
		+ QStringLiteral(" 'value' is a number inside the knob's range (a whole number for wave and multiplier); "
		"anything else is refused invalid_args and nothing is written - no clamping. The reply reads the knob back with "
		"`previous` and `changed`. One undo step; none when the knob already has that value."),
		objectSchema({{QStringLiteral("index"), index}, {QStringLiteral("param"), stringProperty()},
			{QStringLiteral("value"), numberProperty()}},
			{QStringLiteral("index"), QStringLiteral("param"), QStringLiteral("value")}), paramSet);
	QJsonObject connectArgs = which;
	connectArgs.insert(QStringLiteral("index"), index);
	add(registry, "connect", true, QStringLiteral("Connect a parameter to the controller at 'index', so the controller "
		"drives it: the parameter as automation.* addresses it (track + parameter) or by the name "
		"controller.surface_state shows ('target'). Refused, with nothing changed, when the parameter already has a "
		"connection or a MIDI mapping (take it off first) and when it is a knob of that controller itself. The reply "
		"gives `control` (the parameter's full name), `index` and `connected`. One undo step."),
		objectSchema(connectArgs, {QStringLiteral("index")}), connectParameter);
	add(registry, "disconnect", true, QStringLiteral("Take a parameter's connection to a song controller off (the "
		"parameter addressed as songcontroller.connect takes it). not_found when it has none; a MIDI mapping is "
		"controller.unmap's. The reply gives `control`, the `index` of the controller it was connected to and "
		"`connected` (false). One undo step, which connects it to the same controller again."),
		objectSchema(which), disconnectParameter);
}

} // namespace lmms
