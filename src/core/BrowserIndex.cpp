/*
 * BrowserIndex.cpp - the library's persistent file index and each sound's features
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

#include "BrowserIndex.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QThreadPool>

#include "ConfigManager.h"
#include "ImportDetection.h"
#include "ImportDetectionDsp.h"
#include "TaskCenter.h"

namespace lmms
{

namespace
{

constexpr int ProgressEvery = 64;

bool finiteFeatureNumber(const QJsonObject& o, const QString& key, double* value)
{
	const QJsonValue field = o.value(key);
	if (!field.isDouble()) { return false; }
	*value = field.toDouble();
	return std::isfinite(*value);
}

//! The qint64 a JSON field names, or 0 when it is absent, not a number, non-finite, or outside
//! qint64's range - the fallback a missing field already got from toDouble(). Casting a double
//! outside that range to qint64 is undefined behaviour, so the range is checked first:
//! double(qint64 max) rounds up to exactly 2^63, so the upper bound is strict, while
//! double(qint64 min) is exactly -2^63 and stays in range.
qint64 jsonQint64(const QJsonValue& field)
{
	if (!field.isDouble()) { return 0; }
	const double number = field.toDouble();
	if (!std::isfinite(number) || number < static_cast<double>(std::numeric_limits<qint64>::min())
		|| number >= static_cast<double>(std::numeric_limits<qint64>::max())) { return 0; }
	return static_cast<qint64>(number);
}

bool inFeatureRange(double value, double minimum, double maximum)
{
	return value >= minimum && value <= maximum;
}

bool validFeatureTempo(double bpm)
{
	return bpm == 0.0 || inFeatureRange(bpm, detection::MinDetectionBpm, detection::MaxDetectionBpm);
}

bool validFeatureKey(double key)
{
	return key == -1.0 || (inFeatureRange(key, 0.0, 11.0) && std::floor(key) == key);
}

bool validFeatureValues(const BrowserFeatures& f, double key)
{
	if (!inFeatureRange(f.durationSeconds, std::numeric_limits<double>::min(),
		static_cast<double>(std::numeric_limits<std::size_t>::max()))) { return false; }
	if (!inFeatureRange(f.loudnessDb, -120.0, 20.0 * std::log10(std::numeric_limits<float>::max()))) { return false; }
	if (!inFeatureRange(f.centroidHz, 0.0, std::numeric_limits<int>::max() / 2.0)) { return false; }
	if (!inFeatureRange(f.zeroCrossings, 0.0, std::numeric_limits<int>::max())) { return false; }
	if (!validFeatureTempo(f.bpm)) { return false; }
	return validFeatureKey(key);
}

QJsonObject featuresJson(const BrowserFeatures& f)
{
	return {{QStringLiteral("dur"), f.durationSeconds}, {QStringLiteral("db"), f.loudnessDb}, {QStringLiteral("cent"), f.centroidHz},
		{QStringLiteral("zcr"), f.zeroCrossings}, {QStringLiteral("bpm"), f.bpm}, {QStringLiteral("key"), f.keyPitchClass}};
}

BrowserFeatures featuresFrom(const QJsonObject& o)
{
	BrowserFeatures f;
	double key = -1.0;
	if (!finiteFeatureNumber(o, QStringLiteral("dur"), &f.durationSeconds)
		|| !finiteFeatureNumber(o, QStringLiteral("db"), &f.loudnessDb)
		|| !finiteFeatureNumber(o, QStringLiteral("cent"), &f.centroidHz)
		|| !finiteFeatureNumber(o, QStringLiteral("zcr"), &f.zeroCrossings)
		|| !finiteFeatureNumber(o, QStringLiteral("bpm"), &f.bpm)
		|| !finiteFeatureNumber(o, QStringLiteral("key"), &key)
		|| !validFeatureValues(f, key)) { return f; }
	f.keyPitchClass = static_cast<int>(key);
	f.valid = true;
	return f;
}

QJsonObject entryJson(const BrowserIndexEntry& e)
{
	QJsonObject out{{QStringLiteral("p"), e.path}, {QStringLiteral("k"), browserKindName(e.kind)},
		{QStringLiteral("s"), static_cast<double>(e.sizeBytes)}, {QStringLiteral("m"), static_cast<double>(e.modifiedMs)}};
	if (e.features.valid) { out.insert(QStringLiteral("f"), featuresJson(e.features)); }
	return out;
}

BrowserIndexEntry entryFrom(const QJsonObject& o)
{
	BrowserIndexEntry e;
	e.path = o.value(QStringLiteral("p")).toString();
	e.name = QFileInfo(e.path).fileName();
	browserKindFromName(o.value(QStringLiteral("k")).toString(), &e.kind);
	e.sizeBytes = jsonQint64(o.value(QStringLiteral("s")));
	e.modifiedMs = jsonQint64(o.value(QStringLiteral("m")));
	e.features = featuresFrom(o.value(QStringLiteral("f")).toObject());
	return e;
}

//! Why @a document is not an index store, empty when it is one: the parse error, or that the file
//! holds something else (a hand-edited array, a file QJsonDocument read as nothing at all).
QString storeRefusal(const QJsonDocument& document, const QJsonParseError& parseError)
{
	if (parseError.error != QJsonParseError::NoError) { return parseError.errorString(); }
	return document.isObject() ? QString() : QStringLiteral("not an index document");
}

//! What one scan carries while it walks.
struct Walk
{
	QHash<QString, BrowserIndexEntry> previous;
	QSet<QString> seen;  //!< the paths found so far: roots that overlap list a file once
	bool features = false;
	int maxAnalysed = 0;
	std::vector<BrowserIndexEntry> found;
	BrowserIndex::Status status;
};

//! The entry for @a info at @a path: its features kept when the file is unchanged, measured when the walk may.
BrowserIndexEntry entryOf(const QFileInfo& info, const QString& path, Walk* walk)
{
	BrowserIndexEntry entry{path, info.fileName(), browserKindForPath(info.fileName()), info.size(),
		info.lastModified().toMSecsSinceEpoch(), {}};
	if (entry.kind != BrowserKind::Audio) { return entry; }
	// An unchanged file keeps its features in any scan; only measuring a new one waits for a features scan.
	const auto old = walk->previous.constFind(entry.path);
	if (old != walk->previous.constEnd() && old->features.valid && old->sizeBytes == entry.sizeBytes && old->modifiedMs == entry.modifiedMs)
	{
		entry.features = old->features;
	}
	else if (walk->features && walk->status.analysed < walk->maxAnalysed)
	{
		entry.features = BrowserFeatures::analyse(entry.path);
		++walk->status.analysed;
	}
	return entry;
}

//! Count the file @a info and add it to the walk - once, however many roots hold it - unless the walk
//! is full: then it is truncated (a file past the limit, so exactly MaxEntries files is not truncated).
//! Returns true when it counted the file, so the walk's progress moved. Only a newly seen path is
//! counted: a duplicate visit still finds nothing new, so it must not inflate the progress count
//! past the unique files found (cluster new-p16-310).
bool admit(const QFileInfo& info, Walk* walk)
{
	// Keyed as the tag store keys a file (its canonical path), so an indexed file's tags are found.
	const QString canonical = info.canonicalFilePath();
	const QString path = canonical.isEmpty() ? info.absoluteFilePath() : canonical;
	const bool known = walk->seen.contains(path);
	if (!known && static_cast<int>(walk->found.size()) >= BrowserIndex::MaxEntries) { walk->status.truncated = true; return false; }
	if (known) { return false; }
	++walk->status.scanned;
	walk->seen.insert(path);
	walk->found.push_back(entryOf(info, path, walk));
	return true;
}

//! A directory the walk handles itself rather than admitting: an ordinary one, which it enters (a
//! symlinked one it skips). An LV2 bundle is a directory the library holds as one item: admitted here.
bool isWalkedDirectory(const QFileInfo& info)
{
	return info.isDir() && !browserIsLv2Bundle(info);
}

//! The listing of \a dir: its files and subdirectories, never a hidden or unreadable entry.
std::unique_ptr<QDirIterator> openListing(const QString& dir)
{
	return std::make_unique<QDirIterator>(dir, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable);
}

//! The scan-progress probe (see the header): null in the product.
std::atomic<BrowserIndex::ScanProgressProbe> s_scanProgressProbe{nullptr};

void reportProgress(const Walk& walk, QMutex* mutex, BrowserIndex::Status* status)
{
	if (walk.status.scanned % ProgressEvery != 0) { return; }
	QMutexLocker lock(mutex);
	status->scanned = walk.status.scanned;
	status->analysed = walk.status.analysed;
}

//! Walks \a root depth-first, in the order QDirIterator's Subdirectories walk takes: an ordinary
//! directory is entered the moment it is met, and its parent's listing resumes when it is done.
//! One open listing is held per level of descent, so a wide directory is streamed, not buffered.
//! A symlinked directory is never followed (a loop would never end); an LV2 bundle is one item.
void walkDirectory(const QString& root, Walk* walk, std::atomic<bool>& cancel,
	QMutex* mutex, BrowserIndex::Status* status)
{
	std::vector<std::unique_ptr<QDirIterator>> open;
	open.push_back(openListing(root));
	while (!open.empty() && !cancel.load() && !walk->status.truncated)
	{
		QDirIterator* listing = open.back().get();
		if (!listing->hasNext()) { open.pop_back(); continue; }
		listing->next();
		const QFileInfo info = listing->fileInfo();
		if (isWalkedDirectory(info))
		{
			if (!info.isSymLink()) { open.push_back(openListing(info.absoluteFilePath())); }
			continue;
		}
		if (admit(info, walk))
		{
			reportProgress(*walk, mutex, status);
			if (const BrowserIndex::ScanProgressProbe probe = s_scanProgressProbe.load(std::memory_order_acquire))
			{
				probe(walk->status.scanned, walk->status.analysed);
			}
		}
	}
}

} // namespace

void BrowserIndex::setScanProgressProbeForTesting(ScanProgressProbe probe)
{
	s_scanProgressProbe.store(probe, std::memory_order_release);
}

BrowserIndex& BrowserIndex::instance()
{
	static BrowserIndex* index = new BrowserIndex();
	return *index;
}

QString BrowserIndex::storePath() const
{
	const QString overridden = qEnvironmentVariable("ZENE_BROWSER_INDEX");
	return !overridden.isEmpty() ? overridden : QDir(ConfigManager::inst()->workingDir()).filePath(QStringLiteral("browser-index.json"));
}

bool BrowserIndex::claim(const QStringList& dirs)
{
	QMutexLocker lock(&m_mutex);
	loadLocked();
	if (m_status.running) { return false; }
	m_cancel.store(false);  // before the scan is published: a cancel() from here on is kept
	m_status.running = true;
	m_status.dirs = dirs;
	m_status.scanned = 0;  // this scan's progress, not the last one's
	m_status.analysed = 0;
	m_status.error.clear();
	return true;
}

bool BrowserIndex::start(const QStringList& dirs, bool features)
{
	if (!claim(dirs)) { return false; }
	candidateScales();  // the key vocabulary is built here, once, not first on the worker
	static const bool stopsOnQuit = QCoreApplication::instance() != nullptr
		&& QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, [] { BrowserIndex::instance().cancel(); });
	Q_UNUSED(stopsOnQuit)
	// 0.5.0 theme 24: a background scan is listed in the task area, with this scan's own cancel.
	const TaskToken taskToken = TaskCenter::instance().begin(this, 0, {QStringLiteral("index"), QObject::tr("Index the library"),
		[] { BrowserIndex::instance().cancel(); }, {}, false});
	QThreadPool::globalInstance()->start([this, dirs, features, taskToken] {
		scan(dirs, features, MaxAnalysed);
		reportScanEnd(taskToken);
	});
	return true;
}

bool BrowserIndex::scanNow(const QStringList& dirs, bool features, int maxAnalysed)
{
	if (!claim(dirs)) { return false; }
	scan(dirs, features, std::clamp(maxAnalysed, 0, MaxAnalysed));
	return true;
}

void BrowserIndex::scan(const QStringList& dirs, bool features, int maxAnalysed)
{
	Walk walk;
	walk.features = features;
	walk.maxAnalysed = maxAnalysed;
	walk.status.running = true;
	walk.status.dirs = dirs;
	{
		QMutexLocker lock(&m_mutex);
		for (const BrowserIndexEntry& entry : m_entries) { walk.previous.insert(entry.path, entry); }
	}
	for (const QString& dir : dirs)
	{
		walkDirectory(dir, &walk, m_cancel, &m_mutex, &m_status);
	}
	std::sort(walk.found.begin(), walk.found.end(), [](const BrowserIndexEntry& a, const BrowserIndexEntry& b) { return a.path < b.path; });
	walk.status.running = false;
	walk.status.entries = static_cast<int>(walk.found.size());
	walk.status.builtMs = QDateTime::currentMSecsSinceEpoch();
	const bool cancelled = m_cancel.load();
	const bool saved = !cancelled && save(walk.found, walk.status);
	QMutexLocker lock(&m_mutex);
	if (cancelled)
	{
		// Report how far the cancelled scan got: the walk's final counts, not the last
		// 64-file checkpoint reportProgress() published into m_status (often still zero).
		m_status.scanned = walk.status.scanned;
		m_status.analysed = walk.status.analysed;
		m_status.truncated = walk.status.truncated;
		m_status.running = false;
		m_status.error = QStringLiteral("the scan was cancelled; the previous index is kept");
		return;
	}
	if (!saved)
	{
		// Not published: the entries were not written, so queries keep the index the store still holds.
		// As on cancellation, the failed scan's own final counts are the progress to report.
		m_status.scanned = walk.status.scanned;
		m_status.analysed = walk.status.analysed;
		m_status.truncated = walk.status.truncated;
		m_status.running = false;
		m_status.error = QStringLiteral("the index could not be written to %1; the previous index is kept").arg(storePath());
		return;
	}
	m_entries = std::move(walk.found);
	m_status = walk.status;
}

void BrowserIndex::reportScanEnd(const TaskToken& token)
{
	const Status ended = status();
	const TaskState state = m_cancel.load() ? TaskState::Cancelled : ended.error.isEmpty() ? TaskState::Done : TaskState::Failed;
	TaskCenter::instance().finish(token, state, state == TaskState::Done ? QObject::tr("%n file(s)", "", ended.entries) : ended.error);
}

BrowserIndex::Status BrowserIndex::status() const
{
	QMutexLocker lock(&m_mutex);
	loadLocked();
	Status out = m_status;
	if (!out.running) { out.entries = static_cast<int>(m_entries.size()); }
	return out;
}

std::vector<BrowserIndexEntry> BrowserIndex::entries() const
{
	QMutexLocker lock(&m_mutex);
	loadLocked();
	return m_entries;
}

void BrowserIndex::reload()
{
	QMutexLocker lock(&m_mutex);
	if (m_status.running) { return; }
	m_loaded = false;
	m_entries.clear();
	m_status = Status{};
	loadLocked();
}

void BrowserIndex::loadLocked() const
{
	if (m_loaded) { return; }
	m_loaded = true;
	QFile file(storePath());
	if (!file.open(QIODevice::ReadOnly)) { return; }
	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
	const QString refusal = storeRefusal(document, parseError);
	if (!refusal.isEmpty())
	{
		// cluster new-p8-288: a truncated or hand-edited store is not an empty index. It is reported
		// (Status::error, which browser.index_status carries) so the library can be rescanned - a scan
		// writes the store afresh - instead of a whole-library search that finds nothing in an index
		// that claims it loaded.
		m_status.error = QStringLiteral("the index at %1 could not be read (%2); rescan the library and it is rebuilt")
			.arg(storePath(), refusal);
		return;
	}
	const QJsonObject all = document.object();
	m_status.truncated = all.value(QStringLiteral("truncated")).toBool();
	for (const QJsonValue& value : all.value(QStringLiteral("entries")).toArray())
	{
		// A damaged or hand-edited store is held to the scan's own bounds: no pathless rows, at most MaxEntries.
		BrowserIndexEntry entry = entryFrom(value.toObject());
		if (entry.path.isEmpty()) { continue; }
		if (static_cast<int>(m_entries.size()) >= MaxEntries) { m_status.truncated = true; break; }
		m_entries.push_back(std::move(entry));
	}
	m_status.builtMs = jsonQint64(all.value(QStringLiteral("built_ms")));
	for (const QJsonValue& dir : all.value(QStringLiteral("dirs")).toArray()) { m_status.dirs << dir.toString(); }
	m_status.entries = static_cast<int>(m_entries.size());
}

bool BrowserIndex::save(const std::vector<BrowserIndexEntry>& entries, const Status& status) const
{
	QJsonArray list;
	for (const BrowserIndexEntry& entry : entries) { list.append(entryJson(entry)); }
	const QJsonObject all{{QStringLiteral("version"), 1}, {QStringLiteral("built_ms"), static_cast<double>(status.builtMs)},
		{QStringLiteral("truncated"), status.truncated}, {QStringLiteral("dirs"), QJsonArray::fromStringList(status.dirs)},
		{QStringLiteral("entries"), list}};
	QDir().mkpath(QFileInfo(storePath()).absolutePath());
	QSaveFile file(storePath());
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	const QByteArray document = QJsonDocument(all).toJson(QJsonDocument::Compact);
	const qint64 written = file.write(document);
	if (written != document.size())
	{
		// A write the kernel cuts short (a full disk, a quota) is not an error the device reports: it
		// returns fewer bytes. Committing that would replace the index with a truncated document, so
		// the store keeps the previous index and the scan reports the failure instead.
		file.cancelWriting();
		return false;
	}
	return file.commit();
}

QHash<QString, BrowserFeatures> browserMeasuredFeatures()
{
	// One copy, taken while entries() holds the lock and kept after it releases:
	// a search must never hold the index's mutex across a filesystem walk (a
	// background scan needs it to publish). Only measured entries are included: a
	// file the index holds no measurement for stays unknown to a tempo/key filter.
	QHash<QString, BrowserFeatures> out;
	for (const BrowserIndexEntry& entry : BrowserIndex::instance().entries())
	{
		if (entry.features.valid) { out.insert(entry.path, entry.features); }
	}
	return out;
}

} // namespace lmms
