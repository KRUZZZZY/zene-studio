/*
 * BounceOutputsTest.cpp - what a bounce's callers report about a failed output rollback.
 *
 * The output lifecycle itself lives in BounceInPlace::installPreparedOutput /
 * rollbackPreparedOutput (src/core/BounceOutputs.cpp). This test drives the two
 * CALLERS' own entry points - BatchFreeze::rollbackOutputs (batch freeze) and
 * RenderQueue::rollbackBouncedEdit (queued bounce) - over real files in a temporary
 * directory, so the text a job error receives is the product's, not a copy of it.
 *
 * Deterministic: a destination is blocked with a non-empty directory (QFile::remove
 * cannot remove it) and a preserved take is missing where the value object names it.
 * No thread, child process, sleep or clock is involved.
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

#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include "BatchFreeze.h"
#include "BounceInPlace.h"
#include "RenderQueue.h"

using namespace lmms;

namespace
{

bool writeFile(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

//! A destination that cannot be removed: a non-empty directory, on Linux, macOS and Windows alike.
bool blockWithDirectory(const QString& path)
{
	return QDir().mkpath(path) && writeFile(QDir(path).filePath(QStringLiteral("blocker")), "x");
}

} // namespace

class BounceOutputsTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	QString out(const QString& name) const { return QDir(m_dir.path()).filePath(name); }

private slots:
	void initTestCase() { QVERIFY(m_dir.isValid()); }

	/*! A batch that cannot put a preserved take back must not report only the original error: every
	 *  failed target is named as `trk-<id>: <reason>`, the reason carries the backup path that still
	 *  holds that take, and the job error it is appended to is the one the caller publishes. A target
	 *  with nothing preserved contributes nothing, and the file that appeared at a destination since
	 *  the failure is left alone. */
	void batchRollbackFailuresNameEveryPreservedTake()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QDir root(dir.path());
		BatchFreezeJob job;
		for (const int trackId : {3, 7})
		{
			BatchFreezeTarget target;
			target.trackId = trackId;
			target.prepared.outputPath = root.filePath(QStringLiteral("take-%1.wav").arg(trackId));
			target.prepared.backupPath = target.prepared.outputPath + QStringLiteral(".backup.kept");
			target.prepared.replacedPrevious = true;
			QVERIFY(writeFile(target.prepared.outputPath, "written after the failure"));
			QVERIFY(writeFile(target.prepared.backupPath, "previous output"));
			job.targets.push_back(target);
		}
		BatchFreezeTarget restored;
		restored.trackId = 9;
		job.targets.push_back(restored);

		QString error = QStringLiteral("could not install the completed render");
		BounceInPlace::appendReason(&error, BatchFreeze::rollbackOutputs(job));

		QVERIFY2(error.contains(QStringLiteral("trk-3: ")), qPrintable(error));
		QVERIFY2(error.contains(QStringLiteral("trk-7: ")), qPrintable(error));
		QVERIFY2(error.contains(job.targets[0].prepared.backupPath), qPrintable(error));
		QVERIFY2(error.contains(job.targets[1].prepared.backupPath), qPrintable(error));
		QVERIFY2(!error.contains(QStringLiteral("trk-9")), qPrintable(error));
		QVERIFY2(error.startsWith(QStringLiteral("could not install the completed render; ")), qPrintable(error));
		// The files that appeared at the blocked destinations are still there.
		QCOMPARE(readFile(job.targets[0].prepared.outputPath), QByteArray("written after the failure"));
		QCOMPARE(readFile(job.targets[1].prepared.outputPath), QByteArray("written after the failure"));
	}

	/*! The queued bounce's own rollback call is what puts a preserved output's name into the job's
	 *  error. While the destination cannot be freed it names the render it could not remove and keeps
	 *  the installed flag; once the render is gone and the restore fails it names the backup that still
	 *  holds the previous output, and the retained state restores it when the take is back. */
	void queuedBounceRollbackReportsThePreservedOutput()
	{
		BounceInPlace::PreparedRender prepared;
		prepared.outputPath = out(QStringLiteral("bounce.wav"));
		prepared.stagedPath = out(QStringLiteral("bounce.wav.part.staged.wav"));
		QVERIFY(writeFile(prepared.outputPath, "previous output"));
		QVERIFY(writeFile(prepared.stagedPath, "new render"));

		QString error;
		QVERIFY2(BounceInPlace::installPreparedOutput(&prepared, &error), qPrintable(error));
		QVERIFY(prepared.installed);
		QVERIFY(prepared.replacedPrevious);
		const QString backup = prepared.backupPath;
		QVERIFY(!backup.isEmpty());

		// Block the destination so the rollback cannot remove the render it installed.
		QVERIFY(QFile::remove(prepared.outputPath));
		QVERIFY(blockWithDirectory(prepared.outputPath));

		// No journal on this call: the file half alone, which is what applyFinishedBounce appends.
		const QString reason = RenderQueue::rollbackBouncedEdit(&prepared, nullptr, 0);
		QVERIFY2(reason.contains(prepared.outputPath), qPrintable(reason));
		QVERIFY2(prepared.installed, "the render is still at the destination");
		QCOMPARE(prepared.backupPath, backup);

		// Unblocked, the render goes; with the preserved take missing, the restore cannot happen and the
		// reason the job error receives names the backup that still holds the previous output.
		QVERIFY(QDir(prepared.outputPath).removeRecursively());
		QVERIFY(QFile::remove(backup));
		const QString restoreReason = RenderQueue::rollbackBouncedEdit(&prepared, nullptr, 0);
		QVERIFY2(restoreReason.contains(backup), qPrintable(restoreReason));
		QVERIFY2(!prepared.installed, "the render was removed, so the rollback must not claim it is installed");
		QCOMPARE(prepared.backupPath, backup);

		// With the take back where the value object names it, the retained state restores it.
		QVERIFY(writeFile(backup, "previous output"));
		const QString third = RenderQueue::rollbackBouncedEdit(&prepared, nullptr, 0);
		QVERIFY2(third.isEmpty(), qPrintable(third));
		QVERIFY(prepared.backupPath.isEmpty());
		QVERIFY(!prepared.installed);
		QCOMPARE(readFile(prepared.outputPath), QByteArray("previous output"));
	}
};

int main(int argc, char** argv)
{
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	BounceOutputsTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "BounceOutputsTest.moc"
