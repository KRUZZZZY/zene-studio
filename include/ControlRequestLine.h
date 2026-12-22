/*
 * ControlRequestLine.h - one line of the control protocol: a request's fields read, a reply written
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

#ifndef LMMS_CONTROL_REQUEST_LINE_H
#define LMMS_CONTROL_REQUEST_LINE_H

#include <QByteArray>
#include <QJsonObject>

#include "ControlRegistry.h"

namespace lmms::control
{

QByteArray responseLine(int id, const ControlResult& result);

QByteArray errorLine(int id, ControlErrorKind kind, const QString& message);

//! True when the request speaks this protocol; otherwise \p reply is filled.
bool protoMatches(const QJsonObject& request, int id, QByteArray* reply);

//! True when the request carries an object (or no) 'args'; otherwise \p reply is filled.
bool readArgs(const QJsonObject& request, QJsonObject* args, int id, QByteArray* reply);

//! The request's integer id, or a filled \p reply when it is not one. BUG-SRV-1
//! (2026-09-24): a string, a fraction, NaN, an infinity or an out-of-32-bit id is
//! a typed invalid_args, not a silent cast - the bounds are checked on the DOUBLE
//! before the cast, because casting an out-of-range double to int is undefined
//! behaviour. Split out of dispatchLine() for the complexity ratchet.
bool readRequestId(const QJsonObject& request, int* id, QByteArray* reply);

} // namespace lmms::control

#endif
