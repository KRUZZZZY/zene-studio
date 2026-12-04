/*
 * RoutingGraphLiveReferenceGuardTest.cpp - a missing reference render must FAIL
 * the equivalence test, not pass it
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

//! BUG 13 regression (cluster new-p17-154).
//!
//! RoutingGraphLiveTest's equivalence claim is a byte comparison of the render
//! against the committed asset tests/reference/routing-graph-live-render.raw.
//! That test used to treat an absent reference as "bootstrap capture mode": it
//! printed a warning and RETURNED from the slot before the comparison, so the
//! run passed without checking anything - a reference left out of the tree, or
//! a wrong path in the build configuration, turned the proof into a no-op.
//!
//! This guard runs that binary as a child twice, through the path seam the live
//! test now exposes (LMMS_ROUTING_GRAPH_REFERENCE_FILE):
//!
//!   * pointed at the committed asset, the run must PASS - the control, so a
//!     "fix" that simply broke the comparison could not satisfy the guard;
//!   * pointed at a file that does not exist, the run must FAIL and name the
//!     path it could not read.
//!
//! The child is waited for, never polled, and the missing path lives in a
//! QTemporaryDir this test owns, so the result does not depend on timing or on
//! any file outside the build.

#include <QtTest>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QString>
#include <QTemporaryDir>

#ifndef ROUTING_GRAPH_LIVE_REFERENCE_FILE
#define ROUTING_GRAPH_LIVE_REFERENCE_FILE "tests/reference/routing-graph-live-render.raw"
#endif

#ifndef ROUTING_GRAPH_LIVE_TEST_BINARY
#ifdef Q_OS_WIN
#define ROUTING_GRAPH_LIVE_TEST_BINARY "RoutingGraphLiveTest.exe"
#else
#define ROUTING_GRAPH_LIVE_TEST_BINARY "RoutingGraphLiveTest"
#endif
#endif

namespace
{

//! The slot under guard: the one that renders and compares against the asset.
constexpr char kSubjectSlot[] = "rendersLikeTheCommittedReference";
//! Read by RoutingGraphLiveTest for the reference render it compares against.
constexpr char kReferenceVariable[] = "LMMS_ROUTING_GRAPH_REFERENCE_FILE";
//! The line the guarded slot prints only when it reached the comparison and
//! agreed with it.
constexpr char kPassLine[] = "PASS   : RoutingGraphLiveTest::rendersLikeTheCommittedReference()";

struct ChildRun
{
	bool normalExit = false;
	int exitCode = -1;
	QString output;
};

//! The sibling test binary: the absolute path the build compiled in, or (when
//! the file is built without that definition) its name next to this executable.
QString subjectBinary()
{
	const QString configured = QString::fromUtf8(ROUTING_GRAPH_LIVE_TEST_BINARY);
	if (!QFileInfo{configured}.isRelative()) { return configured; }
	return QCoreApplication::applicationDirPath() + QLatin1Char('/') + configured;
}

//! One run of the guarded slot with @a referencePath as its reference render.
//! Returns what the child printed so a failing assertion shows its own words.
ChildRun runSubject(const QString& referencePath)
{
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.insert(QString::fromLatin1(kReferenceVariable), referencePath);
	environment.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));

	QProcess child;
	child.setProcessEnvironment(environment);
	child.setProcessChannelMode(QProcess::MergedChannels);
	child.start(subjectBinary(), {QString::fromLatin1(kSubjectSlot)});

	ChildRun run;
	if (!child.waitForStarted())
	{
		run.output = QStringLiteral("could not start %1: %2").arg(subjectBinary(), child.errorString());
		return run;
	}
	if (!child.waitForFinished(180000))
	{
		child.kill();
		child.waitForFinished();
		run.output = QStringLiteral("%1 did not finish: %2").arg(subjectBinary(), child.errorString());
		return run;
	}
	run.normalExit = child.exitStatus() == QProcess::NormalExit;
	run.exitCode = child.exitCode();
	run.output = QString::fromLocal8Bit(child.readAll());
	return run;
}

} // namespace

class RoutingGraphLiveReferenceGuardTest : public QObject
{
	Q_OBJECT

private slots:
	//! Control: with the committed reference in place the equivalence test still
	//! passes and still reaches the comparison.
	void theCommittedReferenceIsCompared()
	{
		const QString reference = QString::fromUtf8(ROUTING_GRAPH_LIVE_REFERENCE_FILE);
		QVERIFY2(QFile::exists(reference), qPrintable(reference));

		const ChildRun run = runSubject(reference);
		QVERIFY2(run.normalExit, qPrintable(run.output));
		QVERIFY2(run.output.contains(QString::fromLatin1(kPassLine)), qPrintable(run.output));
		QVERIFY2(run.exitCode == 0, qPrintable(run.output));
	}

	//! BUG 13: the reference is absent, so there is nothing to compare against
	//! and the run must fail. Before the fix it warned and passed.
	void missingReferenceFailsTheRun()
	{
		QTemporaryDir empty;
		QVERIFY2(empty.isValid(), "no temporary directory to hold the absent reference");
		const QString missing = empty.filePath(QStringLiteral("routing-graph-live-render.raw"));
		QVERIFY2(!QFile::exists(missing), qPrintable(missing));

		const ChildRun run = runSubject(missing);
		QVERIFY2(run.normalExit, qPrintable(run.output));
		QVERIFY2(!run.output.contains(QString::fromLatin1(kPassLine)),
			qPrintable(QStringLiteral("the equivalence slot passed with no reference at %1, so it "
				"compared nothing: %2").arg(missing, run.output)));
		QVERIFY2(run.exitCode != 0,
			qPrintable(QStringLiteral("the equivalence run exited 0 with no reference at %1: %2")
				.arg(missing, run.output)));
		QVERIFY2(run.output.contains(missing), qPrintable(run.output));
	}
};

QTEST_GUILESS_MAIN(RoutingGraphLiveReferenceGuardTest)
#include "RoutingGraphLiveReferenceGuardTest.moc"
