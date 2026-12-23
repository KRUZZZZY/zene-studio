/*
 * ControlDeviceState.cpp - device state files and the preset directory layout
 *                          behind plugin.state_* / plugin.preset_* (SPEC A14).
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

#include "ControlDeviceSupport.h"

#include <utility>

#include <QCryptographicHash>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QSet>
#include <QTextStream>
#include <QUrl>

#include "BounceInPlace.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "Effect.h"
#include "Instrument.h"
#include "InstrumentTrack.h"

namespace lmms
{

namespace
{

//! State/preset files use the original control-data cap; project documents
//! match DataFile's existing recovery bound.
constexpr qint64 ControlDataReadLimit = 64LL * 1024 * 1024;
constexpr qint64 ProjectDocumentReadLimit = 256LL * 1024 * 1024;
constexpr qint64 ControlFileReadChunkSize = 64LL * 1024;

qint64 controlFileReadLimit(ControlFileReadPurpose purpose)
{
	return purpose == ControlFileReadPurpose::ProjectDocument
		? ProjectDocumentReadLimit : ControlDataReadLimit;
}

bool controlReadBoundedFile(QFile& file, const QString& path, QByteArray* bytes,
	ControlResult* error, qint64 limit)
{
	const qint64 fileSize = file.size();
	if (fileSize > limit)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 exceeds the %2-byte control file limit")
				.arg(path).arg(limit));
		return false;
	}
	QByteArray contents;
	if (fileSize > 0) { contents.reserve(static_cast<qsizetype>(fileSize)); }
	while (!file.atEnd())
	{
		const qint64 remaining = limit - contents.size();
		const QByteArray chunk = file.read(qMin(ControlFileReadChunkSize, remaining + 1));
		if (chunk.size() > remaining)
		{
			*error = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("%1 exceeds the %2-byte control file limit")
					.arg(path).arg(limit));
			return false;
		}
		if (chunk.isEmpty())
		{
			if (file.atEnd() && file.error() == QFileDevice::NoError) { break; }
			*error = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("cannot read %1 (%2)").arg(path, file.errorString()));
			return false;
		}
		contents.append(chunk);
	}
	if (file.error() != QFileDevice::NoError)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("cannot read %1 (%2)").arg(path, file.errorString()));
		return false;
	}
	*bytes = std::move(contents);
	return true;
}

//! True when @a path is @a base itself or one of its descendants.
bool equalsOrInside(const QString& path, const QString& base)
{
	return path == base || path.startsWith(base.endsWith(QLatin1Char('/')) ? base : base + QLatin1Char('/'));
}


//! A backslash is a path separator on Windows and an ordinary filename
//! character elsewhere, so separator handling follows the host.
bool isPresetSeparator(const QChar ch)
{
#ifdef Q_OS_WIN32
	return ch == QLatin1Char('/') || ch == QLatin1Char('\\');
#else
	return ch == QLatin1Char('/');
#endif
}

QStringList presetPathComponents(const QString& path)
{
	QStringList components; QString current;
	for (const QChar ch : path) {
		if (!isPresetSeparator(ch)) { current.append(ch); continue; }
		if (!current.isEmpty()) { components.append(current); }
		current.clear();
	}
	if (!current.isEmpty()) { components.append(current); }
	return components;
}

//! Makes @a path absolute WITHOUT cleaning it: QDir::cleanPath resolves ".."
//! lexically, which is not how the filesystem traverses a path through a
//! symlink ("link/.." pops the link target's parent).
QString absolutePresetPath(const QString& path)
{ return QFileInfo(path).isAbsolute() ? path : QDir::currentPath() + QLatin1Char('/') + path; }

QString joinPresetPath(const QString& resolved, const QString& component)
{
	return resolved.endsWith(QLatin1Char('/')) ? resolved + component : resolved + QLatin1Char('/') + component;
}

//! The root prefix of an absolute path ("/", "C:/" or "//server/share") and
//! the index of its first walked component in @a components.
QString presetPathPrefix(const QString& absolutePath, const QStringList& components, int* first)
{
	if (absolutePath.size() > 2 && absolutePath.at(1) == QLatin1Char(':')) {
		*first = 1;
		return absolutePath.left(2) + QLatin1Char('/');
	}
	if (absolutePath.size() > 1 && absolutePath.at(0) == QLatin1Char('/') && absolutePath.at(1) == QLatin1Char('/')) {
		*first = qMin(components.size(), 2);
		QString prefix(2, QLatin1Char('/'));
		for (int i = 0; i < *first; ++i) { prefix = joinPresetPath(prefix, components.at(i)); }
		return prefix;
	}
	*first = 0; return QStringLiteral("/");
}

/*! Resolves @a absolutePath as filesystem operations traverse it: component
 *  by component, replacing a symlink with its canonical target BEFORE any
 *  following ".." is applied. False when a symlink on the way has no
 *  canonical path (dangling or looping). Non-existing components are plain
 *  names by definition. */
bool walkPresetPath(const QString& absolutePath, QString* resolvedOut)
{
	const QStringList components = presetPathComponents(absolutePath);
	int first = 0; const QString prefix = presetPathPrefix(absolutePath, components, &first);
	QString resolved = prefix;
	for (int i = first; i < components.size(); ++i) {
		const QString& component = components.at(i);
		if (component == QLatin1String(".")) { continue; }
		if (component == QLatin1String("..")) {
			if (resolved != prefix) { resolved = QDir::cleanPath(resolved + QStringLiteral("/..")); }
			continue;
		}
		const QString candidate = joinPresetPath(resolved, component);
		if (QFileInfo(candidate).isSymLink()) {
			const QString canonical = QFileInfo(candidate).canonicalFilePath();
			if (canonical.isEmpty()) { return false; }
			resolved = QDir::cleanPath(canonical);
			continue;
		}
		resolved = candidate;
	}
	*resolvedOut = QDir::cleanPath(resolved); return true;
}

/*! The real filesystem roots @a baseDir names. A search-path alias
 *  ("data:/presets/") expands to one root per registered search path:
 *  containment must hold under every root, because QFile/QDir pick the first
 *  root where the named file/directory exists. ":/" has no traversal; a
 *  drive letter is not an alias. */
QStringList presetBaseRoots(const QString& baseDir, bool* resourceOnly)
{
	*resourceOnly = false;
	const int colon = baseDir.indexOf(QLatin1Char(':')), slash = baseDir.indexOf(QLatin1Char('/'));
	if (colon < 0 || colon == 1 || (slash >= 0 && colon > slash)) { return {baseDir}; }
	if (colon == 0) { *resourceOnly = true; return {baseDir}; }
	const QStringList paths = QDir::searchPaths(baseDir.left(colon));
	if (paths.isEmpty()) { return {baseDir}; }
	QStringList roots;
	for (const QString& path : paths) { roots.append(path + baseDir.mid(colon + 1)); }
	return roots;
}

/*! @a baseDir + @a folder + '/', or empty when that directory would not stay
 *  inside @a baseDir under traversal-faithful resolution for the real base
 *  and every search-path root it expands to. The returned string is the
 *  unaltered concatenation for every folder that stays inside, so presets
 *  already saved under such a folder are found exactly where they were. */
QString containedPresetDir(const QString& baseDir, const QString& folder)
{
	bool resourceOnly = false;
	const QStringList roots = presetBaseRoots(baseDir, &resourceOnly);
	if (resourceOnly) {
		const QString cleanBase = QDir::cleanPath(baseDir);
		const QString cleaned = QDir::cleanPath(baseDir + folder + QLatin1Char('/'));
		return equalsOrInside(cleaned, cleanBase) ? baseDir + folder + QLatin1Char('/') : QString();
	}
	for (const QString& root : roots) {
		const QString rootWithSlash = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
		QString resolvedRoot, resolvedCandidate;
		if (!walkPresetPath(absolutePresetPath(rootWithSlash), &resolvedRoot)
			|| !walkPresetPath(absolutePresetPath(rootWithSlash + folder), &resolvedCandidate)
			|| !equalsOrInside(resolvedCandidate, resolvedRoot)) { return QString(); }
	}
	return baseDir + folder + QLatin1Char('/');
}

//! A directory name for @a identity that keeps it distinct: percent-encoding is
//! injective, so two identities never share a folder, and it removes every
//! path separator and a leading "..". A name too long for a file system is cut
//! and tagged with a hash of the whole identity, so it stays distinct.
QString encodedPresetFolderName(const QString& identity)
{
	constexpr int MaxEncodedLength = 160;
	QString encoded = QString::fromLatin1(QUrl::toPercentEncoding(identity));
	if (encoded.size() > MaxEncodedLength)
	{
		const QByteArray digest = QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha1).toHex();
		encoded = encoded.left(MaxEncodedLength - digest.size() - 1) + QLatin1Char('-')
			+ QString::fromLatin1(digest);
	}
	return encoded;
}

//! The first of a key's identity attributes (VST3 `class`, CLAP `id`, LV2 `uri`, AU `component`, VST2
//! `name`) that is not empty, as its name and value; both empty when the key carries none.
std::pair<QString, QString> hostedIdentity(const Plugin::Descriptor::SubPluginFeatures::Key& key)
{
	for (const char* attribute : {"class", "id", "uri", "component", "name"})
	{
		const QString identity = key.attributes.value(QLatin1String(attribute));
		if (!identity.isEmpty()) { return {QString::fromLatin1(attribute), identity}; }
	}
	return {};
}

//! The preset folder of a hosted effect. A LADSPA key names its plugin by
//! `plugin` and keeps that name as before. The other hosts carry their stable
//! identity under another attribute (VST3 `class`, CLAP `id`, LV2 `uri`, AU
//! `component`, VST2 `name`), so the folder is built from that identity, behind
//! the host module's name: two plugins of one host, or of two hosts, no longer
//! share a folder. Empty when the key carries none of them.
QString hostedPresetFolder(const Plugin::Descriptor::SubPluginFeatures::Key& key, const QString& hostName)
{
	const QString ladspa = key.attributes.value(QStringLiteral("plugin"));
	if (!ladspa.isEmpty()) { return ladspa; }
	const std::pair<QString, QString> identity = hostedIdentity(key);
	if (identity.second.isEmpty()) { return QString(); }
	return hostName + QLatin1Char('-') + encodedPresetFolderName(identity.second);
}

//! Cluster 4984: remembers on @a handle the folder a hosted effect's presets lived in before the folder
//! became per plugin (the key's `plugin` attribute, else the host module's name) and the identity the
//! new folder comes from, so presets saved in the old shared folder can be found again. Nothing is
//! remembered when the folder did not change (LADSPA, a key with no identity).
void noteLegacyFolder(ControlDeviceHandle* handle, const Plugin::Descriptor::SubPluginFeatures::Key& key)
{
	const QString ladspa = key.attributes.value(QStringLiteral("plugin"));
	const QString old = ladspa.isEmpty() ? handle->pluginName : ladspa;
	const std::pair<QString, QString> identity = hostedIdentity(key);
	if (old == handle->folder || identity.second.isEmpty()) { return; }
	handle->legacyFolder = old;
	handle->identityAttribute = identity.first;
	handle->identityValue = identity.second;
}

} // namespace

bool resolveControlDevice(const ControlTarget& target, const QString& pluginId,
	ControlDeviceHandle* handle, ControlResult* error)
{
	if (pluginId == QLatin1String("inst"))
	{
		if (target.instrumentTrack == nullptr || target.instrumentTrack->instrument() == nullptr)
		{
			*error = ControlResult::failure(ControlErrorKind::NotFound,
				QStringLiteral("target %1 carries no instrument").arg(target.id));
			return false;
		}
		handle->track = target.instrumentTrack;
		const Instrument* instrument = handle->track->instrument();
		handle->pluginName = QString::fromUtf8(instrument->descriptor()->name);
		// The product's own preset folder name for an instrument track.
		handle->folder = handle->track->instrumentName();
		if (handle->folder.isEmpty()) { handle->folder = handle->pluginName; }
		return true;
	}

	handle->effect = resolveControlEffect(target, pluginId, error);
	if (handle->effect == nullptr) { return false; }
	handle->pluginName = QString::fromUtf8(handle->effect->descriptor()->name);
	// A hosted plugin is identified by its own label or class/id, not by the
	// host module's name, so its presets do not collide with every other
	// device of that host.
	const Plugin::Descriptor::SubPluginFeatures::Key& key = handle->effect->key();
	handle->folder = key.isValid() ? hostedPresetFolder(key, handle->pluginName)
								   : handle->pluginName;
	if (handle->folder.isEmpty()) { handle->folder = handle->pluginName; }
	if (key.isValid()) { noteLegacyFolder(handle, key); }
	return true;
}

QByteArray controlDeviceStateBytes(const ControlDeviceHandle& handle)
{
	if (handle.effect != nullptr)
	{
		return controlEffectStateXml(handle.effect).toUtf8();
	}
	// The product's instrument preset: the same DataFile + Track::savePreset
	// path the instrument window's "save preset" uses, so the file it writes
	// is one the browser can also load.
	DataFile dataFile(DataFile::Type::InstrumentTrackSettings);
	QDomElement& content = dataFile.content();
	handle.track->savePreset(dataFile, content);
	content.setAttribute(QStringLiteral("muted"), 0);
	content.setAttribute(QStringLiteral("solo"), 0);
	content.setAttribute(QStringLiteral("mutedBeforeSolo"), 0);

	QString xml;
	QTextStream stream(&xml);
	dataFile.write(stream);
	return xml.toUtf8();
}

ControlResult controlRestoreDeviceState(const ControlDeviceHandle& handle, const QByteArray& bytes)
{
	if (handle.effect != nullptr)
	{
		return controlRestoreEffectState(handle.effect, bytes);
	}
	DataFile dataFile(bytes);
	// The null check alone is not a validation: DataFile selects its content
	// element BY the root's `type` attribute (DataFile::loadData's
	// `root.elementsByTagName(typeName(m_type))`), so ANY other product
	// document - a saved project, whose root names a `song` content element -
	// resolves a content element that is not an instrument-track preset at all.
	// loadPreset was handed it and `restored: true` was reported regardless.
	// The content `type` this check reads has to HAVE parsed as well: toInt()
	// answers 0 for a missing or nonnumeric attribute, and 0 is the instrument
	// track's own type, so an unparsed type would pass this comparison.
	// This is the check track.preset_load already makes
	// (ControlCommandsTrackPresets.cpp).
	bool typeParsed = false;
	const int presetType = dataFile.content().attribute(QStringLiteral("type")).toInt(&typeParsed);
	if (dataFile.content().isNull() || !typeParsed
		|| presetType != static_cast<int>(handle.track->type()))
	{
		return ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("the file is not an instrument-track preset document"));
	}
	handle.track->loadPreset(dataFile.content());

	QJsonObject result;
	result.insert(QStringLiteral("restored"), true);
	result.insert(QStringLiteral("plugin"), handle.pluginName);
	return ControlResult::success(result);
}

ControlResult controlRestoreCapturedState(const QString& targetId, const QString& pluginId,
	const QByteArray& bytes)
{
	ControlTarget target;
	ControlResult error;
	if (!resolveControlTarget(targetId, &target, &error)) { return error; }
	ControlDeviceHandle handle;
	if (!resolveControlDevice(target, pluginId, &handle, &error)) { return error; }
	return controlRestoreDeviceState(handle, bytes);
}

QString controlUserPresetDir(const ControlDeviceHandle& handle)
{
	return containedPresetDir(ConfigManager::inst()->userPresetsDir(), handle.folder);
}

QString controlFactoryPresetDir(const ControlDeviceHandle& handle)
{
	return containedPresetDir(ConfigManager::inst()->factoryPresetsDir(), handle.folder);
}

namespace
{

//! The old shared folder's user or factory directory (trailing slash included);
//! empty when the legacy folder has traversal components or a symlink escapes.
QString legacyPresetDir(const ControlDeviceHandle& handle, bool factory)
{
	if (handle.legacyFolder.isEmpty()) { return QString(); }
	const QString root = factory ? ConfigManager::inst()->factoryPresetsDir()
								 : ConfigManager::inst()->userPresetsDir();
	return containedPresetDir(root, handle.legacyFolder);
}

//! True with *error set to InvalidArgs when an own or legacy folder of @a handle
//! would escape its preset directory (one empty directory).
bool presetFolderEscape(const ControlDeviceHandle& handle, ControlResult* error)
{
	const bool own = controlUserPresetDir(handle).isEmpty() || controlFactoryPresetDir(handle).isEmpty();
	const bool legacy = !handle.legacyFolder.isEmpty()
		&& (legacyPresetDir(handle, false).isEmpty() || legacyPresetDir(handle, true).isEmpty());
	if (!own && !legacy) { return false; }
	if (error != nullptr) { *error = ControlResult::failure(ControlErrorKind::InvalidArgs,
		QStringLiteral("'%1' is not a preset folder: it would escape the preset directory")
			.arg(legacy ? handle.legacyFolder : handle.folder)); }
	return true;
}

//! Cluster 4984: whether the preset file at @a path in the old shared folder was written for @a handle's
//! plugin: a device state document of its plugin whose embedded key carries the identity its folder is
//! built from. A file with no key, another plugin's key or unreadable XML does not belong.
bool legacyPresetBelongs(const ControlDeviceHandle& handle, const QString& path)
{
	if (handle.effect == nullptr) { return false; }
	QByteArray bytes;
	ControlResult ignored;
	if (!controlReadFileBytes(path, &bytes, &ignored)) { return false; }
	QDomDocument doc;
	if (!doc.setContent(bytes)) { return false; }
	const QDomElement root = doc.documentElement();
	if (root.tagName() != QLatin1String("zenepluginstate")
		|| root.attribute(QStringLiteral("plugin")) != handle.pluginName)
	{
		return false;
	}
	const QDomElement keyElement = root.firstChildElement(handle.effect->nodeName())
		.firstChildElement(QStringLiteral("key"));
	if (keyElement.isNull()) { return false; }
	const Plugin::Descriptor::SubPluginFeatures::Key key(keyElement);
	return key.attributes.value(handle.identityAttribute) == handle.identityValue;
}

QFileInfoList presetFiles(const QString& dir)
{
	if (dir.isEmpty()) { return {}; }
	return QDir(dir).entryInfoList({QStringLiteral("*.xpf")}, QDir::Files, QDir::Name);
}

QJsonObject presetEntry(const QFileInfo& entry, bool factory, bool legacy)
{
	QJsonObject preset;
	preset.insert(QStringLiteral("name"), entry.completeBaseName());
	preset.insert(QStringLiteral("path"), entry.absoluteFilePath());
	preset.insert(QStringLiteral("factory"), factory);
	preset.insert(QStringLiteral("bytes"), static_cast<qint64>(entry.size()));
	if (legacy) { preset.insert(QStringLiteral("legacy"), true); }
	return preset;
}

//! Appends the preset files of one of the device's own folders and notes their file names in @a taken.
void appendOwnPresets(QJsonArray* presets, QSet<QString>* taken, const QString& dir, bool factory)
{
	for (const QFileInfo& entry : presetFiles(dir))
	{
		taken->insert(entry.fileName());
		presets->append(presetEntry(entry, factory, false));
	}
}

//! Appends the files of an old shared folder that belong to the device and are not hidden by a same-named
//! file of its own folders.
void appendLegacyPresets(QJsonArray* presets, const ControlDeviceHandle& handle, bool factory,
	const QSet<QString>& taken)
{
	const QString dir = legacyPresetDir(handle, factory);
	if (dir.isEmpty()) { return; }
	for (const QFileInfo& entry : presetFiles(dir))
	{
		if (taken.contains(entry.fileName()) || !legacyPresetBelongs(handle, entry.absoluteFilePath())) { continue; }
		presets->append(presetEntry(entry, factory, true));
	}
}

ControlPresetLocation legacyPresetLocation(const ControlDeviceHandle& handle, const QString& fileName)
{
	if (handle.legacyFolder.isEmpty()) { return ControlPresetLocation(); }
	for (const bool factory : {false, true})
	{
		const QString dir = legacyPresetDir(handle, factory);
		if (dir.isEmpty()) { continue; }
		const QString path = dir + fileName;
		if (QFileInfo::exists(path) && legacyPresetBelongs(handle, path))
		{
			return ControlPresetLocation{path, factory, true};
		}
	}
	return ControlPresetLocation();
}

} // namespace

bool controlCheckDevicePresetFolders(const ControlDeviceHandle& handle, ControlResult* error)
{
	return !presetFolderEscape(handle, error);
}

QJsonArray controlListDevicePresets(const ControlDeviceHandle& handle, ControlResult* error)
{
	if (!controlCheckDevicePresetFolders(handle, error)) { return QJsonArray(); }
	QJsonArray presets;
	QSet<QString> taken;
	appendOwnPresets(&presets, &taken, controlUserPresetDir(handle), false);
	appendOwnPresets(&presets, &taken, controlFactoryPresetDir(handle), true);
	if (!handle.legacyFolder.isEmpty()) {
		appendLegacyPresets(&presets, handle, false, taken);
		appendLegacyPresets(&presets, handle, true, taken);
	}
	return presets;
}

ControlPresetLocation controlFindDevicePreset(const ControlDeviceHandle& handle, const QString& fileName,
	ControlResult* error)
{
	if (!controlCheckDevicePresetFolders(handle, error)) { return ControlPresetLocation(); }
	const QString userDir = controlUserPresetDir(handle);
	if (!userDir.isEmpty() && QFileInfo::exists(userDir + fileName))
		{ return ControlPresetLocation{userDir + fileName, false, false}; }
	const QString factoryDir = controlFactoryPresetDir(handle);
	if (!factoryDir.isEmpty() && QFileInfo::exists(factoryDir + fileName))
		{ return ControlPresetLocation{factoryDir + fileName, true, false}; }
	return legacyPresetLocation(handle, fileName);
}

bool controlReadFileBytes(const QString& path, QByteArray* bytes, ControlResult* error,
	ControlFileReadPurpose purpose)
{
	QFile file(path);
	if (!file.exists())
	{
		*error = ControlResult::failure(ControlErrorKind::NotFound,
			QStringLiteral("no such file: %1").arg(path));
		return false;
	}
	if (!file.open(QIODevice::ReadOnly))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("cannot read %1 (%2)").arg(path, file.errorString()));
		return false;
	}
	return controlReadBoundedFile(file, path, bytes, error, controlFileReadLimit(purpose));
}

bool controlWriteFileBytes(const QString& path, const QByteArray& bytes, bool overwrite,
	ControlResult* error)
{
	if (QFileInfo::exists(path) && !overwrite)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 already exists; pass \"overwrite\":true to replace it").arg(path));
		return false;
	}
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("cannot write %1 (%2)").arg(path, file.errorString()));
		return false;
	}
	if (file.write(bytes) != bytes.size() || !file.commit())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("could not write %1").arg(path));
		return false;
	}
	return true;
}

QString controlSha256OfBytes(const QByteArray& bytes)
{
	return QString::fromLatin1(
		QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QJsonObject controlFileSnapshot(const QString& path)
{
	QJsonObject snapshot;
	snapshot.insert(QStringLiteral("path"), path);
	const QFileInfo info(path);
	snapshot.insert(QStringLiteral("existed"), info.exists());
	if (!info.exists()) { return snapshot; }

	// Bounded in memory as well as in the record: the path may name any file, so the
	// hash is streamed and only the first ControlSnapshotLimit bytes are ever read.
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return snapshot; }
	const qint64 size = file.size();
	snapshot.insert(QStringLiteral("previous_bytes"), size);
	snapshot.insert(QStringLiteral("previous_sha256"), BounceInPlace::sha256OfFile(path));
	snapshot.insert(QStringLiteral("previous_truncated"), size > ControlSnapshotLimit);
	controlInsertPreviousContent(&snapshot, file.read(ControlSnapshotLimit));
	return snapshot;
}

void controlInsertPreviousContent(QJsonObject* snapshot, const QByteArray& bytes)
{
	const QByteArray bounded = bytes.left(ControlSnapshotLimit);
	// `previous_content` stays the readable text view (invalid UTF-8 becomes U+FFFD there), so
	// existing readers see what they always did; `previous_content_base64` is byte-exact and is
	// what an undo of a non-UTF-8 file must restore from.
	snapshot->insert(QStringLiteral("previous_content"), QString::fromUtf8(bounded));
	snapshot->insert(QStringLiteral("previous_content_base64"),
		QString::fromLatin1(bounded.toBase64()));
}

bool controlSafePresetName(const QString& name, ControlResult* error)
{
	const bool unsafe = name.isEmpty() || name.contains(QLatin1Char('/')) ||
		name.contains(QLatin1Char('\\')) || name.contains(QLatin1String("..")) ||
		name.startsWith(QLatin1Char('.'));
	if (unsafe)
	{
		*error = ControlResult::failure(ControlErrorKind::InvalidArgs,
			QStringLiteral("'%1' is not a preset name: a bare file name without path separators "
				"is required").arg(name));
		return false;
	}
	return true;
}

QString controlPresetFileName(const QString& name)
{
	return name.endsWith(QLatin1String(".xpf")) ? name : name + QLatin1String(".xpf");
}

} // namespace lmms
