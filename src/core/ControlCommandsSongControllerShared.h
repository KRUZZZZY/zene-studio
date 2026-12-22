/*
 * ControlCommandsSongControllerShared.h - what the two songcontroller.* files share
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

#ifndef LMMS_CONTROL_COMMANDS_SONG_CONTROLLER_SHARED_H
#define LMMS_CONTROL_COMMANDS_SONG_CONTROLLER_SHARED_H

#include <QJsonObject>

#include "ControlRegistry.h"

namespace lmms
{

class AutomatableModel;
class Controller;

namespace songcontroller
{

//! The controller at place @a index of the song's list, or nullptr.
Controller* controllerAt(int index);
//! The controller `index` names; nullptr with @a error filled when there is none there.
Controller* resolveController(const QJsonObject& args, int* index, ControlResult* error);

//! The knob `param` of the controller at `index`; nullptr with @a error filled when there is none.
AutomatableModel* resolveKnob(const QJsonObject& args, ControlResult* error);
//! `index` and `param` of @a model, a song controller's own knob; empty for any other model.
QJsonObject knobAddress(const AutomatableModel* model);

//! songcontroller.connect and songcontroller.disconnect (ControlCommandsSongControllerConnect.cpp).
ControlResult connectParameter(const QJsonObject& args);
ControlResult disconnectParameter(const QJsonObject& args);

} // namespace songcontroller

} // namespace lmms

#endif // LMMS_CONTROL_COMMANDS_SONG_CONTROLLER_SHARED_H
