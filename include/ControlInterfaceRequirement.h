/*
 * ControlInterfaceRequirement.h - the commands that need the Qt main window declare `requires: ["interface"]`
 *                                 in control.commands_list, and the registry refuses them up front where
 *                                 there is none (serve mode, `zene --engine`).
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

#ifndef LMMS_CONTROL_INTERFACE_REQUIREMENT_H
#define LMMS_CONTROL_INTERFACE_REQUIREMENT_H

#include <QString>

#include "lmms_export.h"

namespace lmms
{

struct ControlCommand;

namespace control
{

//! The requirement a command that needs the main window declares.
inline const QString InterfaceRequirement = QStringLiteral("interface");

//! Adds `interface` to @a command's requirements when it is one of the commands that answer `requires` without
//! the main window (the GUI layer's noInterface() refusals). Called by ControlRegistry::registerCommand.
LMMS_EXPORT void declareInterfaceRequirementOn(ControlCommand* command);

//! True when this process has a main window: false in serve mode (`zene --engine`).
LMMS_EXPORT bool interfaceAvailable();

} // namespace control

} // namespace lmms

#endif // LMMS_CONTROL_INTERFACE_REQUIREMENT_H
