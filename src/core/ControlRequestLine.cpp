/*
 * ControlRequestLine.cpp - one line of the control protocol: a request's fields read, a reply written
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
#include "ControlRequestLine.h"

#include <cmath>
#include <limits>

#include <QJsonDocument>

namespace lmms::control
{

namespace
{

//! The control protocol version this build speaks (AGENT-TOOLING.md #2: the
//! protocol number moves independently of the product version).
constexpr int ControlProtocolVersion = 1;

} // namespace

QByteArray responseLine(int id, const ControlResult& result)
{
	QJsonObject reply;
	reply.insert(QStringLiteral("id"), id);
	reply.insert(QStringLiteral("ok"), result.ok);
	if (result.ok)
	{
		reply.insert(QStringLiteral("result"), result.result);
	}
	else
	{
		QJsonObject error;
		error.insert(QStringLiteral("kind"), controlErrorKindName(result.errorKind));
		error.insert(QStringLiteral("message"), result.errorMessage);
		reply.insert(QStringLiteral("error"), error);
	}
	return QJsonDocument(reply).toJson(QJsonDocument::Compact);
}

QByteArray errorLine(int id, ControlErrorKind kind, const QString& message)
{
	return responseLine(id, ControlResult::failure(kind, message));
}

bool protoMatches(const QJsonObject& request, int id, QByteArray* reply)
{
	if (!request.contains(QStringLiteral("proto"))) { return true; }
	if (request.value(QStringLiteral("proto")).toInt(-1) == ControlProtocolVersion) { return true; }
	*reply = errorLine(id, ControlErrorKind::Refused,
		QStringLiteral("unsupported protocol version; this instance speaks proto %1")
			.arg(ControlProtocolVersion));
	return false;
}

bool readArgs(const QJsonObject& request, QJsonObject* args, int id, QByteArray* reply)
{
	if (!request.contains(QStringLiteral("args"))) { return true; }
	if (!request.value(QStringLiteral("args")).isObject())
	{
		*reply = errorLine(id, ControlErrorKind::InvalidArgs,
			QStringLiteral("request 'args' must be an object"));
		return false;
	}
	*args = request.value(QStringLiteral("args")).toObject();
	return true;
}

bool readRequestId(const QJsonObject& request, int* id, QByteArray* reply)
{
	const QJsonValue idValue = request.value(QStringLiteral("id"));
	if (!idValue.isDouble())
	{
		*reply = errorLine(-1, ControlErrorKind::InvalidArgs,
			QStringLiteral("request 'id' must be an integer"));
		return false;
	}
	const double idNumber = idValue.toDouble();
	if (!std::isfinite(idNumber) || std::trunc(idNumber) != idNumber ||
		idNumber < static_cast<double>(std::numeric_limits<int>::min()) ||
		idNumber > static_cast<double>(std::numeric_limits<int>::max()))
	{
		*reply = errorLine(-1, ControlErrorKind::InvalidArgs,
			QStringLiteral("request 'id' must be a finite integer in the signed 32-bit range"));
		return false;
	}
	*id = static_cast<int>(idNumber);
	return true;
}

} // namespace lmms::control
