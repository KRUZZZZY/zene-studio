/*
 * ControlControllerEvents.cpp - the `parameter_moved` event (see ControlControllerEvents.h).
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

#include "ControlControllerEvents.h"

#include <map>
#include <memory>

#include <QCoreApplication>
#include <QJsonObject>
#include <QTimer>

#include "ControlEventHub.h"
#include "ControlRegistryGroups.h"
#include "ControllerConnection.h"
#include "ControllerSurface.h"
#include "MidiController.h"
#include "MidiLearn.h"

namespace lmms::control
{

namespace
{

constexpr int ControllerPollMs = 50;

//! Where each mapping stood at the last look. The key is only compared, never followed: a mapping made since at the same
//! address is at worst one event more.
using Positions = std::map<const ControllerConnection*, float>;

void publishMove(const ControllerConnection* connection, const MidiController& controller, float position)
{
	const AutomatableModel* model = ControllerSurface::modelOfConnection(connection);
	if (model == nullptr) { return; }
	QJsonObject body = controllerAddressOf(model);
	body.insert(QStringLiteral("control"), model->fullDisplayName());
	body.insert(QStringLiteral("display_name"), model->displayName());
	body.insert(QStringLiteral("channel"), controller.midiPort().inputChannel());
	body.insert(QStringLiteral("controller"), controller.midiPort().inputController());
	body.insert(QStringLiteral("value"), static_cast<double>(valueAtControllerPosition(*model, position)));
	ControlEventHub::publishInterfaceEvent(QStringLiteral("parameter_moved"), body);
}

void look(Positions* last, bool publish)
{
	Positions now;
	for (ControllerConnection* connection : ControllerConnection::connections())
	{
		const auto* controller = dynamic_cast<const MidiController*>(connection->getController());
		if (controller == nullptr) { continue; }
		const float position = controller->position();
		now[connection] = position;
		const auto before = last->find(connection);
		if (publish && (before == last->end() || before->second != position)) { publishMove(connection, *controller, position); }
	}
	last->swap(now);
}

} // namespace

void ensureControllerEvents()
{
	static QTimer* timer = nullptr;
	if (timer != nullptr || QCoreApplication::instance() == nullptr) { return; }
	timer = new QTimer(QCoreApplication::instance());
	auto last = std::make_shared<Positions>();
	look(last.get(), false);
	QObject::connect(timer, &QTimer::timeout, timer, [last] { look(last.get(), true); });
	timer->start(ControllerPollMs);
}

} // namespace lmms::control
