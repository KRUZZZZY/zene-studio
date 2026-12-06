/*
 * RevisionTimelineGitTimeoutTest.cpp - cluster 5291: one deadline for a `git`
 *                                     child, not one for each of its waits.
 *
 * The defect: runGit() gave `waitForStarted` a full RevisionTimelineBounds::
 * GitTimeoutMs and then gave `waitForFinished` ANOTHER full one, so a child that
 * spent most of the bound before it ran could hold the UI thread for nearly
 * twice the advertised 2500 ms. The contract is one deadline for the whole
 * child; each wait gets only what is left of it.
 *
 * How this is pinned without a clock, a sleep or a race. `timelineGit::
 * setRunHooksForTest` supplies the `git` to run, the monotonic clock the deadline
 * is measured with, and a witness for the budget each wait is handed. The clock
 * is a MODEL: whenever a STARTUP wait is witnessed it advances by the amount the
 * case says the startup spent, which is exactly the reported case ("nearly the
 * full timeout to start"). The waits themselves are real - a real QProcess
 * starts, is written to and is read - but nothing here asserts how long that
 * took; the assertions are about the budgets the code handed out.
 *
 * The stand-in `git` is this executable. `main` dispatches to it when the
 * StandInFlag environment variable is set, which the parent process sets around
 * a call, so the child inherits it - no shell script, no POSIX-only call, and no
 * dependence on the machine having git (the same shape BounceInPlaceTest uses
 * for its stand-in renderer).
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
 * with this program; see COPYING; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QPair>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <cstdio>
#include <cstring>

#include "RevisionTimeline.h"
#include "RevisionTimelineGit.h"

using namespace lmms::control;
using namespace lmms::control::timelineGit;

namespace
{

//! Turns this executable into the stand-in `git`; inherited by the child.
const char* const StandInFlag = "ZENE_5291_STAND_IN_GIT";
//! Set for one case only: the stand-in answers nothing and exits non-zero.
const char* const StandInFailureFlag = "ZENE_5291_STAND_IN_GIT_FAILS";

const char* const ShortSha = "abc1234";
const char* const FullSha = "0123456789abcdef0123456789abcdef01234567";
//! What the stand-in says the commit's copy of the project weighs, and the
//! document it answers `cat-file blob` with.
const qint64 BlobBytes = 123;
const char* const BlobDocument = "<song version=\"1.2.0\">\n</song>\n";

//! argc/argv as the commands runGit issues them.
QStringList argumentsOf(int argc, char** argv)
{
	QStringList args;
	for (int index = 0; index < argc; ++index) { args.append(QString::fromLocal8Bit(argv[index])); }
	return args;
}

//! What the stand-in answers for one command; empty when it knows none.
QByteArray standInAnswer(const QStringList& args)
{
	if (args.contains(QStringLiteral("--batch-check")))
	{
		return QByteArray(FullSha) + ":./tracked.mmp blob " + QByteArray::number(BlobBytes) + '\n';
	}
	if (args.contains(QStringLiteral("log")))
	{
		return QByteArray(ShortSha) + '\x1f' + FullSha + "\x1f" "1700000000" "\x1f" "first cut\n";
	}
	if (args.contains(QStringLiteral("-s"))) { return QByteArray::number(BlobBytes) + '\n'; }
	if (args.contains(QStringLiteral("blob"))) { return QByteArray(BlobDocument); }
	return QByteArray();
}

//! stdout, flushed before the exit - runGit reads the pipe after the child is gone.
int answerOnStdout(const QByteArray& bytes)
{
	if (bytes.isEmpty()) { return 1; }
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
	std::fflush(stdout);
	return 0;
}

//! The stand-in for `git`, the child side of every case below.
int standInGit(int argc, char** argv)
{
	if (qEnvironmentVariableIsSet(StandInFailureFlag))
	{
		std::fputs("stand-in git: asked to fail\n", stderr);
		return 1;
	}
	return answerOnStdout(standInAnswer(argumentsOf(argc, argv)));
}

/*! What the seam is installed with for one case: the deadline's clock and a
 *  witness for the budget each wait is given. A STARTUP wait is modelled as
 *  having spent @a startupCostMs of the budget, so "a child that took nearly the
 *  whole bound to start" is a number the case chooses rather than time it waits
 *  for. */
class BudgetProbe
{
public:
	explicit BudgetProbe(const int startupCostMs) : m_startupCostMs(startupCostMs) {}

	RunHooks hooks()
	{
		RunHooks hooks;
		hooks.program = [] { return QCoreApplication::applicationFilePath(); };
		hooks.nowMs = [this] { return m_nowMs; };
		hooks.onWait = [this](const int budgetMs, const bool startup)
		{
			m_waits.append(qMakePair(budgetMs, startup));
			if (startup) { m_nowMs += m_startupCostMs; }
		};
		return hooks;
	}

	//! The budget each wait was given, in call order.
	QVector<int> budgets() const
	{
		QVector<int> budgets;
		for (const QPair<int, bool>& wait : m_waits) { budgets.append(wait.first); }
		return budgets;
	}

	//! The same list as text, so a failed comparison says what was handed out.
	QString summary() const
	{
		QStringList parts;
		for (const QPair<int, bool>& wait : m_waits)
		{
			parts.append(QStringLiteral("%1 %2").arg(wait.second ? QStringLiteral("start")
					: QStringLiteral("finish")).arg(wait.first));
		}
		return parts.isEmpty() ? QStringLiteral("(no wait was made through the seam)")
			: parts.join(QStringLiteral(", "));
	}

private:
	QVector<QPair<int, bool>> m_waits;
	int m_startupCostMs;
	qint64 m_nowMs = 0;
};

/*! Installs the seam and the flag that makes this executable the stand-in `git`
 *  for one case, and puts the product's own defaults back afterwards, so a
 *  failed assertion cannot leak either into the case that follows. */
class ScopedStandIn
{
public:
	explicit ScopedStandIn(BudgetProbe& probe) : m_hooks(probe.hooks())
	{
		qputenv(StandInFlag, QByteArrayLiteral("1"));
		timelineGit::setRunHooksForTest(m_hooks);
	}
	~ScopedStandIn()
	{
		timelineGit::setRunHooksForTest(RunHooks());
		qunsetenv(StandInFlag);
		qunsetenv(StandInFailureFlag);
	}
	ScopedStandIn(const ScopedStandIn&) = delete;
	ScopedStandIn& operator=(const ScopedStandIn&) = delete;

	//! The next child answers nothing and exits non-zero (the failure path).
	void failTheStandIn() { qputenv(StandInFailureFlag, QByteArrayLiteral("1")); }

private:
	RunHooks m_hooks;
};

} // namespace

class RevisionTimelineGitTimeoutTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;
	QString m_project;

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		m_project = QDir(m_dir.path()).filePath(QStringLiteral("tracked.mmp"));
		QFile file(m_project);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		QCOMPARE(file.write(BlobDocument), qint64(std::strlen(BlobDocument)));
	}

	//! The reported case, normal path: a child that spent most of its bound
	//! starting gets what is LEFT of it to run, and the history it answers is
	//! still listed with its sizes measured. TWO children (`log`, then one
	//! `cat-file --batch-check` for the sizes), each spending one startup.
	void theFinishWaitGetsWhatTheStartupLeft();

	//! Failure path: a `git` that answers nothing and exits non-zero reports no
	//! history, and is bounded by the same two waits - the fix must not turn a
	//! failed command into a longer wait.
	void aFailingChildIsBoundedTheSameWay();

	//! Exhaustion, on the OTHER caller of the same helper: a startup that spent
	//! the whole bound leaves 0, which QProcess reads as "not at all". Never a
	//! fresh full bound - that second bound is the defect.
	void aChildThatSpentTheWholeBoundIsNotGivenASecondOne();

	//! Reconfiguration: with the seam cleared the product runs the machine's own
	//! `git`, so nothing the stand-in answers reaches the report.
	void withoutTheSeamTheMachineGitIsUsed();
};

void RevisionTimelineGitTimeoutTest::theFinishWaitGetsWhatTheStartupLeft()
{
	const int startupMs = 100;
	BudgetProbe probe(startupMs);
	ScopedStandIn standIn(probe);

	QJsonObject report;
	const QVector<RevisionEntry> listed = timelineGit::entries(m_project, &report);

	QCOMPARE(listed.size(), 1);
	QCOMPARE(listed.first().id, QStringLiteral("git:") + QString::fromLatin1(ShortSha));
	QCOMPARE(listed.first().bytes, BlobBytes);
	QCOMPARE(report.value(QStringLiteral("sizes_measured")).toInt(), 1);

	const int full = RevisionTimelineBounds::GitTimeoutMs;
	const QVector<int> expected{full, full - startupMs, full, full - startupMs};
	QVERIFY2(probe.budgets() == expected, qPrintable(probe.summary()));
}

void RevisionTimelineGitTimeoutTest::aFailingChildIsBoundedTheSameWay()
{
	const int startupMs = 200;
	BudgetProbe probe(startupMs);
	ScopedStandIn standIn(probe);
	standIn.failTheStandIn();

	QJsonObject report;
	const QVector<RevisionEntry> listed = timelineGit::entries(m_project, &report);

	QVERIFY(listed.isEmpty());
	QVERIFY(!report.value(QStringLiteral("in_repository")).toBool());
	QVERIFY(!report.value(QStringLiteral("reason")).toString().isEmpty());

	const int full = RevisionTimelineBounds::GitTimeoutMs;
	const QVector<int> expected{full, full - startupMs};
	QVERIFY2(probe.budgets() == expected, qPrintable(probe.summary()));
}

void RevisionTimelineGitTimeoutTest::aChildThatSpentTheWholeBoundIsNotGivenASecondOne()
{
	const int full = RevisionTimelineBounds::GitTimeoutMs;
	BudgetProbe probe(full);
	ScopedStandIn standIn(probe);

	// The size probe and then the blob: `bytesOfCommit` is the other caller of
	// the helper under test, and both of its children must be bounded the same
	// way. What this case asserts is the BUDGETS, not the outcome: a child whose
	// bound is already spent may or may not have exited by the poll.
	QByteArray bytes;
	QString error;
	timelineGit::bytesOfCommit(m_project, QString::fromLatin1(FullSha), &bytes, &error);

	const QVector<int> expected{full, 0, full, 0};
	QVERIFY2(probe.budgets() == expected, qPrintable(probe.summary()));
}

void RevisionTimelineGitTimeoutTest::withoutTheSeamTheMachineGitIsUsed()
{
	QJsonObject report;
	const QVector<RevisionEntry> listed = timelineGit::entries(m_project, &report);

	for (const RevisionEntry& entry : listed)
	{
		QVERIFY2(entry.id != QStringLiteral("git:") + QString::fromLatin1(ShortSha),
			qPrintable(entry.id));
	}
	// The stand-in's own answers are the only source of these two, so neither
	// can be here: the program hook is gone, and the product resolved its own
	// `git` again.
	QVERIFY(!report.contains(QStringLiteral("sizes_measured")));
	QVERIFY(!report.contains(QStringLiteral("sizes_unresolved")));
}

int main(int argc, char** argv)
{
	if (qEnvironmentVariableIsSet(StandInFlag)) { return standInGit(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	RevisionTimelineGitTimeoutTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "RevisionTimelineGitTimeoutTest.moc"
