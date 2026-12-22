/*
 * MasteringUndoFailureTest.cpp - a mastering undo reports the file operations it
 *                                 could not complete (cluster 4056, BUG 8)
 *
 * `recordMasteringUndo` records the inverse of one `mastering.run`: remove every
 * file the run created, write back every file the directory already held. The
 * closure used to ignore the result of `QFile::remove()` and `QFile::write()`, so
 * an undo over a read-only directory answered "undone" while the run's outputs
 * were still on disk. The failure now travels through the channel the rest of the
 * undo system uses (`recordActionRestoreFailure`, read back by `control.undo` as a
 * typed `Refused`), and this file holds both halves to account on real files:
 *
 *   - a removal the filesystem refused, and a write it refused, are REPORTED;
 *   - an undo that can do its work is silent and byte-exact.
 *
 * The failure is provoked with directory and file permissions, so it needs no
 * timing, no sleep and no race. Root ignores those permissions, so the failure
 * cases skip there (QSKIP) rather than assert a behaviour the kernel does not
 * implement for euid 0.
 *
 * The ownership half is here too (cluster new-p8-77): WHAT the step removes is
 * taken from the run's own report, so a .wav another process puts in out_dir
 * while the child renders is not this run's file and survives the undo.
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

#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

#include "ControlMasteringSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "ProjectJournal.h"

using namespace lmms;
// The mastering capture/undo helpers and the action-restore failure channel all
// live in lmms::control; the test drives them directly rather than through a
// command so it can read the recorded reason back itself.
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

#ifndef Q_OS_UNIX
//! Only the POSIX permission model can make a removal fail deterministically.
void skipUnlessPermissionsCanRefuse()
{
	QSKIP("file permissions cannot refuse a removal on this platform");
}
#else
void skipUnlessPermissionsCanRefuse()
{
	if (::geteuid() == 0) { QSKIP("euid 0 ignores the permission bits this test refuses with"); }
}
#endif

} // namespace

class MasteringUndoFailureTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_root;

	//! The directory one run masters into, and the two paths this test watches.
	QString m_runDir;
	QString m_created;   //!< the file the run creates (absent before the run)
	QString m_replaced;  //!< the file the run overwrites (held bytes before it)
	QByteArray m_original;  //!< what m_replaced held before the run

	//! Whether the command that runs WHILE a run is in flight is still in effect
	//! (cluster 3052): its own recorded step sets it, and its undo action clears it.
	bool m_intervening = false;

	//! Lays down one run's effect on disk - `mix.wav` overwritten with new bytes,
	//! `alt.wav` created - and records its inverse from the before-state the
	//! product's own capture reads. False means a step of the SETUP failed; the
	//! assertions are in the caller because QVERIFY needs a void function.
	bool layDownRun(const QString& name)
	{
		m_runDir = m_root.path() + QLatin1Char('/') + name;
		if (!QDir().mkpath(m_runDir)) { return false; }
		m_created = m_runDir + QStringLiteral("/alt.wav");
		m_replaced = m_runDir + QStringLiteral("/mix.wav");
		m_original = QByteArray("RIFF-before-the-run");
		if (!writeBytes(m_replaced, m_original)) { return false; }

		QMap<QString, QByteArray> before;
		ControlResult error;
		if (!captureMasteringWavDirectory(m_runDir, &before, &error)) { return false; }
		if (before.value(m_replaced) != m_original) { return false; }

		// The run itself: the mastered candidate appears, the previous one is
		// replaced. `created` is what the run added, which is what undo removes.
		if (!writeBytes(m_replaced, QByteArray("RIFF-after-the-run"))) { return false; }
		if (!writeBytes(m_created, QByteArray("RIFF-the-run-created-this"))) { return false; }
		recordMasteringUndo(QStringList{m_created}, before);
		return Engine::projectJournal() != nullptr && Engine::projectJournal()->canUndo();
	}

	//! The mutating command that runs WHILE a render is in flight (cluster 3052):
	//! one journal action and one honest A16 record, the shape every mutating
	//! command has (the shim ControlRegistryNestingTest uses). False when the call
	//! did not go through or left no step.
	bool runInterveningEdit(ControlRegistry* registry)
	{
		ControlCommand command;
		command.id = QStringLiteral("test.mastering_intervening_edit");
		command.group = QStringLiteral("test");
		command.verb = QStringLiteral("mastering_intervening_edit");
		command.mutating = true;
		command.handler = [this](const QJsonObject&) {
			Engine::projectJournal()->addJournalAction([this] { m_intervening = false; },
				[this] { m_intervening = true; });
			m_intervening = true;
			QJsonObject transaction{{QStringLiteral("before"), QJsonObject{{QStringLiteral("value"), 0}}},
				{QStringLiteral("inverse"), QJsonObject{{QStringLiteral("op"), QStringLiteral("control.undo")}}},
				{QStringLiteral("reversible"), true},
				{QStringLiteral("mechanism"), QStringLiteral("the test's one action checkpoint")}};
			return ControlResult::success(QJsonObject{{QStringLiteral("__transaction"), transaction}});
		};
		registry->registerCommand(command);
		return registry->invoke(command.id).ok && m_intervening;
	}

	//! Finishes one run the way the child's finished() signal does: the report the
	//! child writes, the pending run in the slot, and the completion. False when
	//! the run did not complete.
	bool completeOneRun(const QString& outDir, const QString& scratchDir, const QString& created)
	{
		QJsonObject row{{QStringLiteral("name"), QStringLiteral("streaming-14")},
			{QStringLiteral("file"), created}};
		QJsonObject report{{QStringLiteral("candidate_count"), 1}, {QStringLiteral("render_count"), 1},
			{QStringLiteral("candidates"), QJsonArray{row}}};
		const QString reportPath = QDir(scratchDir).filePath(QStringLiteral("report.json"));
		if (!writeBytes(reportPath, QJsonDocument(report).toJson(QJsonDocument::Indented))) { return false; }
		auto* run = new MasteringPendingRun;
		run->outDir = outDir;
		run->reportPath = reportPath;
		run->process = new QProcess;
		setMasteringPendingRun(run);
		setMasteringRunState(QStringLiteral("running"));
		completeMasteringRun(run, true, 0);  // takes ownership of run
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		return masteringRunState() == QLatin1String("completed");
	}

	//! Gives the run directory owner read+traverse but NOT write: creating and
	//! removing an entry inside it is then refused by the kernel, byte writes to
	//! an already-open file are not. Cleared again in cleanup() so QTemporaryDir
	//! can delete the tree.
	void makeDirectoryUnwritable()
	{
		QVERIFY(QFile::setPermissions(m_runDir,
			QFileDevice::ReadOwner | QFileDevice::ExeOwner));
		QVERIFY2(!(QFile::permissions(m_runDir) & QFileDevice::WriteOwner),
			"the directory is still owner-writable, so the removal could not be refused");
	}

	void cleanup() { QFile::setPermissions(m_runDir, QFileDevice::ReadOwner
		| QFileDevice::WriteOwner | QFileDevice::ExeOwner); }

private slots:

	void initTestCase()
	{
		QVERIFY(m_root.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! BUG 8, half one: the run created a file and the filesystem refuses to
	//! remove it. Before the fix the undo was silent about it.
	void undoReportsACreatedFileItCouldNotRemove()
	{
		skipUnlessPermissionsCanRefuse();
		QVERIFY(layDownRun(QStringLiteral("cannot-remove")));
		makeDirectoryUnwritable();
		clearActionRestoreFailure();

		Engine::projectJournal()->undo();

		const QString reason = takeActionRestoreFailure();
		QVERIFY2(!reason.isEmpty(), "undo removed nothing and reported nothing: the refusal was swallowed");
		QVERIFY2(reason.contains(m_created), qPrintable(reason));
		QVERIFY2(reason.contains(QStringLiteral("could not remove")), qPrintable(reason));
		QVERIFY2(QFileInfo::exists(m_created), "the file is gone, so the removal was not refused");
		// The other half of the same step still ran: a failure does not abort the
		// inverse, it is reported.
		QCOMPARE(readBytes(m_replaced), m_original);
	}

	//! BUG 8, half two: the file the run replaced cannot be written back.
	void undoReportsAFileItCouldNotWriteBack()
	{
		skipUnlessPermissionsCanRefuse();
		QVERIFY(layDownRun(QStringLiteral("cannot-write")));
		QVERIFY2(QFile::setPermissions(m_replaced, QFileDevice::ReadOwner),
			"could not make the file read-only");
		clearActionRestoreFailure();

		Engine::projectJournal()->undo();

		const QString reason = takeActionRestoreFailure();
		QVERIFY2(!reason.isEmpty(), "the failed write-back was swallowed");
		QVERIFY2(reason.contains(m_replaced), qPrintable(reason));
		QVERIFY2(reason.contains(QStringLiteral("could not write")), qPrintable(reason));
		QVERIFY2(!QFileInfo::exists(m_created), "the created file was not removed");
	}

	//! The user's path to the same failure: `control.undo` turns the recorded
	//! reason into a typed Refused naming the file, instead of answering
	//! `undone: true` over files that are still there.
	void controlUndoReportsTheMasteringFailure()
	{
		skipUnlessPermissionsCanRefuse();
		QVERIFY(layDownRun(QStringLiteral("control-undo")));
		makeDirectoryUnwritable();

		const ControlResult undone = ControlRegistry::instance()->invoke(
			QStringLiteral("control.undo"));

		QVERIFY2(!undone.ok, "control.undo answered success while the run's output is still on disk");
		QCOMPARE(undone.errorKind, ControlErrorKind::Refused);
		QVERIFY2(undone.errorMessage.contains(m_created), qPrintable(undone.errorMessage));
		QVERIFY2(QFileInfo::exists(m_created), "the file is gone, so the removal was not refused");
	}

	//! The success path, byte-exact: the created file is removed, the replaced
	//! file holds exactly what it held before the run, and nothing is reported.
	void undoOfARunThatCouldBeTakenBackRestoresAndRemovesByteExactly()
	{
		QVERIFY(layDownRun(QStringLiteral("taken-back")));
		clearActionRestoreFailure();

		Engine::projectJournal()->undo();

		QVERIFY2(takeActionRestoreFailure().isEmpty(), "a successful undo reported a failure");
		QVERIFY2(!QFileInfo::exists(m_created), "undo did not remove the file the run created");
		QCOMPARE(readBytes(m_replaced), m_original);
	}

	/*! The OWNERSHIP half of the same inverse (cluster new-p8-77): `created` is
	 *  the set the run's own report names, never a before/after scan of out_dir.
	 *  A .wav another process drops into out_dir while the child renders is not
	 *  this run's file: it must survive the undo with its bytes intact, while the
	 *  run's own two outputs go and the revision it overwrote comes back byte for
	 *  byte - one honest step, no collateral damage.
	 *
	 *  Deterministic by construction: this test writes the report and the files,
	 *  so nothing waits on a render, a child process or a clock. The seam is
	 *  `completeMasteringRun`, the exported completion the child's finished()
	 *  signal drives in production. */
	void undoRemovesOnlyTheFilesTheRunReported()
	{
		QTemporaryDir out;
		QTemporaryDir scratch;
		QTemporaryDir elsewhere;
		QVERIFY(out.isValid());
		QVERIFY(scratch.isValid());
		QVERIFY(elsewhere.isValid());
		const QString outDir = out.path();

		// A revision the directory already holds. The run overwrites it, so undo
		// RESTORES it - it is not one of the files this run created.
		const QString replaced = QDir(outDir).filePath(QStringLiteral("previous-master.wav"));
		QVERIFY(writeBytes(replaced, QByteArrayLiteral("the revision before the run")));
		QMap<QString, QByteArray> before;
		ControlResult captureError;
		QVERIFY2(captureMasteringWavDirectory(outDir, &before, &captureError),
			qPrintable(captureError.errorMessage));

		// What the child writes - the source render and one candidate - and, in
		// the same directory while it renders, a wav ANOTHER process dropped
		// there. The report names the first two and never the third.
		const QString source = QDir(outDir).filePath(QStringLiteral("zene-master-source.wav"));
		const QString candidate = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		const QString foreign = QDir(outDir).filePath(QStringLiteral("somebody-elses-bounce.wav"));
		// A path the report names that the run cannot own: not inside out_dir.
		const QString outside = QDir(elsewhere.path()).filePath(QStringLiteral("not-yours.wav"));
		QVERIFY(writeBytes(source, QByteArrayLiteral("the run's source render")));
		QVERIFY(writeBytes(candidate, QByteArrayLiteral("the run's candidate")));
		QVERIFY(writeBytes(replaced, QByteArrayLiteral("this run's revision")));
		QVERIFY(writeBytes(foreign, QByteArrayLiteral("written by another process")));
		QVERIFY(writeBytes(outside, QByteArrayLiteral("outside the run's directory")));

		QJsonObject row;
		row.insert(QStringLiteral("name"), QStringLiteral("streaming-14"));
		row.insert(QStringLiteral("file"), candidate);
		QJsonObject outsideRow;
		outsideRow.insert(QStringLiteral("name"), QStringLiteral("not-yours"));
		outsideRow.insert(QStringLiteral("file"), outside);
		QJsonObject report;
		report.insert(QStringLiteral("source_render_file"), source);
		report.insert(QStringLiteral("candidate_count"), 2);
		report.insert(QStringLiteral("render_count"), 1);
		report.insert(QStringLiteral("candidates"), QJsonArray{row, outsideRow});
		const QString reportPath = QDir(scratch.path()).filePath(QStringLiteral("report.json"));
		QVERIFY(writeBytes(reportPath, QJsonDocument(report).toJson(QJsonDocument::Indented)));

		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const quint64 stepBefore = journal->topStepSerial();

		// The run in flight in the shape mastering.run leaves it: the captured
		// before-state, the directory and the path its child writes the report
		// to. The QProcess is the run's own - the completion hands it to the
		// event loop.
		auto* run = new MasteringPendingRun;
		run->outDir = outDir;
		run->reportPath = reportPath;
		run->before = before;
		run->process = new QProcess;
		setMasteringPendingRun(run);
		setMasteringRunState(QStringLiteral("running"));
		completeMasteringRun(run, true, 0);  // takes ownership of run
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

		const QJsonObject lastRun = masteringLastRun();
		QStringList created;
		for (const QJsonValue& path : lastRun.value(QStringLiteral("created")).toArray())
		{
			created.append(path.toString());
		}
		QVERIFY2(!created.contains(foreign),
			qPrintable(QStringLiteral("the run recorded a wav it did not write as one it created "
				"(%1), so undo would delete another process's file (new-p8-77)").arg(foreign)));
		QVERIFY2(!created.contains(outside),
			qPrintable(QStringLiteral("the run claimed a file outside out_dir (%1)").arg(outside)));
		QVERIFY2(created.contains(source), qPrintable(created.join(QStringLiteral(", "))));
		QVERIFY2(created.contains(candidate), qPrintable(created.join(QStringLiteral(", "))));
		QVERIFY2(!created.contains(replaced),
			"a revision the run replaced is restored by undo, never removed");
		QCOMPARE(lastRun.value(QStringLiteral("created_count")).toInt(), 2);
		QVERIFY2(journal->topStepSerial() != stepBefore,
			"the completed run recorded no undo step at all");
		clearActionRestoreFailure();

		// The one honest step.
		journal->undo();

		QVERIFY2(takeActionRestoreFailure().isEmpty(), "taking a run back reported a failure");
		QVERIFY2(!QFileInfo::exists(source), qPrintable(source));
		QVERIFY2(!QFileInfo::exists(candidate), qPrintable(candidate));
		QVERIFY2(QFileInfo::exists(foreign),
			"undo deleted a wav another process wrote into out_dir during the run (new-p8-77)");
		QCOMPARE(readBytes(foreign), QByteArrayLiteral("written by another process"));
		QVERIFY2(QFileInfo::exists(outside), qPrintable(outside));
		QCOMPARE(readBytes(replaced), QByteArrayLiteral("the revision before the run"));

		setMasteringLastRun(QJsonObject());
		setMasteringRunState(QStringLiteral("idle"));
	}

	/*! Cluster 3052: the run's journal step arrives AFTER its record.
	 *
	 *  `mastering.run` answers with an ACK, so the registry records its transaction from
	 *  the reply - with no step, because the render has not written anything yet - and the
	 *  run's own ACTION checkpoint is pushed when the child finishes. The completion used
	 *  to leave the record saying `step: 0`: the newest record still described the command
	 *  that ran WHILE the render was in flight, and the journal's top was this run's step,
	 *  so `control.undo` reported that step as an "unrecorded edit" instead of naming the
	 *  run it belongs to (`unrecordedJournalTop`, ControlCommandsControl.cpp).
	 *
	 *  Deterministic: the record is the ACK's own payload from the product
	 *  (`masteringRunInverse` with `createdKnown=false`), the intervening command pushes
	 *  its own step through the registry, and the completion is driven by the same
	 *  `completeMasteringRun` seam the child's finished() signal drives in production. No
	 *  child process, no clock, no sleep. */
	void aCompletedRunOwnsTheStepItLeaves()
	{
		QTemporaryDir out;
		QTemporaryDir scratch;
		QVERIFY(out.isValid());
		QVERIFY(scratch.isValid());
		const QString outDir = out.path();
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		m_intervening = false;

		// The ACK's record: the payload is the product's own, and it carries no step
		// because the run has not rendered yet.
		const QJsonObject ack = masteringRunInverse(outDir, QStringList(), QMap<QString, QByteArray>(), false);
		ControlRegistry::Transaction record;
		record.command = QStringLiteral("mastering.run");
		record.before = ack.value(QStringLiteral("before")).toObject();
		record.inverse = ack.value(QStringLiteral("inverse")).toObject();
		record.reversible = ack.value(QStringLiteral("reversible")).toBool();
		record.mechanism = ack.value(QStringLiteral("mechanism")).toString();
		record.cls = QStringLiteral("true_inverse");  // the contract row stampContract stamps
		registry->recordTransaction(record);
		QVERIFY(registry->lastTransaction() != nullptr);
		QCOMPARE(registry->lastTransaction()->step, quint64(0));
		QCOMPARE(registry->lastTransaction()->inverse.value(QStringLiteral("applies")).toString(),
			QStringLiteral("journal_later"));

		// Another mutating command while the render is in flight: one step, one record.
		QVERIFY2(runInterveningEdit(registry), "the intervening command did not leave its step");
		const quint64 interveningStep = registry->lastTransaction()->step;
		QVERIFY2(interveningStep != 0, "the intervening command recorded no journal step");

		// The child finishes; the completion records the run's step.
		const QString created = QDir(outDir).filePath(QStringLiteral("01_streaming-14.wav"));
		QVERIFY(writeBytes(created, QByteArrayLiteral("the run's candidate")));
		QVERIFY2(completeOneRun(outDir, scratch.path(), created), "the run did not complete");
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		const quint64 completedStep = journal->topStepSerial();
		QVERIFY2(completedStep != interveningStep, "the completed run left no journal step of its own");

		// The record describes the step it now has, and it is the NEWEST record because
		// its step is the journal's top.
		const ControlRegistry::Transaction* top = registry->lastTransaction();
		QVERIFY2(top != nullptr, "the completion left no record behind");
		QCOMPARE(top->command, QStringLiteral("mastering.run"));
		QCOMPARE(top->step, completedStep);
		QCOMPARE(top->inverse.value(QStringLiteral("applies")).toString(), QStringLiteral("journal"));

		// control.undo resolves that step to the run - not to an unrecorded edit - and
		// the edit made WHILE it rendered is still in place afterwards.
		clearActionRestoreFailure();
		const ControlResult undone = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("mastering.run"));
		QVERIFY2(!undone.result.value(QStringLiteral("unrecorded_edit")).toBool(false),
			qPrintable(QStringLiteral("control.undo called the run's own step an unrecorded edit: %1")
				.arg(QString::fromUtf8(QJsonDocument(undone.result).toJson(QJsonDocument::Compact)))));
		QVERIFY2(!QFileInfo::exists(created), "undo did not take the run's output back");
		QVERIFY2(m_intervening, "the edit made while the run rendered was undone before the run's own step");
		QCOMPARE(journal->topStepSerial(), interveningStep);

		registry->clearTransactions();
		setMasteringLastRun(QJsonObject());
		setMasteringRunState(QStringLiteral("idle"));
	}
};

QTEST_GUILESS_MAIN(MasteringUndoFailureTest)

#include "MasteringUndoFailureTest.moc"
