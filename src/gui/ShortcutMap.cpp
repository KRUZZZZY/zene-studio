/*
 * ShortcutMap.cpp - rebindable keyboard shortcuts over the live menus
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

#include "ShortcutMap.h"

#include <optional>

#include <QAction>
#include <QKeySequence>
#include <QMenu>
#include <QMenuBar>
#include <QSet>
#include <QVariant>

#include "CommandPalette.h"
#include "UiConfigStore.h"

namespace lmms::gui::ShortcutMap
{

const char* const StoreKey = "shortcuts";

namespace
{

constexpr const char* DefaultProperty = "zeneDefaultShortcut";

//! The action's own shortcut, remembered the first time the map sees it.
QString defaultOf(QAction* action)
{
	const QVariant known = action->property(DefaultProperty);
	if (known.isValid()) { return known.toString(); }
	const QString keys = action->shortcut().toString(QKeySequence::PortableText);
	action->setProperty(DefaultProperty, keys);
	return keys;
}

QString idOf(const PaletteEntry& entry)
{
	QString label = entry.label;
	label.remove(QLatin1Char('&'));
	return entry.path.isEmpty() ? label : entry.path + QStringLiteral(" ▸ ") + label;
}

//! @a entry's action gets its override from @a chosen, or its default back. The default is remembered before
//! any override replaces it, so a reset after a restart is exact; and a stored override that no longer parses
//! (a hand-edited config) keeps the default rather than leaving the action with no key (review ux05 #76).
//! An override must be a STRING to be read at all: shortcuts.import refuses one that is not key text, but the
//! config file can be hand-edited, and a non-string read through toString() came out as an empty string - which
//! is exactly the documented UNBIND, so `42` silently took the action's key away (cluster 5373). Only "" unbinds.
void applyTo(const PaletteEntry& entry, const QJsonObject& chosen)
{
	const QString fallback = defaultOf(entry.action);
	const QString id = idOf(entry);
	const QJsonValue stored = chosen.value(id);
	const bool isOverride = stored.isString();
	bool ok = false;
	const QString keys = portable(stored.toString(), &ok);
	entry.action->setShortcut(QKeySequence::fromString(isOverride && ok ? keys : fallback, QKeySequence::PortableText));
}

//! Set on a menu once apply()/bindings() has armed it (see armMenu): the marker that keeps a second
//! apply() from connecting a second handler to the same menu.
constexpr const char* ArmedProperty = "zeneShortcutMenuArmed";

//! A menu/action title as a person reads it: the palette walk's clean() (CommandPalette.cpp), kept
//! identical here because the ids the overrides are stored under are built from these labels.
QString menuLabel(const QString& text)
{
	QString out;
	out.reserve(text.size());
	for (int i = 0; i < text.size(); ++i)
	{
		if (text.at(i) != QLatin1Char('&')) { out.append(text.at(i)); continue; }
		if (i + 1 < text.size() && text.at(i + 1) == QLatin1Char('&')) { out.append(QLatin1Char('&')); ++i; }
	}
	const int tab = out.indexOf(QLatin1Char('\t'));
	if (tab >= 0) { out.truncate(tab); }
	return out.trimmed();
}

QString childPath(const QString& path, const QString& label)
{
	return path.isEmpty() ? label : path + QStringLiteral(" ▸ ") + label;
}

//! Give every leaf action under @a menu its override. Unlike the palette walk this never asks a menu
//! to show itself (no aboutToShow), so it is safe to run from an aboutToShow handler: invoking it
//! would re-enter the very rebuild that is being repaired.
void applySubtree(QMenu* menu, const QString& path, const QJsonObject& chosen, QSet<QMenu*>& seen)
{
	if (menu == nullptr || seen.contains(menu)) { return; }
	seen.insert(menu);
	for (QAction* action : menu->actions())
	{
		if (action->isSeparator() || !action->isVisible()) { continue; }
		const QString label = menuLabel(action->text());
		if (QMenu* sub = action->menu())
		{
			applySubtree(sub, childPath(path, label), chosen, seen);
			continue;
		}
		if (label.isEmpty()) { continue; }
		PaletteEntry entry;
		entry.label = label;
		entry.path = path;
		entry.action = action;
		applyTo(entry, chosen);
	}
}

//! @a path's path for @a target under @a menu, or nothing when @a target is not under it.
std::optional<QString> pathInMenu(QMenu* menu, const QString& path, QMenu* target, QSet<QMenu*>& seen)
{
	if (menu == nullptr || seen.contains(menu)) { return std::nullopt; }
	seen.insert(menu);
	for (QAction* action : menu->actions())
	{
		QMenu* sub = action->menu();
		if (sub == nullptr) { continue; }
		const QString child = childPath(path, menuLabel(action->text()));
		if (sub == target) { return child; }
		if (const auto found = pathInMenu(sub, child, target, seen)) { return found; }
	}
	return std::nullopt;
}

//! Where @a target lives under @a bar ("View", "Edit ▸ Controller Templates"), found by search so a
//! menu the bar gained or lost since it was armed is answered as it is now.
std::optional<QString> pathOfMenu(QMenuBar* bar, QMenu* target)
{
	if (bar == nullptr || target == nullptr) { return std::nullopt; }
	QSet<QMenu*> seen;
	for (QAction* top : bar->actions())
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		const QString label = menuLabel(top->text());
		if (menu == target) { return label; }
		if (const auto found = pathInMenu(menu, label, target, seen)) { return found; }
	}
	return std::nullopt;
}

void collectMenus(QMenu* menu, QSet<QMenu*>& seen, QList<QMenu*>& out)
{
	if (menu == nullptr || seen.contains(menu)) { return; }
	seen.insert(menu);
	out.append(menu);
	for (QAction* action : menu->actions())
	{
		if (QMenu* sub = action->menu()) { collectMenus(sub, seen, out); }
	}
}

void armMenu(QMenuBar* bar, QMenu* menu);
void armMenus(QMenuBar* bar);
void reapplyMenu(QMenuBar* bar, QMenu* menu);

//! @a menu has just rebuilt itself (or is about to be shown as it stands): give its subtree the
//! overrides afresh, then arm any submenus the rebuild created, so their own rebuilds are covered
//! too. Direct connections run in connect order, and every lazy rebuild in the bar (View, the
//! Controller Templates submenu, Layouts, MIDI Clock source, Bind a Workflow) connects its rebuild
//! handler when the menu is created - before apply() first arms it, or, for a submenu a rebuild
//! creates, before this runs - so the rebuild has finished by the time this reads the actions.
void reapplyMenu(QMenuBar* bar, QMenu* menu)
{
	if (bar == nullptr || menu == nullptr) { return; }
	const auto path = pathOfMenu(bar, menu);
	if (!path) { return; }
	QSet<QMenu*> seen;
	applySubtree(menu, *path, overrides(), seen);
	armMenus(bar);
}

//! Connect @a menu's aboutToShow to reapplyMenu, once (ArmedProperty). The connection's context is
//! the menu itself, so it dies with the menu; QPointers guard a bar/menu deleted in between.
void armMenu(QMenuBar* bar, QMenu* menu)
{
	if (menu == nullptr || bar == nullptr || menu->property(ArmedProperty).toBool()) { return; }
	menu->setProperty(ArmedProperty, true);
	const QPointer<QMenuBar> guardedBar(bar);
	const QPointer<QMenu> guardedMenu(menu);
	QObject::connect(menu, &QMenu::aboutToShow, menu, [guardedBar, guardedMenu] {
		if (!guardedBar.isNull() && !guardedMenu.isNull()) { reapplyMenu(guardedBar, guardedMenu); }
	});
}

//! Arm every menu under @a bar. Idempotent: an armed menu keeps its one handler.
void armMenus(QMenuBar* bar)
{
	if (bar == nullptr) { return; }
	QList<QMenu*> menus;
	QSet<QMenu*> seen;
	for (QAction* top : bar->actions()) { collectMenus(top->menu(), seen, menus); }
	for (QMenu* menu : menus) { armMenu(bar, menu); }
}

} // namespace

QJsonObject overrides()
{
	return uistore::read(QLatin1String(StoreKey)).value(QStringLiteral("overrides")).toObject();
}

QList<Binding> bindings(QMenuBar* bar)
{
	const QJsonObject chosen = overrides();
	QList<Binding> out;
	for (const PaletteEntry& entry : paletteMenuEntries(bar, true))
	{
		if (entry.action.isNull()) { continue; }
		Binding binding;
		binding.id = idOf(entry);
		binding.command = entry.command;
		binding.action = entry.action;
		binding.defaults = defaultOf(entry.action);
		binding.overridden = chosen.value(binding.id).isString();  // only a string is an override at all (cluster 5373)
		// The walk asked each menu to fill itself, and one that builds its items on show (New from template) made
		// them anew without their keys: give them back before reading (a listed binding is the live one).
		applyTo(entry, chosen);
		binding.keys = entry.action->shortcut().toString(QKeySequence::PortableText);
		out.append(binding);
	}
	armMenus(bar);  // listing repairs the live actions; arming keeps the NEXT rebuild from needing it (new-p14-321)
	return out;
}

void apply(QMenuBar* bar)
{
	const QJsonObject chosen = overrides();
	for (const PaletteEntry& entry : paletteMenuEntries(bar, true))
	{
		if (!entry.action.isNull()) { applyTo(entry, chosen); }
	}
	// Menus that rebuild their actions on show (View, Controller Templates, Layouts, ...) made new
	// actions after this walk - and will make more the next time they open. Arm every menu under the
	// bar so each such rebuild ends with its overrides back on the new actions (new-p14-321).
	armMenus(bar);
}

QString portable(const QString& keys, bool* ok)
{
	const QString trimmed = keys.trimmed();
	const QKeySequence sequence = QKeySequence::fromString(trimmed, QKeySequence::PortableText);
	const bool parsed = trimmed.isEmpty() || !sequence.isEmpty();
	if (ok != nullptr) { *ok = parsed; }
	return parsed ? sequence.toString(QKeySequence::PortableText) : QString();
}

QStringList conflicts(const QList<Binding>& all, const QString& keys, const QString& except)
{
	QStringList out;
	if (keys.isEmpty()) { return out; }
	// A conflict is two bindings that fire in the SAME place: the global menu map, or one panel
	// scope. The same key in two panels is the point of a scoped map, not a clash.
	QString scope;
	for (const Binding& binding : all)
	{
		if (binding.id == except) { scope = binding.scope; break; }
	}
	for (const Binding& binding : all)
	{
		if (binding.id != except && binding.keys == keys && binding.scope == scope) { out.append(binding.id); }
	}
	return out;
}

} // namespace lmms::gui::ShortcutMap
