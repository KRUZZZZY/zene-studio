/*
 * PluginQuarantineMenuTest.cpp - Edit > Plugin Quarantine opens the quarantine list dialog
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

/*! Over a throwaway scan-cache file (LMMS_PLUGIN_SCAN_CACHE, set before the engine starts, so the
 *  edits are persistent - the commands refuse an in-memory cache): Edit > Plugin Quarantine is an
 *  ACTION that opens the quarantine list DIALOG - not a submenu (the finding: a sweep opened the
 *  Edit entry and no panel or dialog opened). The dialog's list holds one row per quarantined file
 *  (its tooltip is the reason, and a file that is gone says so), states "No plugins are
 *  quarantined." when the list is empty, and carries Quarantine a Plugin File... (the file from a
 *  picker), Release (the selected row) and Rescan Plugins. The counts line is pinned. */

#include <QtTest>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "PluginFactory.h"
#include "Engine.h"
#include "PluginQuarantineMenu.h"
#include "SafeStart.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QStringList quarantined()
{
	QStringList paths;
	const QJsonArray list = ControlRegistry::instance()->invoke(QStringLiteral("plugin.scan_cache_get_state"),
		QJsonObject{}).result.value(QStringLiteral("quarantine")).toArray();
	for (const QJsonValue& entry : list) { paths << entry.toObject().value(QStringLiteral("path")).toString(); }
	return paths;
}

QAction* editEntry(QMenu& parent)
{
	for (QAction* action : parent.actions())
	{
		if (action->text().startsWith(QStringLiteral("Plugin Quarantine"))) { return action; }
	}
	return nullptr;
}

QDialog* quarantineDialog(QMenu& parent)
{
	return parent.findChild<QDialog*>(QStringLiteral("PluginQuarantineDialog"));
}

QDialog* openQuarantineDialog(QMenu& parent)
{
	QAction* entry = editEntry(parent);
	if (entry == nullptr) { return nullptr; }
	entry->trigger();
	return quarantineDialog(parent);
}

QListWidget* rowsOf(QDialog* dialog)
{
	return dialog == nullptr ? nullptr : dialog->findChild<QListWidget*>(QStringLiteral("quarantineList"));
}

QLabel* labelOf(QDialog* dialog, const char* name)
{
	return dialog == nullptr ? nullptr : dialog->findChild<QLabel*>(QLatin1String(name));
}

QPushButton* buttonOf(QDialog* dialog, const char* name)
{
	return dialog == nullptr ? nullptr : dialog->findChild<QPushButton*>(QLatin1String(name));
}

void writeFile(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return; }
	file.write("not really a plugin");
}

//! Stage one crashed previous session naming @a plugin, the way main() does:
//! install + beginSession, then the same pair again after GuiApplication
//! (which must keep the first read's suspect). @a pid/@a timeUnix identify
//! that crashed session, so scenarios can model distinct launches.
bool stageCrashSuspectSession(const QString& dirPath, const QString& plugin,
	unsigned long long pid, unsigned long long timeUnix)
{
	QFile marker(QDir(dirPath).filePath(QString::fromLatin1(safestart::kMarkerName)));
	if (!marker.open(QIODevice::WriteOnly)) { return false; }
	const QString text = QStringLiteral("Zene Studio safe-start marker v1\npid=%1\ntime_unix=%2\n"
		"safe_start_runs=0\nactive_phase=scan\nactive_format=lmms-module\nactive_plugin=\nactive_file=%3\n")
		.arg(pid).arg(timeUnix).arg(plugin);
	if (marker.write(text.toUtf8()) <= 0) { return false; }
	marker.close();
	if (!safestart::install(dirPath.toStdString())) { return false; }
	safestart::beginSession(); // initial safe-start setup before GuiApplication
	if (!safestart::install(dirPath.toStdString())) { return false; }
	safestart::beginSession(); // GUI setup repeats it after GuiApplication
	const safestart::ActivePlugin suspect = safestart::crashSuspect();
	return suspect.present && QString::fromStdString(suspect.file) == plugin;
}

//! The product's own window.screenshot of @a dialog (window=active); the offscreen
//! platform keeps no active-window bookkeeping, so when it names another window the
//! dialog's own grab() renders it (tests/src/gui/ChannelPickDialogTest.cpp precedent).
bool captureDialog(QWidget* dialog, const QString& path)
{
	dialog->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == dialog)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == dialog->size()) { return true; }
	}
	return dialog->grab().save(path, "PNG");
}

} // namespace

class PluginQuarantineMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		qputenv("LMMS_PLUGIN_SCAN_CACHE", m_home.filePath(QStringLiteral("plugin-scan-cache.json")).toLocal8Bit());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		QVERIFY2(!ControlRegistry::startupComplete(),
			"the GUI prompt runs before the registry startup-ready flag is set");
	}

	void cleanupTestCase()
	{
		setPluginQuarantinePicker({});
		setCrashQuarantineAsker({});
		setCrashQuarantineFailureReporter({});
		Engine::destroy();
	}

	void theLineCountsTheCache()
	{
		QCOMPARE(pluginQuarantineStatusText({{QStringLiteral("entry_count"), 12}, {QStringLiteral("quarantine_count"), 2}}),
			QStringLiteral("12 files in the scan cache, 2 quarantined"));
	}

	// THE FINDING: the Edit entry is an action that opens a dialog, not a submenu that reports a status line.
	void theEditEntryOpensTheQuarantineDialog()
	{
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QCOMPARE(parent.actions().size(), 1);
		QAction* entry = editEntry(parent);
		QVERIFY2(entry != nullptr, "Edit has a Plugin Quarantine entry");
		QVERIFY2(entry->menu() == nullptr, "Edit > Plugin Quarantine must not open a submenu");
		QVERIFY(quarantineDialog(parent) == nullptr);
		entry->trigger();
		QDialog* dialog = quarantineDialog(parent);
		QVERIFY2(dialog != nullptr, "Edit > Plugin Quarantine must open a panel or dialog");
		QVERIFY(dialog->isVisible());
		QCOMPARE(dialog->windowTitle(), QStringLiteral("Plugin Quarantine"));
		QLabel* status = labelOf(dialog, "quarantineStatus");
		QVERIFY(status != nullptr);
		QVERIFY(status->text().endsWith(QStringLiteral("0 quarantined")));
		dialog->close();
	}

	void theDialogSaysNoPluginIsQuarantined()
	{
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QListWidget* list = rowsOf(dialog);
		QVERIFY(list != nullptr);
		QCOMPARE(list->count(), 0);
		QVERIFY2(!list->isVisible(), "an empty list is hidden");
		QLabel* empty = labelOf(dialog, "quarantineEmpty");
		QVERIFY(empty != nullptr);
		QVERIFY2(empty->isVisible(), "the dialog must state that no plugin is quarantined");
		QCOMPARE(empty->text(), QStringLiteral("No plugins are quarantined."));
		dialog->close();
	}

	void aPickedFileIsQuarantinedFromTheDialog()
	{
		const QString plugin = m_home.filePath(QStringLiteral("libcrashy.so"));
		writeFile(plugin);
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QPushButton* add = buttonOf(dialog, "quarantineAdd");
		QVERIFY2(add != nullptr && add->isEnabled(), "the dialog offers Quarantine a Plugin File...");

		setPluginQuarantinePicker([] { return QString(); });
		add->click();
		QVERIFY(!quarantined().contains(plugin));

		setPluginQuarantinePicker([plugin] { return plugin; });
		add->click();
		QVERIFY(quarantined().contains(plugin));
		QListWidget* list = rowsOf(dialog);
		QVERIFY(list != nullptr);
		QCOMPARE(list->count(), 1);
		QCOMPARE(list->item(0)->text(), plugin);
		QCOMPARE(list->item(0)->toolTip(), QStringLiteral("quarantined from the dialog"));
		dialog->close();
	}

	void aRefusedAddIsReportedByTheDialog()
	{
		const QString plugin = m_home.filePath(QStringLiteral("libcrashy.so"));
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		setPluginQuarantinePicker([plugin] { return plugin; });
		buttonOf(dialog, "quarantineAdd")->click();  // already quarantined: the command refuses
		QLabel* status = labelOf(dialog, "quarantineStatus");
		QVERIFY(status != nullptr);
		QVERIFY2(status->text().startsWith(QStringLiteral("Refused:")), "a refused add is reported in the dialog");
		QCOMPARE(rowsOf(dialog)->count(), 1);
		dialog->close();
	}

	void theListedFileIsReleasedFromTheDialogEvenWhenItIsGone()
	{
		const QString plugin = m_home.filePath(QStringLiteral("libcrashy.so"));
		QVERIFY(quarantined().contains(plugin));
		QVERIFY(QFile::remove(plugin));
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QListWidget* list = rowsOf(dialog);
		QVERIFY(list != nullptr);
		QCOMPARE(list->count(), 1);
		QCOMPARE(list->item(0)->text(), plugin + QStringLiteral(" (file gone)"));
		QPushButton* release = buttonOf(dialog, "quarantineRelease");
		QVERIFY2(release != nullptr && !release->isEnabled(), "Release needs a selected row");
		list->setCurrentRow(0);
		QVERIFY(release->isEnabled());
		release->click();
		QVERIFY(!quarantined().contains(plugin));
		QCOMPARE(rowsOf(dialog)->count(), 0);
		QVERIFY(labelOf(dialog, "quarantineEmpty")->isVisible());
		dialog->close();
	}

	void rescanRunsFromTheDialog()
	{
		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QPushButton* rescan = buttonOf(dialog, "quarantineRescan");
		QVERIFY2(rescan != nullptr && rescan->isEnabled(), "the dialog offers Rescan Plugins");
		rescan->click();
		QLabel* status = labelOf(dialog, "quarantineStatus");
		QVERIFY2(status != nullptr && !status->text().startsWith(QStringLiteral("Refused:")),
			"the dialog's rescan command must work before registry startup readiness");
		QTRY_VERIFY_WITH_TIMEOUT(!PluginFactory::instance()->backgroundScanActive(), 30000);  // it runs in the background now
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		dialog->close();
	}

	// Q050-049: a marker that names the plug-in the last run died inside produces ONE offer; yes
	// quarantines exactly that file through plugin.scan_cache_quarantine_add, and the dialog's
	// Release still frees it. Whatever the answer (no, yes, or a refused add), a second call for
	// the SAME crashed-session suspect must not ask again; a new crashed session is a new offer.
	void aCrashQuarantinedPluginIsOfferedOnceAndReleasable()
	{
		QTemporaryDir declinedWork;
		QTemporaryDir acceptedWork;
		QTemporaryDir refusedWork;
		QVERIFY(declinedWork.isValid() && acceptedWork.isValid() && refusedWork.isValid());
		const QString declined = declinedWork.filePath(QStringLiteral("libdeclined.so"));
		const QString accepted = acceptedWork.filePath(QStringLiteral("libaccepted.so"));
		const QString refused = refusedWork.filePath(QStringLiteral("librefused.so"));

		QVERIFY(stageCrashSuspectSession(declinedWork.path(), declined, 4242, 1));
		QVERIFY(!ControlRegistry::startupComplete());

		int asked = 0;
		QString prompt;
		setCrashQuarantineAsker([&](const QString& text) { ++asked; prompt = text; return false; });
		QVERIFY2(!offerCrashQuarantine(), "answering no must quarantine nothing");
		QCOMPARE(asked, 1);
		QVERIFY(prompt.contains(declined));
		QVERIFY(!quarantined().contains(declined));
		QVERIFY2(!offerCrashQuarantine(), "the same suspect must not be offered again after declining");
		QCOMPARE(asked, 1);

		int failures = 0;
		QString failure;
		setCrashQuarantineFailureReporter([&](const QString& text) { ++failures; failure = text; });
		QVERIFY(stageCrashSuspectSession(acceptedWork.path(), accepted, 4343, 2));
		setCrashQuarantineAsker([&](const QString&) { ++asked; return true; });
		QVERIFY(offerCrashQuarantine());
		QCOMPARE(asked, 2);
		QVERIFY(quarantined().contains(accepted));
		QVERIFY2(!offerCrashQuarantine(), "the same suspect must not be offered again after accepting");
		QCOMPARE(asked, 2);
		QCOMPARE(failures, 0);

		const ControlResult preAdded = ControlRegistry::instance()->invoke(
			QStringLiteral("plugin.scan_cache_quarantine_add"),
			{{QStringLiteral("path"), refused}, {QStringLiteral("reason"), QStringLiteral("pre-quarantined")}});
		QVERIFY2(preAdded.ok, qPrintable(preAdded.errorMessage));
		QVERIFY(stageCrashSuspectSession(refusedWork.path(), refused, 4444, 3));
		QVERIFY(!offerCrashQuarantine());
		QCOMPARE(asked, 3);
		QCOMPARE(failures, 1);
		QVERIFY(failure.contains(QStringLiteral("already quarantined")));
		QVERIFY2(!offerCrashQuarantine(), "the same suspect must not be offered again after a refused add");
		QCOMPARE(asked, 3);
		QCOMPARE(failures, 1);

		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QListWidget* list = rowsOf(dialog);
		QVERIFY(list != nullptr);
		QCOMPARE(list->count(), 2); // the accepted crash entry and the pre-quarantined refused one, nothing else
		QListWidgetItem* acceptedRow = nullptr;
		for (int i = 0; i < list->count(); ++i)
		{
			if (list->item(i)->data(Qt::UserRole).toString() == accepted) { acceptedRow = list->item(i); }
		}
		QVERIFY(acceptedRow != nullptr);
		QCOMPARE(acceptedRow->text(), accepted + QStringLiteral(" (file gone)"));
		QVERIFY(acceptedRow->toolTip().contains(QStringLiteral("scanned")));
		list->setCurrentRow(list->row(acceptedRow));
		QPushButton* release = buttonOf(dialog, "quarantineRelease");
		QVERIFY(release != nullptr);
		release->click();
		QVERIFY2(!quarantined().contains(accepted), "the crash-quarantined entry must be releasable");
		QVERIFY(quarantined().contains(refused));
		dialog->close();

		setCrashQuarantineAsker({});
		setCrashQuarantineFailureReporter({});
		safestart::endSession();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

	// The same once-only rule through the REAL prompt: no asker seam is installed, so
	// offerCrashQuarantine() shows its own QMessageBox. A queued answerer (run by the
	// modal's nested event loop - a synchronisation hook, no wall-clock) records the
	// prompt, captures frame 1 when ZENE_PQ_SCREENSHOT_PREFIX is set, and clicks No.
	// The second call for the same suspect must show no prompt: the answerer queued
	// for it finds no modal widget, and frame 2 shows the quarantine dialog with no
	// question over it. Without the fix the second call prompts again (prompts == 2).
	void theRealCrashPromptIsShownOnceAndNotAgain()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		const QString plugin = work.filePath(QStringLiteral("librealprompt.so"));
		QVERIFY(stageCrashSuspectSession(work.path(), plugin, 4545, 4));
		setCrashQuarantineAsker({}); // the product's own QMessageBox prompt
		setCrashQuarantineFailureReporter({});

		const QString shotPrefix = QString::fromLocal8Bit(qgetenv("ZENE_PQ_SCREENSHOT_PREFIX"));
		int prompts = 0;
		QString promptText;
		bool frameCaptured = false;
		auto answerNextPrompt = [&] {
			QMetaObject::invokeMethod(qApp, [&] {
				auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
				if (box == nullptr) { return; }
				++prompts;
				promptText = box->text();
				if (!shotPrefix.isEmpty())
				{
					frameCaptured = box->grab().save(shotPrefix + QStringLiteral("-prompt.png"), "PNG");
				}
				QAbstractButton* no = box->button(QMessageBox::No);
				if (no != nullptr) { no->click(); }
			}, Qt::QueuedConnection);
		};

		answerNextPrompt();
		QVERIFY2(!offerCrashQuarantine(), "answering No to the real prompt quarantines nothing");
		QCOMPARE(prompts, 1);
		QVERIFY(promptText.contains(plugin));
		QVERIFY(!quarantined().contains(plugin));

		answerNextPrompt();
		QVERIFY2(!offerCrashQuarantine(), "the same suspect must not prompt again");
		QCoreApplication::processEvents(); // flush the queued answerer: no modal to answer
		QCOMPARE(prompts, 1);
		QVERIFY(QApplication::activeModalWidget() == nullptr);

		if (!shotPrefix.isEmpty())
		{
			QVERIFY(frameCaptured);
			QMenu parent;
			addPluginQuarantineMenu(&parent);
			QDialog* dialog = openQuarantineDialog(parent);
			QVERIFY(dialog != nullptr);
			QVERIFY2(captureDialog(dialog, shotPrefix + QStringLiteral("-after.png")),
				"the after state must render with no prompt over it");
			dialog->close();
		}

		safestart::endSession();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(PluginQuarantineMenuTest)
#include "PluginQuarantineMenuTest.moc"
