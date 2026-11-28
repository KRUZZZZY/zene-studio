/*
 * WaveformHandles.cpp - large waveform payloads handed over as files (Q050-523, Rune E7)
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

#include "WaveformHandles.h"

#include <algorithm>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QTemporaryDir>

namespace lmms::waveform
{

namespace
{

QString freshId()
{
	quint32 words[4];
	QRandomGenerator::system()->fillRange(words);
	QString id;
	for (const quint32 word : words) { id += QStringLiteral("%1").arg(word, 8, 16, QLatin1Char('0')); }
	return id;
}

void setError(QString* error, const QString& text)
{
	if (error != nullptr) { *error = text; }
}

} // namespace

HandleStore& HandleStore::instance()
{
	static HandleStore* store = [] {
		auto* made = new HandleStore(QDir::tempPath());
		if (QCoreApplication::instance() != nullptr)
		{
			QObject::connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, [made] { made->clear(); });
		}
		return made;
	}();
	return *store;
}

HandleStore::HandleStore(QString parent, int maxCount, qint64 maxBytes)
	: m_parent(std::move(parent)), m_maxCount(maxCount), m_maxBytes(maxBytes)
{
}

HandleStore::~HandleStore()
{
	clear();
}

bool HandleStore::wellFormed(const QString& id)
{
	if (id.size() != 32) { return false; }
	return std::all_of(id.cbegin(), id.cend(), [](QChar c) {
		return (c >= QLatin1Char('0') && c <= QLatin1Char('9')) || (c >= QLatin1Char('a') && c <= QLatin1Char('f'));
	});
}

QString HandleStore::directory() const
{
	return m_dir ? m_dir->path() : QString();
}

bool HandleStore::directoryIntact() const
{
	if (!m_dir) { return false; }
	const QFileInfo info(m_dir->path());
	return info.isDir() && !info.isSymLink();
}

bool HandleStore::ensureDirectory(QString* error)
{
	if (m_dir)
	{
		if (directoryIntact()) { return true; }
		// Gone, or replaced by a link: never write through it. Forget what it held and start a new one.
		m_dir->setAutoRemove(false);
		m_dir.reset();
		m_handles.clear();
		m_bytes = 0;
	}
	auto dir = std::make_unique<QTemporaryDir>(QDir(m_parent).filePath(QStringLiteral("zene-waveform-XXXXXX")));
	if (!dir->isValid())
	{
		setError(error, QStringLiteral("cannot make the handle directory under %1: %2").arg(m_parent, dir->errorString()));
		return false;
	}
	// QTemporaryDir makes it 0700 already; said again so the rule does not rest on a default.
	QFile::setPermissions(dir->path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
	m_dir = std::move(dir);
	return true;
}

void HandleStore::dropFront()
{
	const Handle oldest = m_handles.takeFirst();
	if (directoryIntact()) { QFile::remove(oldest.path); }
	m_bytes -= oldest.bytes;
}

void HandleStore::evictFor(qint64 incoming)
{
	while (!m_handles.isEmpty() && (m_handles.size() >= m_maxCount || m_bytes + incoming > m_maxBytes)) { dropFront(); }
}

bool HandleStore::write(const QByteArray& bytes, Handle* handle, QString* error)
{
	if (bytes.size() > m_maxBytes)
	{
		setError(error, QStringLiteral("%1 bytes is over the handle store's %2-byte cap").arg(bytes.size()).arg(m_maxBytes));
		return false;
	}
	if (!ensureDirectory(error)) { return false; }
	evictFor(bytes.size());
	Handle made{freshId(), QString(), bytes.size()};
	made.path = QDir(m_dir->path()).filePath(made.id + QStringLiteral(".f32"));
	QFile file(made.path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
	{
		setError(error, QStringLiteral("cannot create %1: %2").arg(made.path, file.errorString()));
		return false;
	}
	if (file.write(bytes) != bytes.size() || !file.flush())
	{
		setError(error, QStringLiteral("cannot write %1: %2").arg(made.path, file.errorString()));
		file.close();
		QFile::remove(made.path);
		return false;
	}
	file.close();
	m_handles.append(made);
	m_bytes += made.bytes;
	*handle = made;
	return true;
}

bool HandleStore::release(const QString& id, QString* error)
{
	if (!wellFormed(id))
	{
		setError(error, QStringLiteral("'%1' is not a handle: a handle is 32 lowercase hex digits").arg(id));
		return false;
	}
	for (qsizetype i = 0; i < m_handles.size(); ++i)
	{
		if (m_handles.at(i).id != id) { continue; }
		const Handle gone = m_handles.takeAt(i);
		if (directoryIntact()) { QFile::remove(gone.path); }
		m_bytes -= gone.bytes;
		return true;
	}
	setError(error, QStringLiteral("no handle %1: it was released, evicted, or never made").arg(id));
	return false;
}

void HandleStore::clear()
{
	while (!m_handles.isEmpty()) { dropFront(); }
	m_bytes = 0;
	if (!m_dir) { return; }
	if (directoryIntact()) { m_dir->remove(); }
	else { m_dir->setAutoRemove(false); }  // a link put in its place is not followed
	m_dir.reset();
}

} // namespace lmms::waveform
