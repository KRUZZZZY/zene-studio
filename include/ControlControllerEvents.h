/*
 * ControlControllerEvents.h - the `parameter_moved` event: a MIDI controller moved a parameter.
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

#ifndef LMMS_CONTROL_CONTROLLER_EVENTS_H
#define LMMS_CONTROL_CONTROLLER_EVENTS_H

#include "lmms_export.h"

namespace lmms::control
{

/*! Starts the watch, once, on the UI thread: every 50 ms the position of each MIDI mapping is compared with the last one
 *  seen, and a move is the interface event {"event":"parameter_moved","control","display_name","track" with "param" or
 *  "parameter" as controller.surface_state gives them,"channel","controller","value"} to every subscriber. `value` is the
 *  parameter's own. Such a move is no command and no undo step, so nothing else tells a front end of it. The MIDI and
 *  audio threads only write and read the controller's atomic, as before. Called by events.subscribe. */
LMMS_EXPORT void ensureControllerEvents();

} // namespace lmms::control

#endif // LMMS_CONTROL_CONTROLLER_EVENTS_H
