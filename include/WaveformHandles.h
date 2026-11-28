/*
 * WaveformHandles.h - large waveform payloads handed over as files (Q050-523, Rune E7)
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

#ifndef LMMS_WAVEFORM_HANDLES_H
#define LMMS_WAVEFORM_HANDLES_H

#include <memory>

#include <QByteArray>
#include <QList>
#include <QString>

#include "lmms_export.h"

class QTemporaryDir;

namespace lmms::waveform
{

/*! encoding:"file": the reply's bytes written to a file the caller reads, instead of carried in the
 *  reply. Plain files work on every platform the engine runs on (no shared memory to map).
 *
 *  The rules, each tested (WaveformPeaksTest):
 *   - one private directory per store, made by QTemporaryDir under the parent (the instance's temp
 *     directory, so its TMPDIR): a fresh, unguessable name, mode 0700 on POSIX, made lazily on the
 *     first write and made again when it has gone missing or was replaced by a symlink;
 *   - a handle is 32 lowercase hex digits from the system CSPRNG; its file is `<handle>.f32` in that
 *     directory, created with NewOnly (O_CREAT|O_EXCL: an existing name, a symlink included, fails
 *     instead of being followed or overwritten);
 *   - release() accepts only a well-formed handle this store wrote, so no argument names a path;
 *   - bounded: at most MaxCount files and MaxBytes bytes, least recently written evicted first;
 *     a single payload over MaxBytes is refused;
 *   - clear() removes every file and the directory; the instance calls it when it quits.
 *  Main (control) thread only. */
class LMMS_EXPORT HandleStore
{
public:
	static constexpr int MaxCount = 32;
	static constexpr qint64 MaxBytes = qint64{128} * 1024 * 1024;

	struct Handle
	{
		QString id;
		QString path;
		qint64 bytes = 0;
	};

	//! The instance's store, under QDir::tempPath(); cleared when the application quits.
	static HandleStore& instance();

	explicit HandleStore(QString parent, int maxCount = MaxCount, qint64 maxBytes = MaxBytes);
	~HandleStore();
	HandleStore(const HandleStore&) = delete;
	HandleStore& operator=(const HandleStore&) = delete;

	//! Writes @a bytes to a new handle file. False with @a error when the payload is over the cap or
	//! the file cannot be made.
	bool write(const QByteArray& bytes, Handle* handle, QString* error);
	//! Removes handle @a id's file. False with @a error when @a id is not a handle this store holds.
	bool release(const QString& id, QString* error);
	//! Whether @a id has the handle shape (32 lowercase hex digits).
	static bool wellFormed(const QString& id);
	//! Removes every file and the directory.
	void clear();

	int count() const { return static_cast<int>(m_handles.size()); }
	qint64 bytes() const { return m_bytes; }
	//! The private directory; empty until the first write.
	QString directory() const;

private:
	//! The directory exists and is a directory, not a link put in its place.
	bool directoryIntact() const;
	bool ensureDirectory(QString* error);
	void evictFor(qint64 incoming);
	void dropFront();

	QString m_parent;
	int m_maxCount;
	qint64 m_maxBytes;
	std::unique_ptr<QTemporaryDir> m_dir;
	QList<Handle> m_handles;  //!< oldest first
	qint64 m_bytes = 0;
};

} // namespace lmms::waveform

#endif // LMMS_WAVEFORM_HANDLES_H
