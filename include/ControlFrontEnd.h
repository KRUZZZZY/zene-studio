/*
 * ControlFrontEnd.h - the front end in another process that answers the interface commands of an instance without a window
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

#ifndef LMMS_CONTROL_FRONT_END_H
#define LMMS_CONTROL_FRONT_END_H

#include <functional>
#include <mutex>

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QString>

#include "ControlRegistry.h"
#include "lmms_export.h"

namespace lmms::control
{

/*! Rune engine lane 3 (D1). A command that declares `requires: ["interface"]` acts on the window: what is shown, zoomed or
 *  selected. In serve mode (`zene --engine`) the window is another process, so the engine hands such a command to it instead
 *  of refusing: the front end attaches on its own connection (interface.attach) with the commands it answers, gets each one as
 *  an `interface_request` event, and answers with interface.reply; the caller receives that answer as its reply
 *  (ControlDeferred.h), and every other connection is served meanwhile.
 *
 *  One front end at a time. It is attached for as long as its connection holds the event subscription the requests travel on:
 *  losing either - the connection closes, the subscription ends or overflows - detaches it and ends what it still owed. No
 *  front end, or a command it did not list: the refusal there always was. Only commands that change no project state can be
 *  handed over, so nothing here is journalled. UI thread only, but for handles(). */
class LMMS_EXPORT FrontEnd
{
public:
	//! How long a front end has to answer one request.
	static constexpr int ReplyTimeoutMs = 5000;
	static constexpr int MaxActions = 4096;

	static FrontEnd& instance();

	//! Whether a command that needs the interface can be handed over: it changes no project state.
	static bool isDelegable(const ControlCommand& command);
	//! Whether the attached front end answers @a command. Any thread.
	bool handles(const QString& command) const;

	//! interface.attach / detach / reply for the connection being served; each refuses with the reason.
	ControlResult attach(const ControlRegistry& registry, const QString& name, const QJsonArray& handles, const QJsonArray& actions);
	ControlResult detach();
	ControlResult reply(const QString& request, const ControlResult& answer);
	QJsonObject state(const ControlRegistry& registry) const;

	//! The front end's own actions as it gave them (`id`, `title`, `default_chord`); empty when none is attached.
	const QJsonArray& actions() const { return m_actions; }

	//! What the handler of a handed-over command returns: a reply that is still to come.
	ControlResult delegate(const QString& command, const QJsonObject& args);

	//! The event hub: the connection @a key has no subscription any more.
	void connectionLost(quint64 key);

private:
	using Finish = std::function<void(const ControlResult&)>;

	FrontEnd() = default;
	void ask(const QString& command, const QJsonObject& args, Finish finish);
	//! Answer @a request once, from the event loop: the caller's connection may go on to its next command there.
	void finishLater(const QString& request, const ControlResult& answer);
	void forget(const QString& why);

	mutable std::mutex m_handlesMutex;  //!< m_handles is read by any thread that calls a command
	QSet<QString> m_handles;
	QString m_name;
	QJsonArray m_actions;
	quint64 m_connection = 0;  //!< 0: none is attached
	quint64 m_requests = 0;
	QHash<QString, Finish> m_pending;
};

} // namespace lmms::control

namespace lmms
{

//! interface.attach, detach, reply and get_state (src/core/ControlCommandsInterface.cpp).
LMMS_EXPORT void registerInterfaceCommands(ControlRegistry& registry);

} // namespace lmms

#endif // LMMS_CONTROL_FRONT_END_H
