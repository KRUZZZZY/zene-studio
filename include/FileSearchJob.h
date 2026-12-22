/*
 * FileSearchJob.h
 *
 * Copyright (c) 2025 saker <sakertooth@gmail.com>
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

#ifndef LMMS_GUI_FILE_SEARCH_JOB_H
#define LMMS_GUI_FILE_SEARCH_JOB_H

#include <QDir>
#include <QObject>
#include <QString>
#include <future>

namespace lmms::gui {
//! The `FileSearchJob` class allows for searching for files on the filesystem.
//! Searching occurs on a background thread, and results are emitted as a Qt slot back to the user.
class FileSearchJob : public QObject
{
	Q_OBJECT
public:
	//! Represents a search task to be carried out by the search job.
	struct Task
	{
		QString filter;					 //! The filter to be tokenized.
		QStringList paths;				 //! The list of paths to search recursively through.
		QStringList extensions;			 //! The list of allowed extensions.
		QFlags<QDir::Filter> dirFilters; //! The directory filter flag.
	};

	//! Create a search job with the given @p parent (if any).
	FileSearchJob(QObject* parent = nullptr);

	//! Stop processing and destroys the object.
	~FileSearchJob();

	FileSearchJob(const FileSearchJob&) = delete;
	FileSearchJob(FileSearchJob&&) = delete;
	FileSearchJob& operator=(const FileSearchJob&) = delete;
	FileSearchJob& operator=(FileSearchJob&&) = delete;

	//! Commit to searching with the given @p task.
	//! Cancels any previous search.
	//! Callers can connect to the provided signals to interact with the search and its progress.
	void search(Task task, quint64 generation);

	//! Stop the active search, if any, and wait for its worker to finish. Does nothing when no
	//! search is active, so a caller can cancel unconditionally.
	void cancel();

#ifdef LMMS_TESTING
	//! Test seam: whether a committed search task is still held. The next search() waits for it,
	//! so a scan whose query the user abandoned shows up here until it is collected or cancelled.
	//! Compiled out of the shipped build.
	bool hasActiveSearchForTesting() const { return m_task.valid(); }
#endif

signals:
	//! Emitted when the search job has found a matching path.
	void foundMatch(quint64 generation, const QString& path);

	//! Emitted when the search job has started searching, tagged with its @p generation.
	void started(quint64 generation);

	//! Emitted when the search job has finished searching, tagged with its @p generation.
	void finished(quint64 generation);

private:
	void runSearch(Task task, quint64 generation);
	std::future<void> m_task;
	std::atomic_flag m_stop = ATOMIC_FLAG_INIT;
};
} // namespace lmms::gui

#endif // LMMS_GUI_FILE_SEARCH_JOB_H
