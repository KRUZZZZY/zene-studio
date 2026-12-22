/*
 * BrowserCatalog.cpp - the browser's items: the roots it reads, how a path is
 *                      grouped, and the query that finds one by name, tag or
 *                      metadata.
 *
 * The roots are the SAME directories the browser tabs read - the list is
 * src/gui/MainWindow.cpp's `new FileBrowser(...)` chain - so a query answers
 * about the library the user actually browses, and not about a parallel one
 * this feature invented. The grouping extensions mirror FileItem::defaultFilters()
 * in src/gui/FileBrowser.cpp:1324.
 *
 * The walk is bounded twice over, and both bounds are reported rather than
 * hidden: at most BrowserMaxScanEntries entries are examined, and at most
 * BrowserMaxProbes of them are OPENED to read metadata. Opening a file costs a
 * header parse; reading a name costs a stat, so a query that matched on names
 * never opens anything.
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

#include "BrowserCatalog.h"

#include "BrowserIndex.h"
#include "BrowserSearch.h"

#include <algorithm>
#include <cmath>

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QPair>

#include "ConfigManager.h"

namespace lmms
{

namespace
{

//! How deep below a root a query looks. A sample library is a few levels deep;
//! an unbounded descent into a home directory is a denial of service on the
//! command socket, not a feature.
constexpr int kMaxDepth = 8;

struct KindRow
{
	const char* extension;
	BrowserKind kind;
};

//! The extensions the browser groups, from FileItem::defaultFilters(). Audio is
//! the superset libsndfile can open (the browser's own audio filter plus the
//! container names the newer library knows), preset/project/midi are the
//! browser's lists verbatim.
const KindRow kKinds[] = {
	{"wav", BrowserKind::Audio},
	{"wave", BrowserKind::Audio},
	{"ogg", BrowserKind::Audio},
	{"oga", BrowserKind::Audio},
	{"flac", BrowserKind::Audio},
	{"mp3", BrowserKind::Audio},
	{"opus", BrowserKind::Audio},
	{"aif", BrowserKind::Audio},
	{"aiff", BrowserKind::Audio},
	{"au", BrowserKind::Audio},
	{"caf", BrowserKind::Audio},
	{"raw", BrowserKind::Audio},
	{"voc", BrowserKind::Audio},
	{"spx", BrowserKind::Audio},
	{"ds", BrowserKind::Audio},
	{"xpf", BrowserKind::Preset},
	{"xiz", BrowserKind::Preset},
	{"lv2", BrowserKind::Preset},
	{"sf2", BrowserKind::Preset},
	{"sf3", BrowserKind::Preset},
	{"sfz", BrowserKind::Preset},
	{"pat", BrowserKind::Preset},
	{"mmp", BrowserKind::Project},
	{"mmpz", BrowserKind::Project},
	{"mpt", BrowserKind::Project},
	{"mid", BrowserKind::Midi},
	{"midi", BrowserKind::Midi},
	{"rmi", BrowserKind::Midi},
};

//! A root and the id a client names it by. The ids are stable: an agent stores
//! them, so renaming one is an interface change.
struct RootRow
{
	const char* id;
	QString (*path)();
};

const RootRow kRoots[] = {
	{"samples", []() { return ConfigManager::inst()->userSamplesDir(); }},
	{"factory-samples", []() { return ConfigManager::inst()->factorySamplesDir(); }},
	{"presets", []() { return ConfigManager::inst()->userPresetsDir(); }},
	{"factory-presets", []() { return ConfigManager::inst()->factoryPresetsDir(); }},
	{"projects", []() { return ConfigManager::inst()->userProjectsDir(); }},
	{"factory-projects", []() { return ConfigManager::inst()->factoryProjectsDir(); }},
};

constexpr int kRootCount = static_cast<int>(sizeof(kRoots) / sizeof(kRoots[0]));

//! The wire names of the groups. One table, used in both directions, so a name
//! can never be accepted by the reader and unknown to the writer.
struct KindNameRow
{
	const char* name;
	BrowserKind kind;
};

const KindNameRow kKindNames[] = {
	{"audio", BrowserKind::Audio},
	{"preset", BrowserKind::Preset},
	{"project", BrowserKind::Project},
	{"midi", BrowserKind::Midi},
	{"other", BrowserKind::Other},
};

//! The key vocabulary (0.5.0 L11, Q050-316.1): pitch class names. The sharp
//! spelling is what browserKeyName writes; the flat spellings are what a caller
//! may send (Db == C#), case-insensitively. One table for both directions, so a
//! name that is read and a name that is written cannot drift.
struct KeyNameRow
{
	const char* name;
	int pitchClass;
};

const KeyNameRow kKeyNames[] = {
	{"c", 0}, {"c#", 1}, {"db", 1}, {"d", 2}, {"d#", 3}, {"eb", 3}, {"e", 4},
	{"f", 5}, {"f#", 6}, {"gb", 6}, {"g", 7}, {"g#", 8}, {"ab", 8}, {"a", 9},
	{"a#", 10}, {"bb", 10}, {"b", 11},
};

constexpr int kKeyNameCount = static_cast<int>(sizeof(kKeyNames) / sizeof(kKeyNames[0]));

//! The state one query carries across its directories.
struct QueryContext
{
	const BrowserQuery* query = nullptr;
	const BrowserSearch* search = nullptr;  //!< 0.5.0 L11 (WF-003): the text, parsed once
	/*! 0.5.0 L11 (Q050-316.1): the index's measured tempo/key by canonical path,
	 *  copied ONCE per query when a tempo or key facet is active. Empty
	 *  otherwise, so a query that does not ask about tempo or key never reads the
	 *  index at all - a plain walked search is the walk it always was. */
	QHash<QString, BrowserFeatures> measured;
	QList<BrowserItem> matched;
	int scanned = 0;
	int probed = 0;
	bool truncated = false;
};

//! An active range holds only on a MEASURED number: unknown tempo (0) is not
//! "0 BPM", and a file nobody measured carries no number to compare at all.
bool tempoHolds(const BrowserItem& item, double minBpm, double maxBpm)
{
	if (!item.hasMeasuredTempoKey || item.measuredBpm <= 0.0) { return false; }
	if (minBpm > 0.0 && item.measuredBpm < minBpm) { return false; }
	if (maxBpm > 0.0 && item.measuredBpm > maxBpm) { return false; }
	return true;
}

//! An active key holds only on a MEASURED pitch class: unknown (-1) never
//! matches, because the caller asked for a fact the file does not carry.
bool keyHolds(const BrowserItem& item, int keyPitchClass)
{
	return item.hasMeasuredTempoKey && item.measuredKeyPitchClass >= 0
		&& item.measuredKeyPitchClass == keyPitchClass;
}

bool tagsMatch(const QStringList& present, const QStringList& wanted)
{
	for (const QString& wantedTag : wanted)
	{
		bool found = false;
		for (const QString& tag : present)
		{
			if (QString::compare(tag, wantedTag, Qt::CaseInsensitive) == 0)
			{
				found = true;
				break;
			}
		}
		if (!found) { return false; }
	}
	return true;
}

BrowserItem makeItem(const QString& path, BrowserKind kind)
{
	const QFileInfo info(path);
	BrowserItem item;
	item.path = info.absoluteFilePath();
	item.name = info.fileName();
	item.kind = kind;
	item.sizeBytes = info.size();
	item.modifiedMs = info.lastModified().toMSecsSinceEpoch();
	return item;
}

/*! Opens \a item for its own embedded metadata and appends it when the WHOLE
 *  expression then holds.
 *
 *  \a cheapMatch is what the name, path and tags already answered. Probing a
 *  candidate that matched is not free, but for an exclusion it is the only thing
 *  that decides the row: `-drum` holds precisely because "drum" is ABSENT, and a
 *  name that does not contain it cannot tell the file's embedded title from its
 *  own. A probe that learns nothing (an unreadable file, or an exhausted
 *  budget) leaves the cheap answer standing; a probe that reads the file and
 *  still excludes it drops the row.
 */
void probeAndAppend(BrowserItem* item, bool cheapMatch, QueryContext* context)
{
	if (!context->query->probe)
	{
		if (cheapMatch) { context->matched.append(*item); }
		return;
	}
	if (context->probed >= BrowserMaxProbes)
	{
		context->truncated = true;
		if (cheapMatch) { context->matched.append(*item); }
		return;
	}
	item->metadata = probeAudioMetadata(item->path);
	item->hasMetadata = true;
	++context->probed;
	const bool textHolds = item->metadata.valid
		&& context->search->matches(*item, item->metadata.searchableText());
	if (textHolds || (cheapMatch && !item->metadata.valid)) { context->matched.append(*item); }
}

//! True when the file's own metadata can still overturn the cheap answer, i.e.
//! when the expression excludes a word with no field to exclude it FROM.
bool metadataCanOverturn(const QueryContext* context)
{
	return context->query->probe && context->search->hasUnfieldedExclusion();
}

/*! Attaches \a item's measured tempo/key when the query asks for either, and
 *  answers whether it passes the shared tag/category/tempo/key filter.
 *
 *  The measurement comes from the index's one-shot copy, keyed by canonical path
 *  as the index keys a file - the walk's item path is absolute but not canonical,
 *  and on a platform where a root resolves through a link (macOS's /tmp) the two
 *  spellings differ. A file with no measurement keeps hasMeasuredTempoKey false:
 *  nobody looked, which is not a value.
 */
bool passesFacets(BrowserItem* item, const QueryContext& context)
{
	if (browserTempoKeyActive(context.query->minBpm, context.query->maxBpm, context.query->keyPitchClass))
	{
		const auto found = context.measured.constFind(browserCanonicalKey(item->path));
		if (found != context.measured.constEnd() && found->valid)
		{
			item->hasMeasuredTempoKey = true;
			item->measuredBpm = found->bpm;
			item->measuredKeyPitchClass = found->keyPitchClass;
		}
	}
	return browserItemMatchesFilters(*item, *context.query);
}

/*! Considers one file: the cheap filters first, and a metadata probe only for a
 *  candidate whose name, path and tags did not already answer the query.
 */
void considerPath(const QString& path, BrowserKind kind, QueryContext* context)
{
	BrowserItem item = makeItem(path, kind);
	item.tags = BrowserTagStore::instance().tagsOf(path);
	item.category = BrowserTagStore::instance().categoryOf(path);
	// `scanned` counts the files the walk EXAMINED, and only the kind filter
	// precedes that count: this file has been read, so a tag filter that refuses
	// it does not un-read it.
	++context->scanned;
	if (!passesFacets(&item, *context)) { return; }

	const bool cheapMatch = context->search->matches(item);
	// Only audio carries the metadata a probe reads, and the probe budget is a
	// small fraction of the scan budget: a library of presets and projects must
	// not spend the probes the audio candidates need. So a preset or project keeps
	// its cheap answer, match or no match, even when the expression has an
	// unfielded exclusion that a probe would overturn for audio.
	if (kind != BrowserKind::Audio || (cheapMatch && !metadataCanOverturn(context)))
	{
		if (cheapMatch) { context->matched.append(item); }
		return;
	}
	probeAndAppend(&item, cheapMatch, context);
}

//! True when the walk may descend into \a entry: a symlinked directory is a loop
//! the walk never ends on, a hidden one is not a sample library, and the depth
//! limit is what keeps a deep tree finite. \a hidden: the query asked for hidden content too.
bool walkMayDescend(const QFileInfo& entry, int depth, bool hidden)
{
	return !entry.isSymLink() && depth + 1 <= kMaxDepth
		&& (hidden || !entry.fileName().startsWith(QLatin1Char('.')));
}

//! True when \a entry is skipped only because the walk is out of depth. A hidden
//! or symlinked directory is skipped BY DESIGN - nothing under a dot-directory
//! or behind a link was ever going to be part of the answer - so only the depth
//! limit means the answer is a prefix of what the directory holds.
bool skippedForDepth(const QFileInfo& entry, int depth, bool hidden)
{
	return !entry.isSymLink() && (hidden || !entry.fileName().startsWith(QLatin1Char('.')))
		&& depth + 1 > kMaxDepth;
}

//! True when \a entry is a directory the walk was going to look into but cannot:
//! it has no read permission, so every file below it is out of reach. A link is
//! never followed and a dot-directory (unless \a hidden) is never part of the answer by design, so
//! neither of those hides anything the query was promised.
bool unreadableDirectory(const QFileInfo& entry, bool hidden)
{
	return entry.isDir() && !entry.isSymLink() && !entry.isReadable()
		&& (hidden || !entry.fileName().startsWith(QLatin1Char('.')));
}

/*! Classifies one entry of a directory the walk just read: a file is appended to
 *  \a out, an ordinary directory is queued for a later visit, an LV2 bundle is
 *  appended as one item. \a readable is what the entry's permission said, and an
 *  unreadable one is never part of the answer.
 *
 *  Answers whether the answer is now a PREFIX of what the directory holds, i.e.
 *  whether the entry hides files the walk will never look at: a directory without
 *  read permission, or one the depth limit keeps out.
 */
bool entryHidesFiles(const QFileInfo& entry, bool readable, int depth, bool hidden, QStringList* out,
		QList<QPair<QString, int>>* queue)
{
	if (!readable) { return unreadableDirectory(entry, hidden); }
	if (browserIsLv2Bundle(entry))
	{
		out->append(entry.absoluteFilePath());
		return false;
	}
	if (!entry.isDir())
	{
		out->append(entry.absoluteFilePath());
		return false;
	}
	if (walkMayDescend(entry, depth, hidden))
	{
		queue->append({entry.absoluteFilePath(), depth + 1});
		return false;
	}
	return skippedForDepth(entry, depth, hidden);
}

/*! Streams every entry of \a dirPath one at a time into \a out (files) and \a
 *  queue (directories to visit), spending one unit of \a remaining per readable
 *  entry. An LV2 preset bundle is a file to the walk: it goes into \a out and is
 *  not queued.
 *
 *  Entries are read ONE AT A TIME: entryInfoList() would materialise a whole
 *  directory before the limit could apply to any of it. Directories count against
 *  the limit too, because BrowserMaxScanEntries bounds the ENTRIES examined - a
 *  tree of empty directories is bounded by it too.
 *
 *  Returns false when the budget ran out mid-directory and the walk must report
 *  truncation. \a truncated is set when a readable directory is skipped for the
 *  depth limit alone, and when a directory cannot be read at all, so the caller
 *  reports an incomplete answer even though the scan budget was nowhere near
 *  spent.
 *
 *  Readability is applied to each entry here rather than through QDir::Readable,
 *  because that filter HID the unreadable entry: a directory the user cannot read
 *  then vanished from the walk without a word, its files were never looked at,
 *  and the answer still claimed to be complete (cluster new-p12-336).
 */
bool readDirectory(const QString& dirPath, int depth, bool hidden, int* remaining,
		QStringList* out, QList<QPair<QString, int>>* queue, bool* truncated)
{
	const QFileInfo dirInfo(dirPath);
	if (dirInfo.isDir() && !dirInfo.isReadable())
	{
		// The directory exists but cannot be listed - a query's own root, or one
		// that lost its permission since its parent was read. Nothing below it is
		// reachable, so the answer is a prefix of what it holds.
		*truncated = true;
		return true;
	}
	QDir::Filters filters = QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot;
	if (hidden) { filters |= QDir::Hidden; }
	QDirIterator entries(dirPath, filters);
	while (entries.hasNext())
	{
		if (*remaining <= 0) { return false; }
		entries.next();  // next() + fileInfo(), not nextFileInfo(): that one is Qt 6.3+, and CI builds Qt 5
		const QFileInfo entry = entries.fileInfo();
		// An unreadable entry spends no budget, as QDir::Readable left it; it is
		// still classified, because an unreadable DIRECTORY hides files.
		const bool readable = entry.isReadable();
		if (readable) { --(*remaining); }
		if (entryHidesFiles(entry, readable, depth, hidden, out, queue)) { *truncated = true; }
	}
	return true;
}

//! Every file under \a root, breadth-first, skipping hidden entries (unless \a hidden) and
//! symlinked directories (a symlink loop is a walk that never ends). \a truncated is set
//! when the walk stopped early, when it left a readable directory unread because
//! it ran out of depth, or when it met a directory it could not read at all.
QStringList filesUnder(const QString& root, bool hidden, int* remaining, bool* truncated)
{
	QStringList out;
	QList<QPair<QString, int>> queue{{root, 0}};
	bool stoppedEarly = false;
	while (!queue.isEmpty() && *remaining > 0)
	{
		const QPair<QString, int> head = queue.takeFirst();
		if (!readDirectory(head.first, head.second, hidden, remaining, &out, &queue, truncated))
		{
			stoppedEarly = true;
			break;
		}
	}
	if (!queue.isEmpty() || stoppedEarly) { *truncated = true; }
	return out;
}

//! The directories a query walks: the explicit path when it has one, else the
//! roots the query names (or every root that exists).
QStringList directoriesFor(const BrowserQuery& query, QStringList* walkedRoots)
{
	if (!query.path.isEmpty())
	{
		walkedRoots->append(query.path);
		return QStringList{query.path};
	}
	QStringList out;
	for (int i = 0; i < kRootCount; ++i)
	{
		if (!query.root.isEmpty() && query.root != QLatin1String(kRoots[i].id)) { continue; }
		QFileInfo info(kRoots[i].path());
		if (!info.isDir()) { continue; }
		walkedRoots->append(QString::fromLatin1(kRoots[i].id));
		out.append(info.absoluteFilePath());
	}
	return out;
}

} // namespace

QString browserKindName(BrowserKind kind)
{
	for (const KindNameRow& row : kKindNames)
	{
		if (row.kind == kind) { return QString::fromLatin1(row.name); }
	}
	return QStringLiteral("other");
}

bool browserKindFromName(const QString& name, BrowserKind* kind)
{
	for (const KindNameRow& row : kKindNames)
	{
		if (name == QLatin1String(row.name))
		{
			*kind = row.kind;
			return true;
		}
	}
	return false;
}

BrowserKind browserKindForPath(const QString& path)
{
	const QFileInfo info(path);
	// QFileInfo::suffix() is only the last dot-part, so "x.cs.xml" would read as "xml".
	// The browser's Presets filter lists *.cs.xml as a compound preset extension.
	if (info.fileName().toLower().endsWith(QLatin1String(".cs.xml"))) { return BrowserKind::Preset; }
	const QString suffix = info.suffix().toLower();
	for (const KindRow& row : kKinds)
	{
		if (suffix == QLatin1String(row.extension)) { return row.kind; }
	}
	return BrowserKind::Other;
}

bool browserIsLv2Bundle(const QFileInfo& info)
{
	return info.isDir() && !info.isSymLink()
		&& info.suffix().compare(QLatin1String("lv2"), Qt::CaseInsensitive) == 0;
}

QString browserKeyName(int pitchClass)
{
	if (pitchClass < 0 || pitchClass > 11) { return QString(); }
	// The sharp spelling only: browserKeyFromName accepts both, but ONE name is
	// written, so a client comparing a reported key with a filter value reads the
	// same string for the same pitch class.
	static const char* const names[12] = {"C", "C#", "D", "D#", "E", "F",
		"F#", "G", "G#", "A", "A#", "B"};
	return QString::fromLatin1(names[pitchClass]);
}

bool browserKeyFromName(const QString& name, int* pitchClass)
{
	const QString trimmed = name.trimmed().toLower();
	if (trimmed.isEmpty() || trimmed == QLatin1String("any"))
	{
		*pitchClass = -1;
		return true;
	}
	for (int i = 0; i < kKeyNameCount; ++i)
	{
		if (trimmed == QLatin1String(kKeyNames[i].name))
		{
			*pitchClass = kKeyNames[i].pitchClass;
			return true;
		}
	}
	// A bare pitch class is accepted too: an agent that already holds the
	// index's number (browser.index_query reports it) can send it back without
	// naming a note.
	bool numeric = false;
	const int value = trimmed.toInt(&numeric);
	if (numeric && value >= 0 && value <= 11)
	{
		*pitchClass = value;
		return true;
	}
	return false;
}

bool browserTempoKeyActive(double minBpm, double maxBpm, int keyPitchClass)
{
	return minBpm > 0.0 || maxBpm > 0.0 || keyPitchClass >= 0;
}

bool browserTempoKeyPasses(const BrowserItem& item, double minBpm, double maxBpm, int keyPitchClass)
{
	if (!browserTempoKeyActive(minBpm, maxBpm, keyPitchClass)) { return true; }
	if (minBpm > 0.0 || maxBpm > 0.0)
	{
		if (!tempoHolds(item, minBpm, maxBpm)) { return false; }
	}
	return keyPitchClass < 0 || keyHolds(item, keyPitchClass);
}

bool browserItemMatchesFilters(const BrowserItem& item, const BrowserQuery& query)
{
	if (!tagsMatch(item.tags, query.tags)) { return false; }
	if (!query.category.isEmpty()
		&& QString::compare(item.category, query.category, Qt::CaseInsensitive) != 0) { return false; }
	return browserTempoKeyPasses(item, query.minBpm, query.maxBpm, query.keyPitchClass);
}

QList<BrowserRoot> browserRoots()
{
	QList<BrowserRoot> out;
	for (int i = 0; i < kRootCount; ++i)
	{
		BrowserRoot root;
		root.id = QString::fromLatin1(kRoots[i].id);
		root.path = QFileInfo(kRoots[i].path()).absoluteFilePath();
		root.exists = QFileInfo(kRoots[i].path()).isDir();
		out.append(root);
	}
	return out;
}

BrowserRoot browserRootById(const QString& id)
{
	for (const BrowserRoot& root : browserRoots())
	{
		if (root.id == id) { return root; }
	}
	return BrowserRoot();
}

QString browserCanonicalKey(const QString& path)
{
	const QFileInfo info(path);
	const QString canonical = info.canonicalFilePath();
	return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

QString browserTagStorePath()
{
	const QString dir = ConfigManager::inst()->workingDir();
	if (dir.isEmpty()) { return QStringLiteral("browser-tags.json"); }
	return QDir(dir).filePath(QStringLiteral("browser-tags.json"));
}

QStringList BrowserItem::searchableText() const
{
	QStringList out{name.toLower(), path.toLower()};
	for (const QString& tag : tags) { out.append(tag.toLower()); }
	if (hasMetadata) { out.append(metadata.searchableText()); }
	return out;
}

BrowserQueryResult runBrowserQuery(const BrowserQuery& query)
{
	BrowserQueryResult result;
	QueryContext context;
	context.query = &query;
	const BrowserSearch search(query.text);
	context.search = &search;
	// 0.5.0 L11 (Q050-316.1): a tempo or key facet reads the index's measurement,
	// so it is copied ONCE here - never per file, and never while holding the
	// index's mutex across this walk (a background scan needs it to publish). A
	// query that asks for neither does not read the index at all.
	if (browserTempoKeyActive(query.minBpm, query.maxBpm, query.keyPitchClass))
	{
		context.measured = browserMeasuredFeatures();
	}

	BrowserKind kind = BrowserKind::Other;
	const bool kindFiltered = browserKindFromName(query.kind, &kind);

	int remaining = BrowserMaxScanEntries;
	for (const QString& directory : directoriesFor(query, &result.roots))
	{
		if (remaining <= 0) { result.truncated = true; break; }
		for (const QString& path : filesUnder(directory, query.hidden, &remaining, &context.truncated))
		{
			const BrowserKind pathKind = browserKindForPath(path);
			if (kindFiltered && pathKind != kind) { continue; }
			considerPath(path, pathKind, &context);
		}
	}

	std::sort(context.matched.begin(), context.matched.end(),
		[](const BrowserItem& a, const BrowserItem& b) { return a.path < b.path; });
	result.matched = context.matched.size();
	result.scanned = context.scanned;
	result.probed = context.probed;
	result.truncated = result.truncated || context.truncated;

	const int from = std::max(query.offset, 0);
	for (int i = from; i < result.matched && result.items.size() < std::max(query.limit, 0); ++i)
	{
		result.items.append(context.matched.at(i));
	}
	return result;
}

} // namespace lmms
