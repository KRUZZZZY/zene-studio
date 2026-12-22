/*
 * ControlCommandsSongControllerConnect.cpp - songcontroller.connect / disconnect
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

// The two commands that tie a parameter to one of the song's controllers. A step finds the parameter again by the
// arguments that named it and the controller by its place, never by pointer (ControlCommandsSongController.cpp says why).

#include <algorithm>

#include <QJsonObject>

#include "AutomatableModel.h"
#include "ControlAutomationSupport.h"
#include "ControlCommandsSongControllerShared.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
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
using namespace songcontroller;

namespace
{

//! The parameter a call names, as controller.map takes it: track + parameter (automation.*'s address), else 'target'
//! (the name controller.surface_state shows). \a error may be null: a step that finds nothing does nothing.
AutomatableModel* parameterOf(const QJsonObject& args, ControlResult* error)
{
	ControlResult ignored;
	ControlResult* out = error != nullptr ? error : &ignored;
	if (args.contains(QStringLiteral("param")))
	{
		return trackKnob(args.value(QStringLiteral("track")).toString(), args.value(QStringLiteral("param")).toString(), out);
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
		*out = ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no parameter named '%1' (give track + "
			"parameter, or the name controller.surface_state shows)").arg(name));
	}
	return model;
}

//! The arguments of \a args that name the parameter, for a step to find it again.
QJsonObject addressOf(const QJsonObject& args)
{
	QJsonObject address;
	for (const char* key : {"track", "param", "parameter", "target"})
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
	if (controller->type() == Controller::ControllerType::Dummy)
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

} // namespace

ControlResult songcontroller::connectParameter(const QJsonObject& args)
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

ControlResult songcontroller::disconnectParameter(const QJsonObject& args)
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

} // namespace lmms
