/*
 * ControlCommandsBrowserFavorites.cpp - browser.favorites_*, the file browser's favourite files and folders
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS (https://lmms.io)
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

// The Qt file browser keeps a list of favourite files and folders in the user's configuration (ConfigManager's
// favoriteItems) and shows it as a source of its own; no command read or wrote it. These three do, on the same list, so
// every front end shows the same favourites.

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>

#include "ConfigManager.h"
#include "ControlCommandDef.h"
#include "ControlRegistry.h"
#include "ControlRegistryGroups.h"
#include "ControlVocabulary.h"

namespace lmms
{

using namespace control;

namespace
{

QJsonObject favoritesJson()
{
	QJsonArray rows;
	for (const QString& path : ConfigManager::inst()->favoriteItems())
	{
		const QFileInfo info(path);
		rows.append(QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("name"), info.fileName()},
			{QStringLiteral("folder"), info.isDir()}, {QStringLiteral("exists"), info.exists()}});
	}
	return {{QStringLiteral("favorites"), rows}, {QStringLiteral("count"), rows.size()}};
}

ControlResult listFavorites(const QJsonObject&)
{
	return ControlResult::success(favoritesJson());
}

ControlResult answer(const QString& path, bool changed)
{
	QJsonObject result = favoritesJson();
	result.insert(QStringLiteral("path"), path);
	result.insert(QStringLiteral("changed"), changed);
	return ControlResult::success(result);
}

ControlResult addFavorite(const QJsonObject& args)
{
	const QString path = QDir::cleanPath(args.value(QStringLiteral("path")).toString());
	if (!QFileInfo(path).isAbsolute())
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs, QStringLiteral("'path' must be absolute"));
	}
	if (!QFileInfo::exists(path))
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("there is no file or folder at '%1'").arg(path));
	}
	const bool changed = !ConfigManager::inst()->isFavoriteItem(path);
	if (changed) { ConfigManager::inst()->addFavoriteItem(path); }
	return answer(path, changed);
}

ControlResult removeFavorite(const QJsonObject& args)
{
	const QString path = args.value(QStringLiteral("path")).toString();
	// The entry as the list spells it: a file that is gone is still listed, and still removable.
	for (const QString& item : ConfigManager::inst()->favoriteItems())
	{
		if (item != path && QDir::cleanPath(item) != QDir::cleanPath(path)) { continue; }
		const QString listed = item;
		ConfigManager::inst()->removeFavoriteItem(listed);
		return answer(listed, true);
	}
	return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("'%1' is not a favourite").arg(path));
}

} // namespace

void registerBrowserFavoriteCommands(ControlRegistry& registry)
{
	const QString rows = QStringLiteral(" `favorites` lists every one: `path`, `name`, `folder` and `exists` (false for one "
		"that has been moved or deleted). They are the user's, kept in the config file and shared with the Qt file browser; "
		"not part of a project and no undo step.");
	defineCommand(registry, QStringLiteral("browser.favorites_list"), QStringLiteral("The file browser's favourite files and "
		"folders, in the order they were added.") + rows + QStringLiteral(" Read only."), {}, {}, false, listFavorites);
	defineCommand(registry, QStringLiteral("browser.favorites_add"), QStringLiteral("Add the file or folder 'path' (absolute, and "
		"there) to the file browser's favourites. `changed` is false for one already listed.") + rows,
		{{QStringLiteral("path"), stringProperty()}}, {QStringLiteral("path")}, false, addFavorite);
	defineCommand(registry, QStringLiteral("browser.favorites_remove"), QStringLiteral("Take 'path' out of the file browser's "
		"favourites; not_found for one that is not listed.") + rows,
		{{QStringLiteral("path"), stringProperty()}}, {QStringLiteral("path")}, false, removeFavorite);
}

} // namespace lmms
