/*
 * ControlFrontEnd.cpp - hand an interface command to the front end in another process (ControlFrontEnd.h)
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

#include "ControlFrontEnd.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QCoreApplication>
#include <QMetaObject>
#include <QStringList>
#include <QTimer>

#include "ControlDeferred.h"
#include "ControlEventHub.h"
#include "ControlInterfaceRequirement.h"

namespace lmms::control
{

namespace
{

ControlResult refused(const QString& why)
{
	return ControlResult::failure(ControlErrorKind::Refused, why);
}

//! The first of @a handles that cannot be handed over, with the reason; empty when every one can.
QString firstUnfitHandle(const ControlRegistry& registry, const QJsonArray& handles)
{
	for (const QJsonValue& value : handles)
	{
		const ControlCommand* command = registry.command(value.toString());
		if (command == nullptr) { return QStringLiteral("there is no command '%1'").arg(value.toString()); }
		if (!FrontEnd::isDelegable(*command))
		{
			return QStringLiteral("'%1' is answered by the engine: a front end can take only a command that requires the interface and "
				"changes no project state (interface.get_state lists them as 'delegable')").arg(command->id);
		}
	}
	return {};
}

bool isAction(const QJsonValue& action)
{
	return !action.toObject().value(QStringLiteral("id")).toString().isEmpty();
}

} // namespace

FrontEnd& FrontEnd::instance()
{
	static FrontEnd s_instance;
	return s_instance;
}

bool FrontEnd::isDelegable(const ControlCommand& command)
{
	return !command.mutating && command.requiresDecl.contains(InterfaceRequirement);
}

bool FrontEnd::handles(const QString& command) const
{
	const std::lock_guard<std::mutex> lock(m_handlesMutex);
	return m_handles.contains(command);
}

ControlResult FrontEnd::attach(const ControlRegistry& registry, const QString& name, const QJsonArray& handles, const QJsonArray& actions)
{
	if (interfaceAvailable()) { return refused(QStringLiteral("this instance has a window of its own, which answers the interface commands")); }
	if (m_connection != 0) { return ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("the front end '%1' is attached").arg(m_name)); }
	const quint64 connection = ControlEventHub::currentConnectionKey();
	if (connection == 0 || !ControlEventHub::instance().isSubscribed(connection))
	{
		return refused(QStringLiteral("a front end is sent its requests as events: call events.subscribe on this connection first"));
	}
	const QString unfit = firstUnfitHandle(registry, handles);
	if (!unfit.isEmpty()) { return ControlResult::failure(ControlErrorKind::InvalidArgs, unfit); }
	if (actions.size() > MaxActions || !std::all_of(actions.begin(), actions.end(), isAction))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'actions' is at most %1 objects, each with an 'id'").arg(MaxActions));
	}
	{
		const std::lock_guard<std::mutex> lock(m_handlesMutex);
		for (const QJsonValue& value : handles) { m_handles.insert(value.toString()); }
	}
	m_name = name;
	m_actions = actions;
	m_connection = connection;
	return ControlResult::success(state(registry));
}

ControlResult FrontEnd::detach()
{
	if (m_connection == 0 || m_connection != ControlEventHub::currentConnectionKey())
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("this connection is no attached front end"));
	}
	const QString name = m_name;
	forget(QStringLiteral("the front end '%1' detached before it answered").arg(name));
	return ControlResult::success({{QStringLiteral("detached"), true}, {QStringLiteral("name"), name}});
}

ControlResult FrontEnd::reply(const QString& request, const ControlResult& answer)
{
	if (m_connection == 0 || m_connection != ControlEventHub::currentConnectionKey())
	{
		return refused(QStringLiteral("only the attached front end answers a request, on the connection it attached with"));
	}
	if (!m_pending.contains(request))
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("no request '%1' is waiting: it was answered, or took "
			"longer than %2 ms").arg(request).arg(ReplyTimeoutMs));
	}
	finishLater(request, answer);
	return ControlResult::success({{QStringLiteral("request"), request}});
}

QJsonObject FrontEnd::state(const ControlRegistry& registry) const
{
	QStringList delegable;
	for (const QString& id : registry.commandIds())
	{
		if (isDelegable(*registry.command(id))) { delegable.append(id); }
	}
	QStringList handled;
	{
		const std::lock_guard<std::mutex> lock(m_handlesMutex);
		handled = m_handles.values();
	}
	handled.sort();
	return {{QStringLiteral("attached"), m_connection != 0}, {QStringLiteral("window"), interfaceAvailable()}, {QStringLiteral("name"), m_name},
		{QStringLiteral("handles"), QJsonArray::fromStringList(handled)}, {QStringLiteral("actions"), m_actions},
		{QStringLiteral("delegable"), QJsonArray::fromStringList(delegable)}, {QStringLiteral("waiting"), static_cast<int>(m_pending.size())},
		{QStringLiteral("reply_timeout_ms"), ReplyTimeoutMs}};
}

ControlResult FrontEnd::delegate(const QString& command, const QJsonObject& args)
{
	if (ControlEventHub::currentConnectionKey() == m_connection)
	{
		// Its reply would wait for a reply this same connection cannot send while it waits.
		return refused(QStringLiteral("this connection is the front end that answers '%1'").arg(command));
	}
	auto deferred = std::make_shared<Deferred>();
	deferred->wait = [this, command]() {
		// The answer arrives through the event loop this caller would be holding up.
		return refused(QStringLiteral("'%1' is answered by the front end '%2', so it can be called over the control socket only, and not "
			"from inside another command").arg(command, m_name));
	};
	deferred->whenDone = [this, command, args](Deferred::Finish finish) { ask(command, args, std::move(finish)); };
	return deferReply(deferred);
}

void FrontEnd::ask(const QString& command, const QJsonObject& args, Finish finish)
{
	const QString request = QStringLiteral("ask-%1").arg(++m_requests);
	m_pending.insert(request, std::move(finish));
	const bool sent = ControlEventHub::instance().publishTo(m_connection, QStringLiteral("interface_request"),
		{{QStringLiteral("request"), request}, {QStringLiteral("command"), command}, {QStringLiteral("args"), args}});
	if (!sent)
	{
		finishLater(request, refused(QStringLiteral("the arguments of '%1' are too large to hand to the front end").arg(command)));
		return;
	}
	QTimer::singleShot(ReplyTimeoutMs, QCoreApplication::instance(), [this, request, command, name = m_name]() {
		finishLater(request, ControlResult::failure(ControlErrorKind::Busy, QStringLiteral("the front end '%1' did not answer '%2' within "
			"%3 ms").arg(name, command).arg(ReplyTimeoutMs)));
	});
}

void FrontEnd::finishLater(const QString& request, const ControlResult& answer)
{
	const Finish finish = m_pending.take(request);
	if (!finish) { return; }  // answered already: this is its timer
	QMetaObject::invokeMethod(QCoreApplication::instance(), [finish, answer]() { finish(answer); }, Qt::QueuedConnection);
}

void FrontEnd::forget(const QString& why)
{
	{
		const std::lock_guard<std::mutex> lock(m_handlesMutex);
		m_handles.clear();
	}
	m_name.clear();
	m_actions = {};
	m_connection = 0;
	for (const QString& request : m_pending.keys()) { finishLater(request, ControlResult::failure(ControlErrorKind::Requires, why)); }
}

void FrontEnd::connectionLost(quint64 key)
{
	if (key == 0 || key != m_connection) { return; }
	forget(QStringLiteral("the front end '%1' went away before it answered").arg(m_name));
}

} // namespace lmms::control
