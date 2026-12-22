/*
 * PluginScanCache.cpp - on-disk cache of plugin scan results plus a quarantine list.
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

#include "PluginScanCache.h"

// std::sort, for records()' deterministic path order.
#include <algorithm>
#include <cmath>
#include <limits>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include "ConfigManager.h"
#include "Plugin.h"

namespace lmms
{

namespace
{

constexpr auto s_hasDescriptor = "has-descriptor";
constexpr auto s_notAPlugin = "not-a-plugin";
constexpr auto s_loadFailed = "load-failed";

/*! The largest cache file load() reads and save() writes. A cache is a few kilobytes
    per plugin, so this is tens of thousands of plugins; a bigger file is corrupt or
    not ours, and reading it whole could exhaust memory. */
constexpr qint64 s_maxCacheFileBytes = 64LL * 1024 * 1024;

QString statusToString(PluginScanRecord::Status status)
{
	switch (status)
	{
	case PluginScanRecord::Status::HasDescriptor: return s_hasDescriptor;
	case PluginScanRecord::Status::NotAPlugin: return s_notAPlugin;
	case PluginScanRecord::Status::LoadFailed: return s_loadFailed;
	}
	return s_notAPlugin;
}

/*! The one spelling every quarantine entry is stored and compared in: the
    clean absolute path. The scan checks a candidate's absoluteFilePath(), so
    a relative or dotted entry stored verbatim can never match it and the
    quarantined plugin would be scanned anyway. cleanPath also resolves "."
    and ".." without touching symlinks (canonicalisation would, and could
    hide a different file than the one the scan saw), and it leaves an
    absolute pseudo-path such as an Audio Unit's "/AudioUnits/..." unchanged. */
QString normalizedQuarantinePath(const QString& path)
{
	return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool statusFromString(const QString& text, PluginScanRecord::Status& out)
{
	if (text == QLatin1String(s_hasDescriptor)) { out = PluginScanRecord::Status::HasDescriptor; return true; }
	if (text == QLatin1String(s_notAPlugin)) { out = PluginScanRecord::Status::NotAPlugin; return true; }
	if (text == QLatin1String(s_loadFailed)) { out = PluginScanRecord::Status::LoadFailed; return true; }
	return false;
}

QJsonObject recordToJson(const PluginScanRecord& rec)
{
	QJsonObject obj;
	obj.insert("path", rec.filePath);
	obj.insert("size", double(rec.size));
	obj.insert("mtime", double(rec.mtimeMs));
	obj.insert("status", statusToString(rec.status));
	if (!rec.error.isEmpty()) { obj.insert("error", rec.error); }
	if (rec.status == PluginScanRecord::Status::HasDescriptor)
	{
		obj.insert("name", rec.name);
		obj.insert("displayName", rec.displayName);
		obj.insert("description", rec.description);
		obj.insert("author", rec.author);
		obj.insert("version", rec.version);
		obj.insert("type", rec.type);
		obj.insert("supportedFileTypes", rec.supportedFileTypes);
		obj.insert("logoName", rec.logoName);
		obj.insert("logoHasInlinePixmap", rec.logoHasInlinePixmap);
		obj.insert("subPluginFeatures", rec.hasSubPluginFeatures);
	}
	return obj;
}

/*! A JSON number as a qint64, or false when it is not a whole number in qint64's range: a cache
    file can say 1e300, and converting that is undefined. -2^63 and 2^63 are exact doubles. */
bool wholeNumberFrom(const QJsonValue& value, qint64* out)
{
	if (!value.isDouble()) { return false; }
	const double number = value.toDouble();
	if (!(number >= -9223372036854775808.0 && number < 9223372036854775808.0)) { return false; }
	if (number != std::floor(number)) { return false; }
	*out = static_cast<qint64>(number);
	return true;
}

bool stringFieldFromJson(const QJsonObject& obj, const char* key, QString& out)
{
	const QJsonValue value = obj.value(key);
	if (!value.isString()) { return false; }
	out = value.toString();
	return true;
}

bool boolFieldFromJson(const QJsonObject& obj, const char* key, bool& out)
{
	const QJsonValue value = obj.value(key);
	if (!value.isBool()) { return false; }
	out = value.toBool();
	return true;
}

bool intFieldFromJson(const QJsonObject& obj, const char* key, int& out)
{
	qint64 whole = 0;
	if (!wholeNumberFrom(obj.value(key), &whole)) { return false; }
	if (whole < std::numeric_limits<int>::min() || whole > std::numeric_limits<int>::max()) { return false; }
	out = static_cast<int>(whole);
	return true;
}

/*! The error text recordToJson() writes only when non-empty: absent is fine,
    present must be a string. */
bool errorFieldFromJson(const QJsonObject& obj, PluginScanRecord& out)
{
	const QJsonValue value = obj.value("error");
	if (value.isUndefined()) { out.error.clear(); return true; }
	if (!value.isString()) { return false; }
	out.error = value.toString();
	return true;
}

/*! The descriptor strings recordToJson() writes for a HasDescriptor record.
    Every field must be present as a string - a missing or mistyped field
    silently defaulted to empty before, and a record carrying
    subPluginFeatures:false was then served as a descriptor with empty names.
    Empty description/author/supportedFileTypes/logoName stay valid: a
    descriptor can truthfully carry none of those. Name and displayName are
    the descriptor's identity, so they must be non-empty. */
bool descriptorStringsFromJson(const QJsonObject& obj, PluginScanRecord& out)
{
	struct StringField { const char* key; QString PluginScanRecord::* member; };
	const StringField fields[] = {
		{"name", &PluginScanRecord::name},
		{"displayName", &PluginScanRecord::displayName},
		{"description", &PluginScanRecord::description},
		{"author", &PluginScanRecord::author},
		{"supportedFileTypes", &PluginScanRecord::supportedFileTypes},
		{"logoName", &PluginScanRecord::logoName},
	};
	for (const StringField& field : fields)
	{
		if (!stringFieldFromJson(obj, field.key, out.*(field.member))) { return false; }
	}
	return !out.name.isEmpty() && !out.displayName.isEmpty();
}

/*! The descriptor version, type and the two rebuild flags, with the same
    presence-and-type rule. The type must be a concrete Plugin::Type
    (Instrument..Other): Undefined (255) is the "no type known" sentinel, and
    serving it would misclassify the plugin under no real type; any other
    out-of-range value likewise cannot be rebuilt into a descriptor. A
    missing flag defaulted before (logoHasInlinePixmap to false, which can
    wrongly make an inline-logo descriptor look rebuildable). */
bool descriptorScalarsFromJson(const QJsonObject& obj, PluginScanRecord& out)
{
	if (!intFieldFromJson(obj, "version", out.version)) { return false; }
	if (!intFieldFromJson(obj, "type", out.type)) { return false; }
	if (out.type < static_cast<int>(Plugin::Type::Instrument)
		|| out.type > static_cast<int>(Plugin::Type::Other)) { return false; }
	if (!boolFieldFromJson(obj, "logoHasInlinePixmap", out.logoHasInlinePixmap)) { return false; }
	return boolFieldFromJson(obj, "subPluginFeatures", out.hasSubPluginFeatures);
}

/*! One malformed record is dropped, not the whole file: returns false for a
    record that cannot be trusted at all. Dropping a HasDescriptor record is
    the safe direction - lookup() misses, so the scan loads the file instead
    of serving a descriptor rebuilt from invented defaults. */
bool recordFromJson(const QJsonObject& obj, PluginScanRecord& out)
{
	if (!obj.value("path").isString() || obj.value("path").toString().isEmpty()) { return false; }
	out.filePath = obj.value("path").toString();
	if (!wholeNumberFrom(obj.value("size"), &out.size) || !wholeNumberFrom(obj.value("mtime"), &out.mtimeMs)) { return false; }
	if (!statusFromString(obj.value("status").toString(), out.status)) { return false; }
	if (!errorFieldFromJson(obj, out)) { return false; }
	if (out.status != PluginScanRecord::Status::HasDescriptor) { return true; }
	return descriptorStringsFromJson(obj, out) && descriptorScalarsFromJson(obj, out);
}

/*!
 * Read and parse the cache file.
 *
 * Failure is reported once and is never fatal: the caller gets false and an
 * empty document, so the scan repeats all the work instead of trusting
 * anything it could not read.
 */
bool readCacheFile(const QString& path, QJsonDocument& out)
{
	QFile file(path);
	if (!file.exists()) { return false; } // no cache yet: a full scan, not an error
	if (!file.open(QIODevice::ReadOnly))
	{
		qWarning() << "plugin-scan-cache: cannot read" << path << "-" << file.errorString()
			<< "- scanning all plugins";
		return false;
	}
	// Checked before the read: a file of any size must not be loaded whole just to be
	// rejected by the parser.
	if (file.size() > s_maxCacheFileBytes)
	{
		qWarning() << "plugin-scan-cache: ignoring" << path << "- larger than" << s_maxCacheFileBytes
			<< "bytes - scanning all plugins";
		return false;
	}

	QJsonParseError parseError{};
	out = QJsonDocument::fromJson(file.readAll(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !out.isObject())
	{
		qWarning() << "plugin-scan-cache: ignoring corrupt cache" << path << "-"
			<< parseError.errorString() << "- scanning all plugins";
		out = QJsonDocument();
		return false;
	}
	return true;
}

} // namespace


PluginScanCache::PluginScanCache(const QString& filePath) :
	m_filePath(filePath)
{
}


QString PluginScanCache::defaultFilePath()
{
	// An explicit path wins: tests and portable installs point this at a
	// scratch file (an empty value means "no persistence").
	if (qEnvironmentVariableIsSet("LMMS_PLUGIN_SCAN_CACHE"))
	{
		return qEnvironmentVariable("LMMS_PLUGIN_SCAN_CACHE");
	}
	// The product writes plugin-scan-cache.json next to the user's "plugins"
	// directory. No application (a bare library user, a unit test) and no
	// working directory yet means there is nowhere to persist to, and the scan
	// stays a plain full scan - which is exactly what today's behaviour is.
	if (QCoreApplication::instance() == nullptr) { return QString(); }
	const QString workingDir = ConfigManager::inst()->workingDir();
	if (!QDir(workingDir).exists()) { return QString(); }
	return workingDir + "plugin-scan-cache.json";
}


bool PluginScanCache::load()
{
	m_files.clear();
	m_quarantine.clear();
	m_dirty = false;

	if (!isPersistent()) { return false; }

	QJsonDocument doc;
	if (!readCacheFile(m_filePath, doc)) { return false; }

	const QJsonObject root = doc.object();
	if (root.value("version").toInt(0) != s_formatVersion)
	{
		qWarning() << "plugin-scan-cache: ignoring" << m_filePath
			<< "written in an unknown format version" << root.value("version").toInt(0)
			<< "- scanning all plugins";
		return false;
	}

	readFileRecords(root);
	readQuarantine(root);
	m_dirty = false;
	return true;
}


void PluginScanCache::readFileRecords(const QJsonObject& root)
{
	for (const QJsonValue& value : root.value("files").toArray())
	{
		PluginScanRecord rec;
		if (value.isObject() && recordFromJson(value.toObject(), rec)) { m_files.insert(rec.filePath, rec); }
	}
}


void PluginScanCache::readQuarantine(const QJsonObject& root)
{
	for (const QJsonValue& value : root.value("quarantine").toArray())
	{
		const QJsonObject entry = value.toObject();
		const QString path = entry.value("path").toString();
		if (path.isEmpty()) { continue; }
		const QString normalized = normalizedQuarantinePath(path);
		bool known = false;
		for (const auto& existing : m_quarantine)
		{
			if (existing.first == normalized) { known = true; break; }
		}
		if (known) { continue; }
		m_quarantine.append({normalized, entry.value("reason").toString()});
	}
}


bool PluginScanCache::save() const
{
	if (!isPersistent()) { return false; }

	QJsonArray files;
	for (const PluginScanRecord& rec : m_files) { files.append(recordToJson(rec)); }

	QJsonArray quarantine;
	for (const auto& entry : m_quarantine)
	{
		QJsonObject obj;
		obj.insert("path", entry.first);
		obj.insert("reason", entry.second);
		quarantine.append(obj);
	}

	QJsonObject root;
	root.insert("version", s_formatVersion);
	root.insert("files", files);
	root.insert("quarantine", quarantine);

	const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
	// The same limit as load(): a cache that could not be read back is not written.
	if (bytes.size() > s_maxCacheFileBytes)
	{
		qWarning() << "plugin-scan-cache: not writing" << m_filePath << "- larger than" << s_maxCacheFileBytes
			<< "bytes";
		return false;
	}

	// QSaveFile: the previous cache stays intact unless the new one lands whole.
	QSaveFile out(m_filePath);
	if (!out.open(QIODevice::WriteOnly))
	{
		qWarning() << "plugin-scan-cache: cannot write" << m_filePath << "-" << out.errorString();
		return false;
	}
	if (out.write(bytes) < 0 || !out.commit())
	{
		qWarning() << "plugin-scan-cache: cannot write" << m_filePath << "-" << out.errorString();
		return false;
	}
	m_dirty = false;
	return true;
}


const PluginScanRecord* PluginScanCache::lookup(const QFileInfo& file) const
{
	const auto it = m_files.constFind(file.absoluteFilePath());
	if (it == m_files.constEnd()) { return nullptr; }

	const PluginScanRecord& rec = *it;
	if (rec.size != file.size() || rec.mtimeMs != file.lastModified().toMSecsSinceEpoch()) { return nullptr; }
	return &rec;
}


void PluginScanCache::store(const PluginScanRecord& record)
{
	if (record.filePath.isEmpty()) { return; }

	// "Unchanged" is defined as "would be written identically": the JSON form
	// is the cache's own notion of a record, so comparing it needs no
	// field-by-field list to keep in sync with the serialiser.
	const auto it = m_files.constFind(record.filePath);
	if (it != m_files.constEnd() && recordToJson(*it) == recordToJson(record))
	{
		return; // unchanged: do not dirty the cache
	}

	m_files.insert(record.filePath, record);
	m_dirty = true;
}


const PluginScanRecord* PluginScanCache::record(const QString& path) const
{
	const auto it = m_files.constFind(path);
	if (it == m_files.constEnd()) { return nullptr; }
	return &*it;
}


QList<PluginScanRecord> PluginScanCache::records() const
{
	QList<PluginScanRecord> out = m_files.values();
	// Sorted by path: the hash's order is unspecified, so a caller that reports
	// this list twice would otherwise see it move for no reason.
	std::sort(out.begin(), out.end(),
		[](const PluginScanRecord& left, const PluginScanRecord& right) {
			return left.filePath < right.filePath;
		});
	return out;
}


bool PluginScanCache::isQuarantined(const QString& path) const
{
	if (path.isEmpty()) { return false; }
	const QString normalized = normalizedQuarantinePath(path);
	for (const auto& entry : m_quarantine)
	{
		if (entry.first == normalized) { return true; }
	}
	return false;
}


QString PluginScanCache::quarantineReason(const QString& path) const
{
	if (path.isEmpty()) { return QString(); }
	const QString normalized = normalizedQuarantinePath(path);
	for (const auto& entry : m_quarantine)
	{
		if (entry.first == normalized) { return entry.second; }
	}
	return QString();
}


void PluginScanCache::addToQuarantine(const QString& path, const QString& reason)
{
	if (path.isEmpty() || isQuarantined(path)) { return; }
	m_quarantine.append({normalizedQuarantinePath(path), reason});
	m_dirty = true;
}


bool PluginScanCache::removeFromQuarantine(const QString& path)
{
	if (path.isEmpty()) { return false; }
	const QString normalized = normalizedQuarantinePath(path);
	for (auto it = m_quarantine.begin(); it != m_quarantine.end(); ++it)
	{
		if (it->first == normalized)
		{
			m_quarantine.erase(it);
			m_dirty = true;
			return true;
		}
	}
	return false;
}

} // namespace lmms
