/*
 * ControlCommandsShortcutsShared.h - the shortcuts.* handlers the registration table names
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


#ifndef LMMS_CONTROL_COMMANDS_SHORTCUTS_SHARED_H
#define LMMS_CONTROL_COMMANDS_SHORTCUTS_SHARED_H

#include <QJsonObject>
#include <QList>
#include <QString>

#include "ControlRegistry.h"
#include "ShortcutMap.h"

class QMenuBar;

namespace lmms::shortcutcommands
{

// --- DEFINED in ControlCommandsShortcuts.cpp; registered by ControlCommandsShortcutsRegister.cpp ---
ControlResult list(const QJsonObject& args);
ControlResult set(const QJsonObject& args);
ControlResult reset(const QJsonObject& args);
ControlResult exportSet(const QJsonObject& args);
ControlResult importSet(const QJsonObject& args);
ControlResult presetList(const QJsonObject& args);
ControlResult presetApply(const QJsonObject& args);

// --- DEFINED in ShortcutFrontEnd.cpp: the map of an instance without a window ---
//! The binding of an action this process does not have, from its stored key in @a chosen.
gui::ShortcutMap::Binding storedBinding(const QString& id, const QString& command, const QString& defaults, const QJsonObject& chosen);
//! The attached front end's actions, then every other id a key is stored for.
QList<gui::ShortcutMap::Binding> frontEndBindings();
//! The bindings of the menus @a menus, or of the front end when this instance has none (null).
QList<gui::ShortcutMap::Binding> menuBindings(QMenuBar* menus);
//! Those and the panels' own, in one list, for a scoped clash check and for the list command.
QList<gui::ShortcutMap::Binding> allBindings(QMenuBar* menus);

} // namespace lmms::shortcutcommands

#endif // LMMS_CONTROL_COMMANDS_SHORTCUTS_SHARED_H
