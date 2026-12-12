/*
 * MasteringRunReportTest.cpp - a completed run counts the prior files IT wrote
 *                              (cluster new-p10-74)
 *
 * The document `mastering.run` publishes carries `replaced_count`, the number of
 * earlier revisions the run replaced. It was computed as the size of the
 * before-state capture - every .wav the output directory held when the run
 * started - so a directory that also held wav files outside the candidate set
 * made the run claim to have replaced every one of them. The count is now the
 * captured files whose path the run's OWN report names as written
 * (`source_render_file` and every candidate's `file`), which is what "replaced"
 * means and what a second run over its own outputs reports.
 *
 * Driven through `completeMasteringRun`, the product's own completion path: the
 * pending run the ACK publishes, the report the child writes on disk, and a real
 * directory of bytes. No thread, no timer, no clock.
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
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QProcess>
#include <QTemporaryDir>

#include "ControlMasteringSupport.h"
#include "ControlRegistry.h"  // ControlResult, the capture's typed refusal
#include "Engine.h"
#include "ProjectJournal.h"

using namespace lmms;
// The capture helper, the pending-run slot and the completion all live in
// lmms::control; the test drives them directly so it can read the published
// document back without a control socket.
using namespace lmms::control;

namespace
{

bool writeBytes(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return file.readAll();
}

//! One candidate row of the child's report, cut down to the key the run's
//! document is derived from here: the file this candidate was written to. The
//! measurements and verdicts a real row also carries are not this test's
//! subject.
QJsonObject candidateRow(const QString& name, const QString& file)
{
	QJsonObject row;
	row.insert(QStringLiteral("name"), name);
	row.insert(QStringLiteral("file"), file);
	return row;
}

//! The child's report as `zene master --report` writes it, reduced to the keys
//! the completion reads: the one source render and the candidate files.
QJsonObject reportDocument(const QString& sourceRenderFile, const QJsonArray& candidates)
{
	QJsonObject report;
	report.insert(QStringLiteral("candidate_count"), candidates.size());
	report.insert(QStringLiteral("candidates"), candidates);
	report.insert(QStringLiteral("render_count"), 1);
	report.insert(QStringLiteral("sample_rate"), 44100);
	report.insert(QStringLiteral("source_render_file"), sourceRenderFile);
	report.insert(QStringLiteral("format"), QStringLiteral("wav"));
	return report;
}

int intField(const QJsonObject& document, const char* key)
{
	return document.value(QLatin1String(key)).toInt();
}

} // namespace

class MasteringRunReportTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_root;
	//! Where completeRun() leaves the report the child would have written.
	QString m_reportPath;

	//! <root>/<name>/out: the directory one run masters into.
	QString makeRunDirectory(const QString& name)
	{
		const QString outDir = m_root.path() + QLatin1Char('/') + name + QStringLiteral("/out");
		if (!QDir().mkpath(outDir)) { return QString(); }
		return outDir;
	}

	//! The before-state as the product captures it: every .wav the directory
	//! holds, keyed by absolute path. False when the capture refused or found
	//! nothing, which every case here has to be able to tell apart.
	bool captureBefore(const QString& outDir, QMap<QString, QByteArray>* before)
	{
		ControlResult error;
		if (!captureMasteringWavDirectory(outDir, before, &error)) { return false; }
		return !before->isEmpty();
	}

	//! Drives ONE completion through the product's own path. \a report is written
	//! to the run's report path first; an EMPTY document writes no file at all,
	//! which is how a child that produced nothing is driven. Takes ownership of
	//! the run exactly as the product does - completeMasteringRun deletes it.
	bool completeRun(const QString& outDir, const QMap<QString, QByteArray>& before,
		const QJsonObject& report)
	{
		auto* run = new MasteringPendingRun;
		run->outDir = outDir;
		run->before = before;
		// Never started: the completion only hands it to the event loop.
		run->process = new QProcess;
		run->reportPath = m_reportPath;
		run->errorPath = run->reportPath + QStringLiteral(".stderr");
		// A previous case's report must never stand in for this run's absence.
		QFile::remove(run->reportPath);
		const bool written = report.isEmpty()
			|| writeBytes(run->reportPath, QJsonDocument(report).toJson());
		setMasteringPendingRun(run);
		completeMasteringRun(run, true, 0);
		return written;
	}

private slots:

	void initTestCase()
	{
		QVERIFY(m_root.isValid());
		m_reportPath = m_root.filePath(QStringLiteral("run-report.json"));
		Engine::init(true);
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! The finding: a wav in the output directory that is not part of the
	//! candidate set is captured for undo, but the run never wrote it, so it is
	//! not a revision the run replaced. Before the fix `replaced_count` was 2
	//! here - every file the capture held.
	void replacedCountExcludesWavsTheRunNeverWrote()
	{
		const QString outDir = makeRunDirectory(QStringLiteral("untouched"));
		QVERIFY(!outDir.isEmpty());
		const QString unrelated = QDir(outDir).filePath(QStringLiteral("unrelated-take.wav"));
		const QString replaced = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		const QString created = QDir(outDir).filePath(QStringLiteral("02_ebu-r128.wav"));
		QVERIFY(writeBytes(unrelated, QByteArray("RIFF-unrelated-take")));
		QVERIFY(writeBytes(replaced, QByteArray("RIFF-first-run")));

		QMap<QString, QByteArray> before;
		QVERIFY(captureBefore(outDir, &before));
		// Both are captured: undo has to be able to take the whole run back.
		QCOMPARE(before.size(), 2);

		// The run: one candidate overwritten, one written fresh. The unrelated
		// wav is not in the candidate set and keeps its bytes.
		QVERIFY(writeBytes(replaced, QByteArray("RIFF-second-run")));
		QVERIFY(writeBytes(created, QByteArray("RIFF-second-run-fresh")));
		QVERIFY(completeRun(outDir, before, reportDocument(QString(),
			QJsonArray{candidateRow(QStringLiteral("streaming-14"), replaced),
				candidateRow(QStringLiteral("ebu-r128"), created)})));

		QCOMPARE(masteringRunState(), QStringLiteral("completed"));
		const QJsonObject run = masteringLastRun();
		QCOMPARE(intField(run, "created_count"), 1);
		QVERIFY2(intField(run, "replaced_count") == 1,
			qPrintable(QStringLiteral("replaced_count is %1; the run wrote one of the two prior wavs")
				.arg(intField(run, "replaced_count"))));
		QCOMPARE(readBytes(unrelated), QByteArray("RIFF-unrelated-take"));

		// Counting is all this changes: the recorded step still holds the whole
		// capture and takes the run back in ONE undo.
		QVERIFY(Engine::projectJournal() != nullptr);
		QVERIFY(Engine::projectJournal()->canUndo());
		Engine::projectJournal()->undo();
		QCOMPARE(readBytes(replaced), QByteArray("RIFF-first-run"));
		QVERIFY(!QFile::exists(created));
		QCOMPARE(readBytes(unrelated), QByteArray("RIFF-unrelated-take"));
	}

	//! A second run over the first run's output directory really does replace
	//! every one of its files, its source render included, so the count is the
	//! whole directory - what the surface's own measurement records as
	//! "replaced_count 6". This slot keeps the fix from narrowing the count to
	//! the candidate rows alone.
	void replacedCountHoldsEveryPriorFileTheRunRewrote()
	{
		const QString outDir = makeRunDirectory(QStringLiteral("second-run"));
		QVERIFY(!outDir.isEmpty());
		const QString source = QDir(outDir).filePath(QStringLiteral("00_source-mix.wav"));
		const QString first = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		const QString second = QDir(outDir).filePath(QStringLiteral("02_ebu-r128.wav"));
		QVERIFY(writeBytes(source, QByteArray("RIFF-source-first-run")));
		QVERIFY(writeBytes(first, QByteArray("RIFF-streaming-first-run")));
		QVERIFY(writeBytes(second, QByteArray("RIFF-ebu-first-run")));

		QMap<QString, QByteArray> before;
		QVERIFY(captureBefore(outDir, &before));
		QCOMPARE(before.size(), 3);

		// The second run rewrites all three: its source render is re-rendered
		// and both candidates are written again.
		for (auto it = before.constBegin(); it != before.constEnd(); ++it)
		{
			QVERIFY(writeBytes(it.key(), QByteArray("RIFF-second-run")));
		}
		QVERIFY(completeRun(outDir, before, reportDocument(source,
			QJsonArray{candidateRow(QStringLiteral("streaming-14"), first),
				candidateRow(QStringLiteral("ebu-r128"), second)})));

		QCOMPARE(masteringRunState(), QStringLiteral("completed"));
		const QJsonObject run = masteringLastRun();
		QCOMPARE(intField(run, "created_count"), 0);
		QCOMPARE(intField(run, "replaced_count"), 3);
	}

	void replacedCountNormalizesAbsoluteOutputPaths()
	{
		const QString outDir = makeRunDirectory(QStringLiteral("path-spelling"));
		QVERIFY(!outDir.isEmpty());
		const QString source = QDir(outDir).filePath(QStringLiteral("00_source-mix.wav"));
		const QString candidate = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		QVERIFY(writeBytes(source, QByteArray("prior source")));
		QVERIFY(writeBytes(candidate, QByteArray("prior candidate")));
		QVERIFY(writeBytes(QDir(outDir).filePath(QStringLiteral("unrelated.wav")), QByteArray("unrelated")));
		QMap<QString, QByteArray> before;
		QVERIFY(captureBefore(outDir + QStringLiteral("/."), &before));
		QVERIFY(writeBytes(source, QByteArray("new source")));
		QVERIFY(writeBytes(candidate, QByteArray("new candidate")));
		const QString reportedDir = outDir + QStringLiteral("/.");
		QVERIFY(completeRun(reportedDir, before, reportDocument(
			reportedDir + QStringLiteral("/00_source-mix.wav"),
			QJsonArray{candidateRow(QStringLiteral("streaming-14"),
				reportedDir + QStringLiteral("/01_streaming-14.wav"))})));
		QCOMPARE(masteringRunState(), QStringLiteral("completed"));
		QCOMPARE(intField(masteringLastRun(), "replaced_count"), 2);
	}

	//! The same normalisation for a PARENT reference: the accepted output path is
	//! absolute and redundant by ".." rather than ".", and the two files the run
	//! rewrote must still be recognised as the captured ones (cluster new-p10-74,
	//! round 2: "an accepted absolute output path containing redundant path
	//! components"). `created_count` is asserted too: if the capture and the
	//! report disagree about the spelling, the run's own files are reported as new.
	void replacedCountNormalizesParentReferenceOutputPaths()
	{
		const QString outDir = makeRunDirectory(QStringLiteral("parent-spelling"));
		QVERIFY(!outDir.isEmpty());
		QVERIFY(QDir().mkpath(outDir + QStringLiteral("/sub")));
		const QString spelling = outDir + QStringLiteral("/sub/..");
		const QString source = QDir(outDir).filePath(QStringLiteral("00_source-mix.wav"));
		const QString candidate = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		QVERIFY(writeBytes(source, QByteArray("prior source")));
		QVERIFY(writeBytes(candidate, QByteArray("prior candidate")));
		QVERIFY(writeBytes(QDir(outDir).filePath(QStringLiteral("unrelated.wav")),
			QByteArray("unrelated")));

		QMap<QString, QByteArray> before;
		QVERIFY(captureBefore(spelling, &before));
		QVERIFY(writeBytes(source, QByteArray("new source")));
		QVERIFY(writeBytes(candidate, QByteArray("new candidate")));
		QVERIFY(completeRun(spelling, before, reportDocument(
			spelling + QStringLiteral("/00_source-mix.wav"),
			QJsonArray{candidateRow(QStringLiteral("streaming-14"),
				spelling + QStringLiteral("/01_streaming-14.wav"))})));

		QCOMPARE(masteringRunState(), QStringLiteral("completed"));
		const QJsonObject run = masteringLastRun();
		QCOMPARE(intField(run, "replaced_count"), 2);
		QCOMPARE(intField(run, "created_count"), 0);
	}

	//! The failure path publishes no document at all, so a run that wrote no
	//! report cannot invent a replaced count either, and leaves the directory
	//! exactly as it found it.
	void aRunWithoutAReportPublishesNoReplacedCount()
	{
		const QString outDir = makeRunDirectory(QStringLiteral("failed"));
		QVERIFY(!outDir.isEmpty());
		const QString candidate = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		QVERIFY(writeBytes(candidate, QByteArray("RIFF-prior")));
		QMap<QString, QByteArray> before;
		QVERIFY(captureBefore(outDir, &before));

		setMasteringRunState(QStringLiteral("idle"), QString());
		setMasteringLastRun(QJsonObject());
		QVERIFY(completeRun(outDir, before, QJsonObject()));

		QCOMPARE(masteringRunState(), QStringLiteral("failed"));
		QVERIFY2(!masteringRunError().isEmpty(), "the failure said nothing about why");
		QVERIFY2(masteringLastRun().isEmpty(), "a failed run published a document");
		QCOMPARE(readBytes(candidate), QByteArray("RIFF-prior"));
	}
};

QTEST_GUILESS_MAIN(MasteringRunReportTest)

#include "MasteringRunReportTest.moc"
