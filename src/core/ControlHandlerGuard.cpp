/*
 * ControlHandlerGuard.cpp - a command handler run so that an exception becomes a typed error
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
#include "ControlHandlerGuard.h"

namespace lmms::control
{

QString exceptionText(const std::exception& error)
{
	const char* what = error.what();
	return what != nullptr ? QString::fromUtf8(what) : QString();
}

ControlResult errorFromException(const QString& commandId, bool mutating, const QString& what)
{
	QString message = QStringLiteral("command '%1' failed").arg(commandId);
	if (!what.isEmpty()) { message += QStringLiteral(": %1").arg(what); }
	if (mutating) { message += QStringLiteral(" (the project may be partly changed)"); }
	return ControlResult::failure(ControlErrorKind::Refused, message);
}

ControlResult runHandlerGuarded(const std::function<ControlResult(const QJsonObject&)>& handler,
	const QString& commandId, bool mutating, const QJsonObject& args)
{
	try
	{
		return handler(args);
	}
	catch (const std::exception& e)
	{
		return errorFromException(commandId, mutating, exceptionText(e));
	}
	catch (...)
	{
		return errorFromException(commandId, mutating, QString());
	}
}

} // namespace lmms::control
