/*
 * ControlCommandsBrowser.cpp - the browser.* command group (SPEC A11-A16),
 *                              read half: the roots, the query that finds an
 *                              item by name, tag or metadata, the tag
 *                              vocabulary, and the waveform peak cache.
 *
 * The engine half landed with this file: include/BrowserCatalog.h reads the
 * same directories the browser tabs read, include/BrowserPeakCache.h caches
 * waveform peaks for a file the browser has not loaded, and the tag store
 * persists to the user's config directory. What this file adds is the AGENT
 * SURFACE, which is what makes the feature part of this release at all: with no
 * browser.* commands, a tag could only be authored by editing a JSON file by
 * hand and a peak map could not be observed at all.
 *
 * The two mutating verbs (browser.tag.add / browser.tag.remove) live in
 * ControlCommandsBrowserTags.cpp - the same read/mutating split automation.*
 * and warp.* use, forced by the file-length ratchet.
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

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include "BrowserCatalog.h"
#include "BrowserPeakCache.h"
#include "PeakJobs.h"
#include "ControlBrowserSupport.h"
#include "ControlRegistry.h"

namespace lmms
{

using namespace control; // the shared vocabulary lives in ControlVocabulary.h

namespace
{

//! The snapshot of the browser.roots result - one object, so the two places
//! that report a root (this command and the query's `roots` list) cannot drift.
QJsonArray rootsJson(QStringList* ids)
{
	QJsonArray out;
	for (const BrowserRoot& root : browserRoots())
	{
		out.append(browserRootJson(root));
		if (ids != nullptr) { ids->append(root.id); }
	}
	return out;
}

QJsonObject storeSummaryJson()
{
	BrowserTagStore& store = BrowserTagStore::instance();
	QJsonObject out;
	out.insert(QStringLiteral("store_path"), store.storePath());
	out.insert(QStringLiteral("store_loaded"), QFileInfo::exists(store.storePath()));
	out.insert(QStringLiteral("store_error"), store.lastError());
	return out;
}

ControlResult browserRootsHandler(const QJsonObject&)
{
	QStringList ids;
	const QJsonArray roots = rootsJson(&ids);
	QJsonObject result;
	result.insert(QStringLiteral("roots"), roots);
	result.insert(QStringLiteral("count"), roots.size());
	result.insert(QStringLiteral("ids"), QJsonArray::fromStringList(ids));
	const QJsonObject summary = storeSummaryJson();
	for (auto it = summary.begin(); it != summary.end(); ++it) { result.insert(it.key(), it.value()); }
	return ControlResult::success(result);
}

ControlResult browserTagsHandler(const QJsonObject&)
{
	BrowserTagStore& store = BrowserTagStore::instance();
	// Read the file before answering: the store is the user's library, and a
	// second instance may have edited it since this one last looked.
	const bool loaded = store.load();

	QJsonArray tags;
	for (const QString& tag : store.allTags())
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("tag"), tag);
		entry.insert(QStringLiteral("files"), store.filesWithTag(tag));
		tags.append(entry);
	}
	QJsonObject result;
	result.insert(QStringLiteral("tags"), tags);
	result.insert(QStringLiteral("distinct"), tags.size());
	result.insert(QStringLiteral("entries"), store.entryCount());
	result.insert(QStringLiteral("limit"), MaxDistinctTags);
	const QJsonObject summary = storeSummaryJson();
	for (auto it = summary.begin(); it != summary.end(); ++it) { result.insert(it.key(), it.value()); }
	result.insert(QStringLiteral("read_ok"), loaded);
	return ControlResult::success(result);
}

//! 0.5.0 L11 (WF-007): the category facet's vocabulary - every distinct
//! category a library file carries, with its file count. What the Search
//! view's category filter is populated from: a category is listed because a
//! file in the catalog carries it, and "Any category" is the caller's.
ControlResult browserCategoriesHandler(const QJsonObject&)
{
	BrowserTagStore& store = BrowserTagStore::instance();
	const bool loaded = store.load();  // as browser.tags: the store is the user's library

	QJsonArray categories;
	for (const QString& category : store.allCategories())
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("category"), category);
		entry.insert(QStringLiteral("files"), store.filesWithCategory(category));
		categories.append(entry);
	}
	QJsonObject result;
	result.insert(QStringLiteral("categories"), categories);
	result.insert(QStringLiteral("distinct"), categories.size());
	const QJsonObject summary = storeSummaryJson();
	for (auto it = summary.begin(); it != summary.end(); ++it) { result.insert(it.key(), it.value()); }
	result.insert(QStringLiteral("read_ok"), loaded);
	return ControlResult::success(result);
}

ControlResult browserQueryHandler(const QJsonObject& args)
{
	BrowserQuery query;
	ControlResult error;
	if (!readBrowserQueryArguments(args, &query, &error)) { return error; }

	// As browser.index_query: the walk reads the tags and the category out of the
	// store, so the store is re-read from its file first - a second instance may
	// have edited it since this one last looked, and a fresh process has an empty
	// memory until something loads it.
	BrowserTagStore::instance().load();
	const BrowserQueryResult found = runBrowserQuery(query);
	QJsonArray items;
	for (const BrowserItem& item : found.items) { items.append(browserItemJson(item, query.probe)); }

	QJsonObject result;
	result.insert(QStringLiteral("items"), items);
	result.insert(QStringLiteral("scanned"), found.scanned);
	result.insert(QStringLiteral("matched"), found.matched);
	result.insert(QStringLiteral("returned"), items.size());
	result.insert(QStringLiteral("probed"), found.probed);
	result.insert(QStringLiteral("truncated"), found.truncated);
	result.insert(QStringLiteral("probe"), query.probe);
	result.insert(QStringLiteral("scan_limit"), BrowserMaxScanEntries);
	result.insert(QStringLiteral("probe_limit"), BrowserMaxProbes);
	result.insert(QStringLiteral("roots"), QJsonArray::fromStringList(found.roots));
	return ControlResult::success(result);
}

//! Q050-010: browser.peaks_start - the same read as browser.peaks, off the interface thread.
ControlResult browserPeaksStartHandler(const QJsonObject& args)
{
	QString key;
	ControlResult error;
	if (!readBrowserFileArgument(args, &key, &error)) { return error; }
	const QFileInfo info(key);
	if (!info.exists() || !info.isFile())
	{
		return ControlResult::failure(ControlErrorKind::NotFound, QStringLiteral("there is no file at '%1'").arg(key));
	}
	const int id = PeakJobs::instance().start(key);
	QJsonObject result;
	result.insert(QStringLiteral("task"), QStringLiteral("peak-%1").arg(id));
	result.insert(QStringLiteral("task_id"), id);
	result.insert(QStringLiteral("path"), key);
	result.insert(QStringLiteral("cached"), !PeakJobs::instance().isOpen(id));
	return ControlResult::success(result);
}

ControlResult browserPeaksHandler(const QJsonObject& args)
{
	QString key;
	ControlResult error;
	if (!readBrowserFileArgument(args, &key, &error)) { return error; }

	const int buckets = qBound(1,
		args.value(QStringLiteral("buckets")).toInt(BrowserPeakCache::BaseBuckets),
		BrowserPeakCache::BaseBuckets);
	BrowserPeakCache::Answer answer;
	QString why;
	if (!BrowserPeakCache::instance().peaksFor(key, buckets, &answer, &why))
	{
		// A typed refusal, never an empty waveform: a flat line drawn for a file
		// nobody could read is a lie about the audio.
		return ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("no peak map for %1: %2").arg(key, why));
	}

	QJsonArray peaks;
	for (const BrowserPeak& peak : answer.peaks) { peaks.append(browserPeakJson(peak)); }

	QJsonObject result;
	result.insert(QStringLiteral("path"), key);
	result.insert(QStringLiteral("cached"), answer.cached);
	result.insert(QStringLiteral("buckets"), answer.buckets);
	result.insert(QStringLiteral("bucket_frames"), static_cast<double>(answer.bucketFrames));
	result.insert(QStringLiteral("frames"), static_cast<double>(answer.frames));
	result.insert(QStringLiteral("channels"), answer.channels);
	result.insert(QStringLiteral("sample_rate"), answer.sampleRate);
	result.insert(QStringLiteral("duration_seconds"), answer.sampleRate > 0
		? static_cast<double>(answer.frames) / answer.sampleRate : 0.0);
	result.insert(QStringLiteral("peaks"), peaks);
	result.insert(QStringLiteral("cache"), browserPeakCacheJson(BrowserPeakCache::instance()));
	return ControlResult::success(result);
}

//! The schema of every result of this half that reports the store's location.
QJsonObject withStoreSummary(QJsonObject properties)
{
	properties.insert(QStringLiteral("store_path"), stringProperty());
	properties.insert(QStringLiteral("store_loaded"), booleanProperty());
	properties.insert(QStringLiteral("store_error"), stringProperty());
	return properties;
}

} // namespace

void registerBrowserCommands(ControlRegistry& registry)
{
	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.roots");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("roots");
		cmd.description = QStringLiteral("The directories the file browser reads - the same "
			"tabs the sidebar has: the user's samples, the factory samples, the user and "
			"factory presets and projects - with a stable id per root, whether each exists on "
			"this machine, and the path of the tag store. Read-only.");
		cmd.argsSchema = objectSchema();
		cmd.resultSchema = objectSchema(withStoreSummary({
			{QStringLiteral("roots"), arrayProperty()},
			{QStringLiteral("count"), integerProperty(0, 64)},
			{QStringLiteral("ids"), arrayProperty()},
		}));
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserRootsHandler(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.query");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("query");
		cmd.description = QStringLiteral("Find files in the browser by name, by tag, or - "
			"with 'probe' - by what the audio file itself says it is (sample rate, channels, "
			"length, and the embedded title/artist/album/comment/genre tags). Every 'tags' "
			"entry must be present (AND). 'category' narrows to the files carrying that one "
			"category (browser.category.set assigns it; empty matches every category). "
			"'tempo_min' and 'tempo_max' narrow to the audio files whose MEASURED tempo is in "
			"that range (BPM, 0 = open) and 'key' to the measured pitch class (C, C#, Db ... B, "
			"0..11, or 'any') - the same measurement browser.index_query filters on, so both "
			"answer the same files; a file whose tempo or key is unknown matches neither. "
			"Sorted by path, so paging with offset is stable. "
			"The walk is bounded by scan_limit entries and the probe by probe_limit files, "
			"and a result that hit either bound says truncated: true. 'text' is one substring, or an "
			"expression: words ANDed, OR (or |) between groups, -word to exclude, \"a phrase\", and the "
			"fields name: path: tag: kind: ext: (e.g. kind:audio tag:drums -loop OR \"bass drum\"). 'hidden' "
			"walks hidden files and folders too (left out by default). Read-only.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("text"), stringProperty()},
			{QStringLiteral("tags"), browserStringListProperty()},
			{QStringLiteral("kind"), stringProperty()},
			{QStringLiteral("root"), stringProperty()},
			{QStringLiteral("category"), stringProperty()},
			{QStringLiteral("tempo_min"), numberProperty()},
			{QStringLiteral("tempo_max"), numberProperty()},
			{QStringLiteral("key"), stringProperty()},
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("probe"), booleanProperty()},
			{QStringLiteral("hidden"), booleanProperty()},
			{QStringLiteral("limit"), integerProperty(1, 500)},
			{QStringLiteral("offset"), integerProperty(0, 2147483647)},
		});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("items"), browserItemsProperty(true)},
			{QStringLiteral("scanned"), integerProperty(0, BrowserMaxScanEntries)},
			{QStringLiteral("matched"), integerProperty(0, BrowserMaxScanEntries)},
			{QStringLiteral("returned"), integerProperty(0, 500)},
			{QStringLiteral("probed"), integerProperty(0, BrowserMaxProbes)},
			{QStringLiteral("truncated"), booleanProperty()},
			{QStringLiteral("probe"), booleanProperty()},
			{QStringLiteral("scan_limit"), integerProperty(0, BrowserMaxScanEntries)},
			{QStringLiteral("probe_limit"), integerProperty(0, BrowserMaxProbes)},
			{QStringLiteral("roots"), arrayProperty()},
		});
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserQueryHandler(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.tags");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("tags");
		cmd.description = QStringLiteral("The tag vocabulary of the library: every distinct "
			"tag with the number of files carrying it, how many files carry at least one tag, "
			"the store's own path, and whether the store could be read. Read-only.");
		cmd.argsSchema = objectSchema();
		cmd.resultSchema = objectSchema(withStoreSummary({
			{QStringLiteral("tags"), arrayProperty()},
			{QStringLiteral("distinct"), integerProperty(0, MaxDistinctTags)},
			{QStringLiteral("entries"), integerProperty(0, 2147483647)},
			{QStringLiteral("limit"), integerProperty(0, MaxDistinctTags)},
			{QStringLiteral("read_ok"), booleanProperty()},
		}));
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserTagsHandler(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.categories");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("categories");
		cmd.description = QStringLiteral("The category vocabulary of the library (0.5.0 L11, "
			"WF-007): every distinct category a file carries, with the number of files "
			"carrying it, and whether the store could be read. The Search view's category "
			"filter is populated from this; browser.category.set / browser.category.clear "
			"edit it. Read-only.");
		cmd.argsSchema = objectSchema();
		cmd.resultSchema = objectSchema(withStoreSummary({
			{QStringLiteral("categories"), arrayProperty()},
			{QStringLiteral("distinct"), integerProperty(0, MaxDistinctTags)},
			{QStringLiteral("read_ok"), booleanProperty()},
		}));
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserCategoriesHandler(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.peaks");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("peaks");
		cmd.description = QStringLiteral("The waveform peaks of an audio file: 'buckets' "
			"min/max pairs over the interleaved samples, the frames each bucket covers, the "
			"file's rate, channels and length, and whether the answer came out of the cache "
			"('cached') or off the disk. The cache is bounded (capacity entries, base_buckets "
			"per file) and its hit and miss counts are reported. An uncached file is read before this "
			"answers, holding the interface for a long one: browser.peaks_start reads it in the background. "
			"Read-only: it writes no project state and nothing at all on disk.");
		cmd.argsSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("buckets"), integerProperty(1, BrowserPeakCache::BaseBuckets)},
		}, {QStringLiteral("path")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("cached"), booleanProperty()},
			{QStringLiteral("buckets"), integerProperty(1, BrowserPeakCache::BaseBuckets)},
			{QStringLiteral("bucket_frames"), numberProperty()},
			{QStringLiteral("frames"), numberProperty()},
			{QStringLiteral("channels"), integerProperty(0, 1024)},
			{QStringLiteral("sample_rate"), integerProperty(0, 4294967)},
			{QStringLiteral("duration_seconds"), numberProperty()},
			{QStringLiteral("peaks"), arrayProperty()},
			{QStringLiteral("cache"), objectProperty()},
		});
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserPeaksHandler(args); };
		registry.registerCommand(cmd);
	}

	{
		ControlCommand cmd;
		cmd.id = QStringLiteral("browser.peaks_start");
		cmd.group = QStringLiteral("browser");
		cmd.verb = QStringLiteral("peaks_start");
		cmd.description = QStringLiteral("Read an audio file's waveform peaks on a background worker, so the "
			"window keeps working during a long file. Returns at once with 'task', the id app.tasks lists it "
			"under (kind browser_peak, with progress) and app.task_cancel stops it by; a cancelled job leaves "
			"the cache as it was. When the task is done, browser.peaks answers from the cache ('cached' true). "
			"Read-only: it writes no project state and nothing at all on disk.");
		cmd.argsSchema = objectSchema({{QStringLiteral("path"), stringProperty()}}, {QStringLiteral("path")});
		cmd.resultSchema = objectSchema({
			{QStringLiteral("task"), stringProperty()},
			{QStringLiteral("task_id"), integerProperty()},
			{QStringLiteral("path"), stringProperty()},
			{QStringLiteral("cached"), booleanProperty()},
		});
		cmd.mutating = false;
		cmd.handler = [](const QJsonObject& args) { return browserPeaksStartHandler(args); };
		registry.registerCommand(cmd);
	}

	registerBrowserTagCommands(registry);
}

namespace control
{

ControlResult browserQueryCommand(const QJsonObject& args) { return browserQueryHandler(args); }

} // namespace control

} // namespace lmms
