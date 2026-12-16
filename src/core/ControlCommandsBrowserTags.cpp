/*
 * ControlCommandsBrowserTags.cpp - the browser.* group's mutating half:
 *                                  browser.tag.add and browser.tag.remove,
 *                                  and the category facet's
 *                                  browser.category.set / browser.category.clear.
 *
 * WHAT THESE WRITE, AND WHY THE INVERSE IS A COMMAND. A tag is filed in the
 * user's config directory (include/BrowserCatalog.h records why not the project
 * file). That store is not a JournallingObject and the project journal holds
 * nothing for it, so SPEC A16's true_inverse - "a live checkpoint restores it"
 * - does not exist here. The class is SNAPSHOT: the tag set the edit started
 * from is recorded in the transaction's before-state, and the inverse is the
 * PAIRED COMMAND (`applies: "command"`), which control.undo dispatches through
 * the registry. `browser.tag.add` and `browser.tag.remove` are therefore each
 * other's inverse, and the test drives add -> control.undo -> read back, not
 * just the descriptor. The category facet (0.5.0 L11, WF-007) writes the same
 * store document, one category per file, and its inverse is the recorded
 * COMMAND with the value the edit started from.
 *
 * Every refusal happens BEFORE the write: a tag that is already there, a tag
 * that is not there, an unreadable store, a library already at the distinct-tag
 * bound. A refused call leaves the in-memory store and the file exactly as they
 * were.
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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "BrowserCatalog.h"
#include "ControlBrowserSupport.h"
#include "ControlRegistry.h"

namespace lmms
{

using namespace control;

namespace
{

//! The store, re-read from its file. False with a typed refusal when the file
//! exists and cannot be parsed: overwriting a store we failed to read would
//! destroy the library it holds.
bool loadedStore(BrowserTagStore** store, ControlResult* error)
{
	BrowserTagStore* instance = &BrowserTagStore::instance();
	if (!instance->load())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the tag store %1 could not be read, so nothing was written: %2")
				.arg(instance->storePath(), instance->lastError()));
		return false;
	}
	*store = instance;
	return true;
}

QString addMechanism()
{
	return QStringLiteral("snapshot: the tag store is a user-config JSON file, not a "
		"JournallingObject, so no ProjectJournal checkpoint can hold it. The inverse is the "
		"paired COMMAND browser.tag.remove (applies=command), dispatched by control.undo "
		"through the registry; the tag set the edit started from is in the transaction's "
		"before-state");
}

QString removeMechanism()
{
	return QStringLiteral("snapshot: the tag store is a user-config JSON file, not a "
		"JournallingObject, so no ProjectJournal checkpoint can hold it. The inverse is the "
		"paired COMMAND browser.tag.add (applies=command), dispatched by control.undo "
		"through the registry; the tag set the edit started from is in the transaction's "
		"before-state");
}

ControlResult tagAdd(const QJsonObject& args)
{
	QString key;
	QString tag;
	ControlResult error;
	// Cluster 997: only an undo replay (control.undo's scope) may address a
	// deleted file; a direct tag.add still refuses NotFound on an absent path.
	if (!readBrowserTagArguments(args, &key, &tag, &error, ControlRegistry::undoReplayActive())) { return error; }

	BrowserTagStore* store = nullptr;
	if (!loadedStore(&store, &error)) { return error; }

	if (store->has(key, tag))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 already carries the tag '%2': an edit that changes nothing is "
				"not an edit, and nothing was written").arg(key, tag));
	}
	const QStringList vocabulary = store->allTags();
	if (!vocabulary.contains(tag, Qt::CaseInsensitive) && vocabulary.size() >= MaxDistinctTags)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the library already holds the %1 distinct tags the store bounds; "
				"browser.tag.remove one before adding '%2'").arg(MaxDistinctTags).arg(tag));
	}

	const QStringList before = store->tagsOf(key);
	QString why;
	if (!store->add(key, tag, &why))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the tag was not persisted: %1").arg(why));
	}

	QJsonObject result = browserTagState(key, store->tagsOf(key));
	result.insert(QStringLiteral("tag"), tag);
	result.insert(QStringLiteral("action"), QStringLiteral("added"));
	result.insert(QStringLiteral("__transaction"),
		browserTagTransaction(key, tag, before, QStringLiteral("browser.tag.remove"), addMechanism()));
	return ControlResult::success(result);
}

ControlResult tagRemove(const QJsonObject& args)
{
	QString key;
	QString tag;
	ControlResult error;
	// Cluster 997: as tagAdd - the replay scope is the only relaxation.
	if (!readBrowserTagArguments(args, &key, &tag, &error, ControlRegistry::undoReplayActive())) { return error; }

	BrowserTagStore* store = nullptr;
	if (!loadedStore(&store, &error)) { return error; }

	if (!store->has(key, tag))
	{
		const QStringList present = store->tagsOf(key);
		return ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("%1 does not carry the tag '%2' (it carries %3)")
				.arg(key, tag, present.isEmpty() ? QStringLiteral("none")
					: QStringLiteral("'") + present.join(QStringLiteral("', '")) + QStringLiteral("'")));
	}

	const QStringList before = store->tagsOf(key);
	QString why;
	if (!store->remove(key, tag, &why))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the removal was not persisted: %1").arg(why));
	}

	QJsonObject result = browserTagState(key, store->tagsOf(key));
	result.insert(QStringLiteral("tag"), tag);
	result.insert(QStringLiteral("action"), QStringLiteral("removed"));
	result.insert(QStringLiteral("__transaction"),
		browserTagTransaction(key, tag, before, QStringLiteral("browser.tag.add"), removeMechanism()));
	return ControlResult::success(result);
}

// 0.5.0 L11 (WF-007): the category facet. ONE category per file, in the same
// store document as the tags (a "categories" table an older store simply does
// not carry); the file the edit names is addressed the way the tag edits
// address one, and every refusal happens before the write. The inverse of an
// edit is the recorded COMMAND with the category it started from
// (browserCategoryTransaction): control.undo dispatches it through the registry.

QString setMechanism()
{
	return QStringLiteral("snapshot: the category table lives in the tag store, a user-config "
		"JSON file, not a JournallingObject, so no ProjectJournal checkpoint can hold it. The "
		"inverse is the COMMAND that puts the previous category back - browser.category.set "
		"with it, or browser.category.clear when there was none (applies=command), dispatched "
		"by control.undo through the registry");
}

QString clearMechanism()
{
	return QStringLiteral("snapshot: the category table lives in the tag store, a user-config "
		"JSON file, not a JournallingObject, so no ProjectJournal checkpoint can hold it. The "
		"inverse is the COMMAND browser.category.set with the category the file carried "
		"(applies=command), dispatched by control.undo through the registry");
}

ControlResult categorySet(const QJsonObject& args)
{
	QString key;
	ControlResult error;
	// Cluster 997: as tagAdd - the replay scope is the only relaxation.
	if (!readBrowserFileArgument(args, &key, &error, ControlRegistry::undoReplayActive())) { return error; }
	QString category;
	if (!readTagValue(args.value(QStringLiteral("category")).toString(), &category,
		QStringLiteral("'category'"), &error))
	{
		return error;
	}

	BrowserTagStore* store = nullptr;
	if (!loadedStore(&store, &error)) { return error; }

	const QString before = store->categoryOf(key);
	if (QString::compare(before, category, Qt::CaseInsensitive) == 0)
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 already carries the category '%2': an edit that changes nothing "
				"is not an edit, and nothing was written").arg(key, category));
	}

	QJsonObject inverseArgs{{QStringLiteral("path"), key}};
	QString inverseOp;
	if (before.isEmpty())
	{
		inverseOp = QStringLiteral("browser.category.clear");
	}
	else
	{
		inverseOp = QStringLiteral("browser.category.set");
		inverseArgs.insert(QStringLiteral("category"), before);
	}

	QString why;
	if (!store->setCategory(key, category, &why))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the category was not persisted: %1").arg(why));
	}

	QJsonObject result = browserCategoryState(key, store->categoryOf(key));
	result.insert(QStringLiteral("action"), QStringLiteral("set"));
	result.insert(QStringLiteral("__transaction"),
		browserCategoryTransaction(key, before, inverseOp, inverseArgs, setMechanism()));
	return ControlResult::success(result);
}

ControlResult categoryClear(const QJsonObject& args)
{
	QString key;
	ControlResult error;
	// Cluster 997: as tagAdd - the replay scope is the only relaxation.
	if (!readBrowserFileArgument(args, &key, &error, ControlRegistry::undoReplayActive())) { return error; }

	BrowserTagStore* store = nullptr;
	if (!loadedStore(&store, &error)) { return error; }

	const QString before = store->categoryOf(key);
	if (before.isEmpty())
	{
		return ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("%1 carries no category").arg(key));
	}

	QString why;
	if (!store->clearCategory(key, &why))
	{
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the clearing was not persisted: %1").arg(why));
	}

	QJsonObject result = browserCategoryState(key, QString());
	result.insert(QStringLiteral("action"), QStringLiteral("cleared"));
	result.insert(QStringLiteral("__transaction"),
		browserCategoryTransaction(key, before, QStringLiteral("browser.category.set"),
			QJsonObject{{QStringLiteral("path"), key}, {QStringLiteral("category"), before}}, clearMechanism()));
	return ControlResult::success(result);
}

} // namespace

void registerBrowserTagCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.tag.add");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("tag.add");
		cmd.description = QStringLiteral("Tag a file in the browser's library. The tag is "
			"filed against the file's canonical path in a JSON store in the user's config "
			"directory, and the write is reported: a tag that cannot be persisted is a "
			"refusal, not a silent success. Refused when the file already carries the tag. "
			"Reversible: the recorded inverse is browser.tag.remove, which control.undo "
			"dispatches.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("tag"), stringProperty()},
		}, {QStringLiteral("path"), QStringLiteral("tag")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("tag"), stringProperty()},
			{QStringLiteral("action"), stringProperty()},
			{QStringLiteral("tags"), browserStringListProperty()},
			{QStringLiteral("store_path"), stringProperty()},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) { return tagAdd(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.tag.remove");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("tag.remove");
		cmd.description = QStringLiteral("Remove a tag from a file in the browser's library, "
			"persisting the store. Not-found when the file does not carry the tag: a removal "
			"that removes nothing is a refusal. Reversible: the recorded inverse is "
			"browser.tag.add, which control.undo dispatches.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("tag"), stringProperty()},
		}, {QStringLiteral("path"), QStringLiteral("tag")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("tag"), stringProperty()},
			{QStringLiteral("action"), stringProperty()},
			{QStringLiteral("tags"), browserStringListProperty()},
			{QStringLiteral("store_path"), stringProperty()},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) { return tagRemove(args); };
		registry.registerCommand(cmd);
	}

	// The category facet (0.5.0 L11, WF-007), beside the tag edits: ONE category
	// per file, the label bounds are the tags', and the inverse is the recorded
	// command with the category the edit started from.
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.category.set");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("category.set");
		cmd.description = QStringLiteral("Classify a file in the browser's library: 'category' "
			"(a label with a tag's bounds) is filed against the file's canonical path in the "
			"tag store's categories table, ONE per file - setting it over an existing one "
			"replaces it, and the vocabulary browser.categories lists and the Search view's "
			"category filter offer grows with it. The write is reported: a category that "
			"cannot be persisted is a refusal, not a silent success. Refused when the file "
			"already carries it. Reversible: the recorded inverse is browser.category.set "
			"with the previous category (browser.category.clear when there was none), which "
			"control.undo dispatches.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("category"), stringProperty()},
		}, {QStringLiteral("path"), QStringLiteral("category")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("category"), stringProperty()},
			{QStringLiteral("action"), stringProperty()},
			{QStringLiteral("store_path"), stringProperty()},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) { return categorySet(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.category.clear");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("category.clear");
		cmd.description = QStringLiteral("Remove a file's category from the browser's library, "
			"persisting the store. Not-found when the file carries none: a clearing that "
			"clears nothing is a refusal. Reversible: the recorded inverse is "
			"browser.category.set with the category the file carried, which control.undo "
			"dispatches.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
		}, {QStringLiteral("path")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("category"), stringProperty()},
			{QStringLiteral("action"), stringProperty()},
			{QStringLiteral("store_path"), stringProperty()},
		});
		cmd.mutating = true;
		cmd.handler = [](const QJsonObject& args) { return categoryClear(args); };
		registry.registerCommand(cmd);
	}
}

} // namespace lmms
