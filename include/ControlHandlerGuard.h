/*
 * ControlHandlerGuard.h - a command handler run so that an exception becomes a typed error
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

#ifndef LMMS_CONTROL_HANDLER_GUARD_H
#define LMMS_CONTROL_HANDLER_GUARD_H

#include <exception>
#include <functional>

#include <QJsonObject>
#include <QString>

#include "ControlRegistry.h"

namespace lmms::control
{

//! The text of a thrown exception, safely (what() may be null).
QString exceptionText(const std::exception& error);

/*! The typed control error a handler's exception becomes - the control surface's
 *  error boundary (a handler that throws is a FAILED command, never a crash and
 *  never a silent success). The error vocabulary is closed
 *  (include/ControlRegistry.h) and `refused` is the kind this surface already
 *  uses for a command that could not be carried out - a file that could not be
 *  written (src/gui/ControlCommandsShortcuts.cpp), a locked track (WF-044): the
 *  message names the command and what the handler said, so the agent can tell
 *  WHICH command failed and why. A mutating command says so as well: it may
 *  have changed the project before it failed. */
ControlResult errorFromException(const QString& commandId, bool mutating, const QString& what);

/*! Runs the handler and turns an exception into the typed control error it
 *  becomes. The translation happens in the frame that ran the handler, so the
 *  frame's bookkeeping still runs: the records of the children this call ran are
 *  written by it, and not left for a later command to flush under its own name. */
ControlResult runHandlerGuarded(const std::function<ControlResult(const QJsonObject&)>& handler,
	const QString& commandId, bool mutating, const QJsonObject& args);

} // namespace lmms::control

#endif
