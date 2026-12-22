/*
 * ControlCommandsInterface.cpp - interface.attach, detach, reply and get_state (ControlFrontEnd.h)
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

#include <functional>
#include <utility>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlCommandDef.h"
#include "ControlFrontEnd.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"

namespace lmms
{

using namespace control;

namespace
{

//! The error kind a front end names in a reply; `refused` for one the protocol does not have.
ControlErrorKind errorKindOf(const QString& name)
{
	for (const ControlErrorKind kind : {ControlErrorKind::NotFound, ControlErrorKind::Requires, ControlErrorKind::InvalidArgs, ControlErrorKind::Busy})
	{
		if (controlErrorKindName(kind) == name) { return kind; }
	}
	return ControlErrorKind::Refused;
}

ControlResult interfaceReply(const QJsonObject& args)
{
	const bool answered = args.contains(QStringLiteral("result"));
	if (answered == args.contains(QStringLiteral("error")))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("give 'result' or 'error', one of the two"));
	}
	const QJsonObject error = args.value(QStringLiteral("error")).toObject();
	const ControlResult answer = answered ? ControlResult::success(args.value(QStringLiteral("result")).toObject())
		: ControlResult::failure(errorKindOf(error.value(QStringLiteral("kind")).toString()),
			error.value(QStringLiteral("message")).toString(QStringLiteral("the front end gave no reason")));
	return FrontEnd::instance().reply(args.value(QStringLiteral("request")).toString(), answer);
}

QJsonObject arrayOf(const QJsonObject& items)
{
	return {{QStringLiteral("type"), QStringLiteral("array")}, {QStringLiteral("items"), items}};
}

} // namespace

void registerInterfaceCommands(ControlRegistry& registry)
{
	const QJsonObject anyObject{{QStringLiteral("type"), QStringLiteral("object")}};  // the command's own reply: not looked into here
	const auto add = [&registry](const char* id, const QString& description, const QJsonObject& schema, std::function<ControlResult(const QJsonObject&)> handler) {
		defineCommandWithSchema(registry, QLatin1String(id), description, schema, false, std::move(handler));
	};
	add("interface.attach", QStringLiteral("For the front end of an instance without a window (zene --engine): answer the commands that "
		"require an interface. `handles` lists the ids it answers, each one of interface.get_state's `delegable`; `actions` is its own "
		"action list ({id, title, default_chord, command}), which shortcuts.* then works on: `command` is the registry command the action runs."
		" Call events.subscribe on the same connection first. From then on each such command "
		"another connection sends arrives here as an event line {\"event\":\"interface_request\",\"request\",\"command\",\"args\"}, and "
		"interface.reply's answer is what that caller receives; without one within %1 ms the caller gets `busy`. One front end at a time. "
		"It is attached until interface.detach, or until its connection or subscription ends.").arg(FrontEnd::ReplyTimeoutMs),
		objectSchema({{QStringLiteral("name"), stringProperty()}, {QStringLiteral("handles"), arrayOf(stringProperty())},
			{QStringLiteral("actions"), arrayOf(objectSchema({{QStringLiteral("id"), stringProperty()}, {QStringLiteral("title"), stringProperty()},
				{QStringLiteral("default_chord"), stringProperty()}, {QStringLiteral("command"), stringProperty()}}, {QStringLiteral("id")}))}},
			{QStringLiteral("name"), QStringLiteral("handles")}),
		[&registry](const QJsonObject& args) {
			return FrontEnd::instance().attach(registry, args.value(QStringLiteral("name")).toString(),
				args.value(QStringLiteral("handles")).toArray(), args.value(QStringLiteral("actions")).toArray());
		});
	add("interface.detach", QStringLiteral("Stop answering the interface commands, on the connection that attached. Its subscription stays; "
		"the requests it has not answered end with `requires`."), objectSchema({}),
		[](const QJsonObject&) { return FrontEnd::instance().detach(); });
	add("interface.reply", QStringLiteral("The attached front end's answer to one `interface_request` event, by its `request`: `result`, the "
		"object the command's caller receives, or `error` with a `kind` (not_found, requires, invalid_args, busy, refused) and a `message`. "
		"`not_found` when the request is no longer waiting."),
		objectSchema({{QStringLiteral("request"), stringProperty()}, {QStringLiteral("result"), anyObject},
			{QStringLiteral("error"), objectSchema({{QStringLiteral("kind"), stringProperty()}, {QStringLiteral("message"), stringProperty()}})}},
			{QStringLiteral("request")}), interfaceReply);
	add("interface.get_state", QStringLiteral("Which front end answers the interface commands: `window` (this instance has its own), "
		"`attached`, its `name`, what it `handles`, its `actions`, how many requests are `waiting` for it, and `delegable`, the commands a "
		"front end can take: those that require the interface and change no project state."), objectSchema({}),
		[&registry](const QJsonObject&) { return ControlResult::success(FrontEnd::instance().state(registry)); });
}

} // namespace lmms
