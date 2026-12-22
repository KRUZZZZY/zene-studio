/*
 * ControlCrashAcknowledgeTest.cpp
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

// The crash reporter's `offered` sentinel, THROUGH THE CONTROL COMMAND.
//
// The reporter writes that sentinel as a FILE (CrashReporter.cpp:
// writeSmallFile opens it for writing), so a path that merely EXISTS at that
// name is not an acknowledgement: a directory occupying it blocks the write
// and the reporter cannot write through it.
//
// crash.acknowledge_report must therefore refuse such a call instead of
// reporting an acknowledgement that never happened - and the refusal must be
// the honest one ("the sentinel is not a file"), not "ALREADY acknowledged"
// for a state that never was.
//
// The command is the seam, so the claim is made through it: the same path a
// client takes, with the engine up (the command is engine-gated) and the
// reporter installed over a temporary working directory.
//
// The ARM PAIR's `directory` argument is measured here too (cluster new-p17-1),
// because this is the crash reporter's control-command binary: engine up, the
// command driven through the registry. (The ENGINE half of the pair -
// install()/uninstall() and a real SIGSEGV - is tests/src/core/
// CrashReporterArmTest.cpp.) `crash.enable` refuses to MOVE the reporter, since
// crash.disable's recorded inverse takes no directory and could never move it
// back - but the remembered directory is absolute and a caller standing in it
// may name it ".": ONE directory, two spellings. A check that only cleaned the
// paths refused that call as a move it is not. The cases below pin the accepted
// call, the move that must STILL be refused (naming a different directory
// relatively), and the no-argument re-arm.

#include "CrashReporter.h"
#include "ControlRegistry.h"
#include "Engine.h"

#include <QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#ifndef Q_OS_WIN
#include <csignal>
#include <cstring>
#include <signal.h>
#include <unistd.h>

namespace
{

/*! Stands the process in \a directory for one case: a relative `directory`
 *  argument is resolved against the process's working directory, which is the
 *  whole point of the regression. The previous directory is put back on the way
 *  out, before the temporary it points into can be removed. */
class InDirectory
{
public:
	explicit InDirectory(const QString& directory)
		: m_previous(QDir::currentPath()), m_moved(QDir::setCurrent(directory))
	{
	}

	~InDirectory() { QDir::setCurrent(m_previous); }

	InDirectory(const InDirectory&) = delete;
	InDirectory& operator=(const InDirectory&) = delete;

	bool moved() const { return m_moved; }

private:
	QString m_previous;
	bool m_moved;
};

} // namespace
#endif

class ControlCrashAcknowledgeTest : public QObject
{
	Q_OBJECT

private slots:
	// The engine is only up for the case that needs it, and it is torn down
	// again right after, so nothing else in this binary inherits an engine.
	void cleanup()
	{
		if (!m_engineStarted) { return; }
#ifndef Q_OS_WIN
		// Restore the default disposition the regression test replaced, so no
		// other case in this binary inherits a stray handler.
		struct sigaction dfl;
		std::memset(&dfl, 0, sizeof(dfl));
		dfl.sa_handler = SIG_DFL;
		sigemptyset(&dfl.sa_mask);
		::sigaction(SIGSEGV, &dfl, nullptr);
#endif
		lmms::crashreporter::uninstall();
		lmms::ControlRegistry::setReady(false);
		lmms::Engine::destroy();
		m_engineStarted = false;
	}

#ifdef Q_OS_WIN
	// The Windows build must degrade honestly, not pretend: the reporter is a
	// documented no-op there, so there is no sentinel and no acknowledgement.
	void windows_build_is_a_documented_noop()
	{
		QVERIFY(!lmms::crashreporter::install("C:/does/not/matter"));
		QVERIFY(!lmms::crashreporter::isInstalled());
		QVERIFY(!lmms::crashreporter::hasPendingReport());
	}
#else
	// -----------------------------------------------------------------------
	// The `offered` marker path holds a DIRECTORY: the reporter cannot write
	// the sentinel there, so the command must refuse - typed, and without
	// touching the report the user still has to attach.
	// -----------------------------------------------------------------------
	void acknowledge_refuses_directory_at_offered_marker()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(lmms::crashreporter::install(dir.path().toStdString()));

		// A report is there to acknowledge, written where the reporter writes
		// its reports.
		const QString reportPath = QString::fromStdString(lmms::crashreporter::pendingReportPath());
		const QFileInfo reportInfo(reportPath);
		QVERIFY(QDir().mkpath(reportInfo.absolutePath()));
		QFile report(reportPath);
		QVERIFY(report.open(QIODevice::WriteOnly));
		QCOMPARE(report.write("pending crash report\n"), qint64(21));
		report.close();
		QVERIFY(QFileInfo(reportPath).isFile());

		// The fault state: a DIRECTORY where the sentinel belongs.
		const QString markerPath = QDir(reportInfo.absolutePath())
			.filePath(QString::fromUtf8(lmms::crashreporter::kOfferedMarkerName));
		QVERIFY(QDir().mkdir(markerPath));
		QVERIFY(QFileInfo(markerPath).isDir());

		const lmms::ControlResult result = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.acknowledge_report"));
		QVERIFY2(!result.ok, qPrintable(result.errorMessage));
		// `busy`, not `refused`: the report was NEVER acknowledged - the
		// sentinel was not written - so this is not the "already offered"
		// no-change case, it is a write that did not happen.
		QCOMPARE(result.errorKind, lmms::ControlErrorKind::Busy);
		// The report is kept - the user still has to attach it - and the
		// directory that blocked the sentinel is left exactly as it was.
		QVERIFY(QFileInfo(reportPath).isFile());
		QVERIFY(QFileInfo(markerPath).isDir());

		// The read side must agree with the write side: the sentinel was never
		// written, so crash.list_reports must not call the report "offered".
		const lmms::ControlResult listed = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.list_reports"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("report_count")).toInt(), 1);
		QCOMPARE(listed.result.value(QStringLiteral("offered")).toBool(), false);
	}

	// -----------------------------------------------------------------------
	// The same fault state, one step further: a SYMLINK to a regular file
	// where the sentinel belongs. The reporter opens that name with
	// O_NOFOLLOW, so it never writes THROUGH a symlink - the sentinel was
	// never written, and the command must not call the report acknowledged.
	// -----------------------------------------------------------------------
	void acknowledge_refuses_symlink_at_offered_marker()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(lmms::crashreporter::install(dir.path().toStdString()));

		// A report is there to acknowledge.
		const QString reportPath = QString::fromStdString(lmms::crashreporter::pendingReportPath());
		const QFileInfo reportInfo(reportPath);
		QVERIFY(QDir().mkpath(reportInfo.absolutePath()));
		QFile report(reportPath);
		QVERIFY(report.open(QIODevice::WriteOnly));
		QCOMPARE(report.write("pending crash report\n"), qint64(21));
		report.close();
		QVERIFY(QFileInfo(reportPath).isFile());

		// The fault state: a SYMLINK to a regular file where the sentinel
		// belongs. The target holds its own bytes, so a write through the
		// link would be visible in it.
		const QString markerPath = QDir(reportInfo.absolutePath())
			.filePath(QString::fromUtf8(lmms::crashreporter::kOfferedMarkerName));
		const QString targetPath = QDir(reportInfo.absolutePath())
			.filePath(QStringLiteral("sentinel-target.txt"));
		QFile target(targetPath);
		QVERIFY(target.open(QIODevice::WriteOnly));
		QCOMPARE(target.write("target bytes\n"), qint64(13));
		target.close();
		QVERIFY2(::symlink(targetPath.toLocal8Bit().constData(),
			markerPath.toLocal8Bit().constData()) == 0, "could not plant the symlink");
		QVERIFY(QFileInfo(markerPath).isSymbolicLink());

		const lmms::ControlResult result = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.acknowledge_report"));
		QVERIFY2(!result.ok, qPrintable(result.errorMessage));
		// `busy`, NOT `refused`: the sentinel was never written, so this is not
		// the "already offered" no-change case - the report was never
		// acknowledged and the command must not say it was.
		QCOMPARE(result.errorKind, lmms::ControlErrorKind::Busy);
		// The link target is untouched: the reporter does not write through a
		// symlink, and neither does this command.
		QFile targetRead(targetPath);
		QVERIFY(targetRead.open(QIODevice::ReadOnly));
		QCOMPARE(targetRead.readAll(), QByteArray("target bytes\n"));
		targetRead.close();
		// The report is kept - the user still has to attach it.
		QVERIFY(QFileInfo(reportPath).isFile());

		// The read side must agree with the write side: a symlink was never a
		// written marker.
		const lmms::ControlResult listed = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.list_reports"));
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("report_count")).toInt(), 1);
		QCOMPARE(listed.result.value(QStringLiteral("offered")).toBool(), false);
	}

	// -----------------------------------------------------------------------
	// THE REGRESSION (cluster new-p17-1): after a disarm, naming the remembered
	// directory "." while the process stands in it must ARM the reporter, not
	// refuse the move. What is remembered afterwards is the ABSOLUTE directory,
	// so the recorded inverse does not depend on where a later call stands.
	// -----------------------------------------------------------------------
	void enable_accepts_relative_directory_naming_the_remembered_root()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const QString root = QDir::cleanPath(dir.path());
		QVERIFY2(lmms::crashreporter::install(dir.path().toStdString()),
			"the reporter must arm over the temporary working directory");
		// The state crash.disable leaves: disarmed, the directory remembered.
		QVERIFY2(lmms::crashreporter::uninstall(), "the arm before the call must have taken");

		{
			InDirectory here(root);
			QVERIFY2(here.moved(), "could not stand in the remembered report directory");
			const lmms::ControlResult result = lmms::ControlRegistry::instance()->invoke(
				QStringLiteral("crash.enable"),
				QJsonObject{{QStringLiteral("directory"), QStringLiteral(".")}});
			QVERIFY2(result.ok, qPrintable(result.errorMessage));
			QVERIFY2(lmms::crashreporter::handlersArmed(),
				"the command reported success, so the kernel's dispositions must name the handler");
			QCOMPARE(QString::fromStdString(lmms::crashreporter::reportDirectory()), root);
			QCOMPARE(result.result.value(QStringLiteral("report_directory")).toString(),
				root + QStringLiteral("/%1").arg(QString::fromUtf8(lmms::crashreporter::kReportDirName)));
		}
	}

	// -----------------------------------------------------------------------
	// The negative control: a RELATIVE directory that names a different
	// directory is still a move, and a move is still refused. Without this the
	// fix could pass by accepting any directory at all.
	// -----------------------------------------------------------------------
	void enable_still_refuses_a_different_relative_directory()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const QString root = QDir::cleanPath(dir.path());
		QVERIFY2(QDir().mkpath(root + QStringLiteral("/second-report-dir")),
			"could not create the second report directory");
		QVERIFY(lmms::crashreporter::install(dir.path().toStdString()));
		QVERIFY(lmms::crashreporter::uninstall());

		{
			InDirectory here(root);
			QVERIFY2(here.moved(), "could not stand in the remembered report directory");
			const lmms::ControlResult result = lmms::ControlRegistry::instance()->invoke(
				QStringLiteral("crash.enable"),
				QJsonObject{{QStringLiteral("directory"), QStringLiteral("second-report-dir")}});
			// A typed refusal is a failed result, so this one comparison covers
			// both "it failed" and "it failed for the move".
			QCOMPARE(result.errorKind, lmms::ControlErrorKind::Refused);
			QVERIFY2(result.errorMessage.contains(QStringLiteral("cannot move it"))
					&& result.errorMessage.contains(root),
				qPrintable(result.errorMessage));
			QVERIFY2(!lmms::crashreporter::handlersArmed(),
				"a refused arm must not arm the reporter");
			QVERIFY2(!lmms::crashreporter::isInstalled(),
				"a refused arm must not install the reporter");
			QCOMPARE(QString::fromStdString(lmms::crashreporter::reportDirectory()), root);
		}
	}

	// -----------------------------------------------------------------------
	// THE REGRESSION (cluster new-p10-31-port): crash.disable must trust the
	// KERNEL when the install flag and the kernel disagree. The file's own
	// doctrine is "THE HONEST PREDICATE IS THE KERNEL'S, NOT A FLAG" - the
	// result reports `armed` from handlersArmed() and `installed` from the
	// flag, with `agree` naming a disagreement. But handleDisable() gated on
	// the FLAG alone (`if (!crashreporter::isInstalled())`): with the flag set
	// and every handler already replaced (kernel disarmed), a disable still
	// ran uninstall(), cleared the flag, recorded an enable-inverse and
	// reported a successful disarm of a reporter that was never armed - and
	// the recorded inverse re-arms a reporter the pre-state said was disarmed.
	// Disagreement is discoverable: a test can install a dummy handler over
	// SIGSEGV (the mechanism the flag/kernel split exists to detect: some
	// other code replaced our handler).
	//
	// The fix: the refusal gates on the kernel (`!handlersArmed()`), the same
	// predicate crash.enable uses for "already armed", and names both facts.
	// And the sibling writers (acknowledge/discard) get the same gate, so no
	// crash verb believes the flag where the kernel says disarmed.
	// -----------------------------------------------------------------------
	void disable_refuses_when_kernel_says_disarmed_despite_flag()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(lmms::crashreporter::install(dir.path().toStdString()));
		QVERIFY(lmms::crashreporter::handlersArmed());
		QVERIFY(lmms::crashreporter::isInstalled());

		// Someone replaced our handler: the flag still says installed, the
		// kernel says disarmed (handlersArmed() reads sigaction()).
		auto dummyHandler = [](int) {};
		struct sigaction dummy;
		std::memset(&dummy, 0, sizeof(dummy));
		dummy.sa_handler = dummyHandler;
		sigemptyset(&dummy.sa_mask);
		QVERIFY2(::sigaction(SIGSEGV, &dummy, nullptr) == 0,
			"could not replace the crash handler with a dummy");
		struct sigaction current;
		QVERIFY(::sigaction(SIGSEGV, nullptr, &current) == 0);
		QVERIFY2(current.sa_handler == dummyHandler,
			"the kernel disposition must be the dummy handler");
		QVERIFY2(!lmms::crashreporter::handlersArmed(),
			"the kernel must read disarmed once our handler is replaced");
		QVERIFY2(lmms::crashreporter::isInstalled(),
			"the flag must still say installed: this is the disagreement state");

		// crash.disable must REFUSE (the kernel is the predicate), not report
		// a successful disarm that also records a re-arm inverse.
		const lmms::ControlResult result = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.disable"));
		QVERIFY2(!result.ok, qPrintable(result.errorMessage));
		QCOMPARE(result.errorKind, lmms::ControlErrorKind::Refused);
		QVERIFY2(result.errorMessage.contains(QStringLiteral("not armed")),
			qPrintable(result.errorMessage));
		QVERIFY2(!result.result.contains(QStringLiteral("__transaction")),
			"a refused disable must record no inverse");

		// The sibling writers refuse on the same disagreement, not on the flag.
		const lmms::ControlResult ack = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.acknowledge_report"));
		QVERIFY2(!ack.ok, qPrintable(ack.errorMessage));
		QCOMPARE(ack.errorKind, lmms::ControlErrorKind::Refused);
		const lmms::ControlResult discard = lmms::ControlRegistry::instance()->invoke(
			QStringLiteral("crash.discard_report"));
		QVERIFY2(!discard.ok, qPrintable(discard.errorMessage));
		QCOMPARE(discard.errorKind, lmms::ControlErrorKind::Refused);

		// The refusal changed nothing: the flag still says installed and the
		// kernel still names the dummy (uninstall() was never called).
		QVERIFY2(lmms::crashreporter::isInstalled(),
			"a refused disable must not clear the installed flag");
		struct sigaction after;
		QVERIFY(::sigaction(SIGSEGV, nullptr, &after) == 0);
		QVERIFY2(after.sa_handler == dummyHandler,
			"a refused disable must not touch the dispositions");
	}

	// -----------------------------------------------------------------------
	// The normal path, beside the one that was broken: with no arguments the
	// command still arms the directory the reporter remembers.
	// -----------------------------------------------------------------------
	void enable_without_arguments_arms_the_remembered_directory()
	{
		lmms::Engine::init(true);
		m_engineStarted = true;
		lmms::ControlRegistry::setReady(true);

		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(lmms::crashreporter::install(dir.path().toStdString()));
		QVERIFY(lmms::crashreporter::uninstall());

		const lmms::ControlResult result =
			lmms::ControlRegistry::instance()->invoke(QStringLiteral("crash.enable"));
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		QVERIFY2(lmms::crashreporter::handlersArmed(),
			"the command reported success, so the kernel's dispositions must name the handler");
		QCOMPARE(QString::fromStdString(lmms::crashreporter::reportDirectory()),
			QDir::cleanPath(dir.path()));
	}
#endif // Q_OS_WIN

private:
	bool m_engineStarted = false;
};

QTEST_GUILESS_MAIN(ControlCrashAcknowledgeTest)
#include "ControlCrashAcknowledgeTest.moc"
