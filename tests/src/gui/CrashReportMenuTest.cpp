/*
 * CrashReportMenuTest.cpp - Help > Crash Reports arms, shows, keeps and deletes the report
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

/*! The submenu drives the reporter end to end over a throwaway directory: armed through the
 *  socket, a report file written where a crash would write it, then from the menu - the line
 *  names the report as not yet offered, Stop Offering acknowledges it (the file stays), Delete
 *  asks first (a No keeps it) and then discards it, Show Report Folder opens the report
 *  directory (and says so when the system cannot open it), and Report Crashes disarms. Show
 *  Reports... opens the list itself: every report the reporter holds with its size and
 *  last-written time, or a line saying there is none.
 *  POSIX only: on Windows the module is a documented no-op and every writer refuses
 *  (include/CrashReporter.h). */

#include <QtTest>

#include <QApplication>
#include <QAction>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QTableWidget>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "CrashReportMenu.h"
#include "Engine.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! An INJECTED last-written time (2021-03-03T21:06:07Z), never the clock: a list that shows "now"
//! instead of the report's own time cannot pass the row check below.
constexpr qint64 kReportWrittenAt = 1614805567;

QJsonObject reports()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("crash.list_reports"), QJsonObject{}).result;
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

QString line(QMenu* menu) { return menu->actions().at(1)->text(); }

//! The submenu entry that lets a user READ the reports; nullptr when the submenu offers no list.
QAction* reportListEntry(QMenu* menu) { return item(menu, QStringLiteral("Show Reports...")); }

//! Opens the list the way a user does - the Help menu's own entry - and returns the dialog.
QDialog* openReportList(QWidget* host)
{
	QMenu* help = new QMenu(host);
	QAction* entry = reportListEntry(addCrashReportMenu(help));
	if (entry == nullptr) { return nullptr; }
	entry->trigger();
	return host->findChild<QDialog*>(QStringLiteral("crashReportList"));
}

QTableWidget* reportTable(QDialog* dialog)
{
	return dialog != nullptr ? dialog->findChild<QTableWidget*>(QStringLiteral("crashReportListTable")) : nullptr;
}

QLabel* reportEmptyLine(QDialog* dialog)
{
	return dialog != nullptr ? dialog->findChild<QLabel*>(QStringLiteral("crashReportListEmpty")) : nullptr;
}

//! One row names the report, its size and when it was written - all three from the reply.
void checkReportRow(QTableWidget* table, int row, const QJsonObject& report)
{
	QVERIFY2(table->item(row, 0) && table->item(row, 1) && table->item(row, 2),
		qPrintable(QStringLiteral("row %1 is incomplete").arg(row)));
	const QString path = report.value(QStringLiteral("path")).toString();
	QCOMPARE(table->item(row, 0)->text(), QFileInfo(path).fileName());
	QCOMPARE(table->item(row, 0)->toolTip(), path);
	QCOMPARE(table->item(row, 1)->text(),
		QLocale().formattedDataSize(static_cast<qint64>(report.value(QStringLiteral("bytes")).toDouble())));
	QCOMPARE(table->item(row, 2)->text(), QLocale().toString(
		QDateTime::fromSecsSinceEpoch(static_cast<qint64>(report.value(QStringLiteral("modified_unix")).toDouble())),
		QLocale::ShortFormat));
}

//! Writes a report where the reporter would write one, at the injected time above.
void writeReportFile(const QString& reportPath)
{
	QVERIFY(QDir().mkpath(QFileInfo(reportPath).path()));
	QFile report(reportPath);
	QVERIFY(report.open(QIODevice::WriteOnly));
	QVERIFY(report.write("zene crash report (test)\n") > 0);
	// The write reaches the file FIRST: a flush after setFileTime() re-stamps the mtime to now.
	QVERIFY(report.flush());
	QVERIFY(report.setFileTime(QDateTime::fromSecsSinceEpoch(kReportWrittenAt), QFileDevice::FileModificationTime));
	QCOMPARE(QFileInfo(reportPath).lastModified().toSecsSinceEpoch(), kReportWrittenAt);
}

/*! Re-opens the submenu the way a user does while crash.list_reports cannot answer: the registry is
 *  not ready, which is the typed 'busy' refusal the command gives until startup has finished
 *  (ControlRegistry::dispatch, src/core/ControlRegistry.cpp:261-268) and the state the Help menu is
 *  in while it is built (src/core/main.cpp calls setReady(true) after MainWindow). Returns the
 *  failure the refresh saw, so the line can be compared against its own message; the registry is
 *  ready again on return either way. */
ControlResult refreshWhileTheReadFails(QMenu* crash)
{
	ControlRegistry::setReady(false);
	const ControlResult failed = ControlRegistry::instance()->invoke(QStringLiteral("crash.list_reports"),
		QJsonObject{});
	QMetaObject::invokeMethod(crash, "aboutToShow");
	ControlRegistry::setReady(true);
	return failed;
}

/*! A PNG of @a widget in the directory ZENE_UITEST_SHOTS names, and a no-op when it names none.
 *  The GUI evidence for this fix: the images show the submenu the user opens and the list it
 *  leads to, rendered from the very widgets the assertions above are about. The verdicts stay the
 *  assertions' - a missing image only fails a run that asked for images.
 */
void saveShot(QWidget* widget, const QString& name)
{
	const QString directory = qEnvironmentVariable("ZENE_UITEST_SHOTS");
	if (directory.isEmpty()) { return; }
	QVERIFY(QDir().mkpath(directory));
	const QPixmap shot = widget->grab();
	QVERIFY2(!shot.isNull(), qPrintable(name));
	QVERIFY2(shot.save(QDir(directory).filePath(name)), qPrintable(name));
}

/*! The product's own window.screenshot of the failure notice while it is shown (window=active), gated
 *  on the same ZENE_UITEST_SHOTS directory and named to match its grab() twin. The offscreen platform
 *  keeps no active-window bookkeeping of its own, so a refusal here changes nothing: the grab() twin
 *  stands and the assertions are the verdicts.
 */
void captureWindowScreenshot(QWidget* notice)
{
	const QString directory = qEnvironmentVariable("ZENE_UITEST_SHOTS");
	if (directory.isEmpty()) { return; }
	QVERIFY(QDir().mkpath(directory));
	const QString path = QDir(directory).filePath(QStringLiteral("6-crash-report-folder-failure-window-screenshot.png"));
	QCoreApplication::processEvents();
	if (qApp != nullptr && qApp->activeWindow() == notice)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok) { return; }
	}
	const QPixmap shot = notice->grab();
	QVERIFY2(!shot.isNull(), qPrintable(path));
	QVERIFY2(shot.save(path), qPrintable(path));
}

} // namespace

class CrashReportMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("crash.disable"), QJsonObject{});
		setCrashReportDeleteConfirm({});
		setCrashReportFolderOpener({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theLineNamesTheState()
	{
		QCOMPARE(crashReportStatusText({{QStringLiteral("armed"), false}, {QStringLiteral("report_count"), 0}}),
			QStringLiteral("Not armed, no report"));
		QCOMPARE(crashReportStatusText({{QStringLiteral("armed"), true}, {QStringLiteral("report_count"), 1},
			{QStringLiteral("pending"), true}}), QStringLiteral("Armed, one report not yet offered"));
		QCOMPARE(crashReportStatusText({{QStringLiteral("armed"), true}, {QStringLiteral("report_count"), 1},
			{QStringLiteral("pending"), false}}), QStringLiteral("Armed, one report (already offered)"));
		QCOMPARE(crashReportStatusText({{QStringLiteral("armed"), true}, {QStringLiteral("report_count"), 2},
			{QStringLiteral("pending"), true}}), QStringLiteral("Armed, 2 reports not yet offered"));
		QCOMPARE(crashReportStatusText({{QStringLiteral("armed"), true}, {QStringLiteral("report_count"), 2},
			{QStringLiteral("pending"), false}}), QStringLiteral("Armed, 2 reports (already offered)"));
	}

	void theReportIsKeptOrDeletedFromTheMenu()
	{
#ifdef _WIN32
		QSKIP("the crash reporter is a documented no-op on Windows (include/CrashReporter.h)");
#endif
		QVERIFY(m_reports.isValid());
		const ControlResult armed = ControlRegistry::instance()->invoke(QStringLiteral("crash.enable"),
			{{QStringLiteral("directory"), m_reports.path()}});
		QVERIFY2(armed.ok, qPrintable(armed.errorMessage));
		const QString reportPath = reports().value(QStringLiteral("report_path")).toString();
		QVERIFY(!reportPath.isEmpty());
		QVERIFY(QDir().mkpath(QFileInfo(reportPath).path()));
		{
			QFile report(reportPath);
			QVERIFY(report.open(QIODevice::WriteOnly));
			report.write("zene crash report (test)\n");
		}

		QMenu parent;
		QMenu* crash = addCrashReportMenu(&parent);
		QAction* arm = item(crash, QStringLiteral("Report Crashes"));
		QAction* acknowledge = item(crash, QStringLiteral("Stop Offering the Report"));
		QAction* discard = item(crash, QStringLiteral("Delete the Report..."));
		QAction* folder = item(crash, QStringLiteral("Show Report Folder"));
		QVERIFY(arm && acknowledge && discard && folder);
		QVERIFY(arm->isChecked());
		QCOMPARE(line(crash), QStringLiteral("Armed, one report not yet offered"));
		QVERIFY(acknowledge->isEnabled());

		acknowledge->trigger();
		QVERIFY(!reports().value(QStringLiteral("pending")).toBool());
		QVERIFY(QFileInfo::exists(reportPath));
		QCOMPARE(line(crash), QStringLiteral("Armed, one report (already offered)"));
		QVERIFY(!acknowledge->isEnabled());

		QString asked;
		setCrashReportDeleteConfirm([&asked](const QString& path) { asked = path; return false; });
		discard->trigger();
		QCOMPARE(asked, reportPath);
		QVERIFY(QFileInfo::exists(reportPath));
		setCrashReportDeleteConfirm([](const QString&) { return true; });
		discard->trigger();
		QVERIFY(!QFileInfo::exists(reportPath));
		QCOMPARE(line(crash), QStringLiteral("Armed, no report"));
		QVERIFY(!discard->isEnabled());

		QString opened;
		setCrashReportFolderOpener([&opened](const QString& dir) { opened = dir; return true; });
		folder->trigger();
		QCOMPARE(opened, reports().value(QStringLiteral("report_directory")).toString());
		QVERIFY(!opened.isEmpty());

		arm->trigger();
		QVERIFY(!reports().value(QStringLiteral("armed")).toBool());
		QVERIFY(!arm->isChecked());
		QCOMPARE(line(crash), QStringLiteral("Not armed, no report"));
	}

	//! The finding: the submenu showed a status line and offered no way to READ the reports.
	void theSubmenuOpensTheReportList()
	{
		QWidget host;
		QMenu* help = new QMenu(&host);
		QMenu* crash = addCrashReportMenu(help);
		QAction* entry = reportListEntry(crash);
		QVERIFY2(entry != nullptr, "Help > Crash Reports has no entry that opens the report list");
		QVERIFY(entry->isEnabled());
		// Declaring the read keeps the item a registry action (A15).
		QCOMPARE(entry->data().toString(), QStringLiteral("crash.list_reports"));
		// The submenu as the user sees it, with the entry that opens the list on it.
		crash->popup(QPoint(0, 0));
		saveShot(crash, QStringLiteral("1-crash-reports-submenu.png"));
		crash->hide();
		entry->trigger();
		QDialog* dialog = host.findChild<QDialog*>(QStringLiteral("crashReportList"));
		QVERIFY2(dialog != nullptr, "the entry did not open a report-list dialog");
		QVERIFY(dialog->windowTitle().contains(QStringLiteral("Crash Report")));
		QVERIFY(reportTable(dialog) != nullptr);
		QVERIFY(reportEmptyLine(dialog) != nullptr);
		dialog->close();
	}

	//! "read the list (may be empty)": the dialog shows the reports the reporter holds, or says none.
	void theReportListShowsTheReportItHolds()
	{
		const QString reportPath = reports().value(QStringLiteral("report_path")).toString();
		// A build with no reporter (Windows is a documented no-op, include/CrashReporter.h) names no
		// path, so the list can only ever be empty there - which is the first half of the contract.
		if (!reportPath.isEmpty()) { QFile::remove(reportPath); }
		{
			QWidget host;
			QDialog* dialog = openReportList(&host);
			QVERIFY(dialog != nullptr);
			QTableWidget* table = reportTable(dialog);
			QLabel* empty = reportEmptyLine(dialog);
			QVERIFY(table != nullptr && empty != nullptr);
			QCOMPARE(table->rowCount(), 0);
			QVERIFY(!table->isVisibleTo(dialog));
			QVERIFY2(empty->isVisibleTo(dialog), "an empty list shows no line saying there is no report");
			QVERIFY2(empty->text().contains(QStringLiteral("No crash report")), qPrintable(empty->text()));
			saveShot(dialog, QStringLiteral("2-crash-report-list-empty.png"));
			dialog->close();
		}
		if (reportPath.isEmpty()) { return; }
		writeReportFile(reportPath);
		{
			QWidget host;
			QDialog* dialog = openReportList(&host);
			QVERIFY(dialog != nullptr);
			QTableWidget* table = reportTable(dialog);
			QLabel* empty = reportEmptyLine(dialog);
			QVERIFY(table != nullptr && empty != nullptr);
			const QJsonArray listed = reports().value(QStringLiteral("reports")).toArray();
			QCOMPARE(listed.size(), 1);
			QCOMPARE(table->rowCount(), 1);
			QVERIFY(table->isVisibleTo(dialog));
			QVERIFY(!empty->isVisibleTo(dialog));
			checkReportRow(table, 0, listed.at(0).toObject());
			// The report's own last-written time, not the clock.
			QCOMPARE(table->item(0, 2)->text(),
				QLocale().toString(QDateTime::fromSecsSinceEpoch(kReportWrittenAt), QLocale::ShortFormat));
			saveShot(dialog, QStringLiteral("3-crash-report-list-one-report.png"));
			dialog->close();
		}
		QFile::remove(reportPath);
	}

	/*! The finding: showState took Report Crashes from an EMPTY result whenever crash.list_reports
	 *  failed, so an armed reporter was shown unchecked, and the next time the submenu opened the
	 *  line said "Not armed". A failed read has no answer: the item keeps the last one and the line
	 *  names the failure. */
	void aFailedRefreshKeepsTheArmedState()
	{
		QVERIFY(m_reports.isValid());
		const ControlResult armed = ControlRegistry::instance()->invoke(QStringLiteral("crash.enable"),
			{{QStringLiteral("directory"), m_reports.path()}});
		QMenu parent;
		QMenu* crash = addCrashReportMenu(&parent);
		QAction* arm = item(crash, QStringLiteral("Report Crashes"));
		QVERIFY(arm != nullptr);
		// On a build with no reporter to arm (Windows is a documented no-op, include/CrashReporter.h)
		// the read below still fails; there is simply no armed state to lose there.
		QVERIFY2(!armed.ok || arm->isChecked(), "the reporter is armed but Report Crashes is not ticked");
		const bool wasArmed = arm->isChecked();
		const QString goodLine = line(crash);
		const ControlResult failed = refreshWhileTheReadFails(crash);
		QVERIFY2(!failed.ok, qPrintable(failed.errorMessage));
		QVERIFY2(arm->isChecked() == wasArmed,
			"a failed crash.list_reports changed Report Crashes: the last good read was lost");
		QVERIFY2(line(crash) == failed.errorMessage, qPrintable(line(crash)));
		QVERIFY(line(crash) != goodLine);
		// The submenu as a user reopens it after a failed refresh: ticked, disabled, and saying why.
		ControlRegistry::setReady(false);
		crash->popup(QPoint(0, 0));
		saveShot(crash, QStringLiteral("4-crash-reports-armed-after-failed-refresh.png"));
		crash->hide();
		ControlRegistry::setReady(true);
		QVERIFY(arm->isChecked() == wasArmed);
	}

	/*! The finding: Show Report Folder discarded the opener's answer, so a system with no program
	 *  that opens a folder answered the click with nothing at all. The failure is what the user
	 *  reads - a notice naming the directory - and a folder that opens leaves no notice behind.
	 *  The opener is INJECTED (`setCrashReportFolderOpener`): whether this machine happens to have
	 *  a folder handler is not the subject, the menu's answer to "it did not open" is.
	 */
	void theFolderFailureIsShown()
	{
		const QString directory = directoryForTheFolderItem();
		// A build with no reporter (Windows is a documented no-op, include/CrashReporter.h) names no
		// directory: the item is disabled there and there is no open that could fail.
		if (directory.isEmpty()) { return; }
		QWidget host;
		QMenu* help = new QMenu(&host);
		QAction* folder = item(addCrashReportMenu(help), QStringLiteral("Show Report Folder"));
		QVERIFY(folder != nullptr);
		QVERIFY2(folder->isEnabled(), "Show Report Folder is disabled although the reply names a directory");

		QString attempted;
		setCrashReportFolderOpener([&attempted](const QString& dir) { attempted = dir; return false; });
		folder->trigger();
		QCOMPARE(attempted, directory);
		const QList<QMessageBox*> notices = host.findChildren<QMessageBox*>(QStringLiteral("crashReportFolderFailure"));
		QVERIFY2(notices.size() == 1, "a folder that did not open was reported by nothing at all");
		QVERIFY2(notices.at(0)->text().contains(directory), qPrintable(notices.at(0)->text()));
		QVERIFY2(notices.at(0)->text().startsWith(QStringLiteral("Could not open")),
			qPrintable(notices.at(0)->text()));
		saveShot(notices.at(0), QStringLiteral("5-crash-report-folder-failure.png"));
		captureWindowScreenshot(notices.at(0));
		notices.at(0)->hide();

		// A folder that DID open says nothing, and adds no second notice.
		setCrashReportFolderOpener([&attempted](const QString& dir) { attempted = dir; return true; });
		folder->trigger();
		QCOMPARE(attempted, directory);
		QVERIFY2(host.findChildren<QMessageBox*>(QStringLiteral("crashReportFolderFailure")).size() == 1,
			"a folder that opened was reported as a failure");
		setCrashReportFolderOpener({});
	}

private:
	//! The directory Show Report Folder opens, arming the reporter when this build has none yet:
	//! the item reads crash.list_reports, which names no directory until the reporter was installed.
	QString directoryForTheFolderItem()
	{
		QString directory = reports().value(QStringLiteral("report_directory")).toString();
		if (!directory.isEmpty()) { return directory; }
		ControlRegistry::instance()->invoke(QStringLiteral("crash.enable"),
			{{QStringLiteral("directory"), m_reports.path()}});
		return reports().value(QStringLiteral("report_directory")).toString();
	}

	QTemporaryDir m_home;
	QTemporaryDir m_reports;
};

QTEST_MAIN(CrashReportMenuTest)
#include "CrashReportMenuTest.moc"
