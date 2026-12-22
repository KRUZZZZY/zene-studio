/*
 * ShortcutFrontEnd.cpp - the shortcut map of an instance without a window (shortcuts.*)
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

#include <QJsonArray>

#include "ControlCommandsShortcutsShared.h"
#include "ControlFrontEnd.h"
#include "PanelShortcuts.h"

namespace lmms::shortcutcommands
{

namespace sm = gui::ShortcutMap;
namespace ps = gui::panelshortcuts;

gui::ShortcutMap::Binding storedBinding(const QString& id, const QString& command, const QString& defaults, const QJsonObject& chosen)
{
	sm::Binding binding;
	binding.id = id;
	binding.command = command;
	binding.defaults = sm::portable(defaults);
	binding.overridden = chosen.value(id).isString();
	binding.keys = binding.overridden ? chosen.value(id).toString() : binding.defaults;
	return binding;
}

/*! Rune lane 3 (D2): without a window the actions are the attached front end's (interface.attach), then every other id a key is
 *  stored for - another front end's, or the Qt menus' - so nothing the user chose is hidden or lost. */
QList<gui::ShortcutMap::Binding> frontEndBindings()
{
	const QJsonObject chosen = sm::overrides();
	QJsonObject others = chosen;
	QList<sm::Binding> out;
	for (const QJsonValue& value : control::FrontEnd::instance().actions())
	{
		const QJsonObject action = value.toObject();
		const QString id = action.value(QStringLiteral("id")).toString();
		out.append(storedBinding(id, action.value(QStringLiteral("command")).toString(), action.value(QStringLiteral("default_chord")).toString(), chosen));
		others.remove(id);
	}
	for (const QString& id : others.keys()) { out.append(storedBinding(id, {}, {}, chosen)); }
	return out;
}

QList<sm::Binding> menuBindings(QMenuBar* menus)
{
	return menus != nullptr ? sm::bindings(menus) : frontEndBindings();
}

QList<sm::Binding> allBindings(QMenuBar* menus)
{
	QList<sm::Binding> all = menuBindings(menus);
	for (const sm::Binding& binding : ps::bindings())
	{
		// Without a window the panels' own actions are nobody's; a plug-in bound to a key is the front end's to load.
		if (menus != nullptr || ps::isPluginAction(binding.scope, binding.id)) { all.append(binding); }
	}
	return all;
}

} // namespace lmms::shortcutcommands
