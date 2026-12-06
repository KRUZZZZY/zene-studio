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

#include <QAction>
#include <QDialog>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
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
	// Release still frees it.
	void aCrashQuarantinedPluginIsOfferedOnceAndReleasable()
	{
		QTemporaryDir work;
		QVERIFY(work.isValid());
		const QString plugin = work.filePath(QStringLiteral("libcrashed.so"));
		{
			QFile marker(work.filePath(QString::fromLatin1(safestart::kMarkerName)));
			QVERIFY(marker.open(QIODevice::WriteOnly));
			marker.write(("Zene Studio safe-start marker v1\npid=4242\ntime_unix=1\nsafe_start_runs=0\n"
				"active_phase=scan\nactive_format=lmms-module\nactive_plugin=\nactive_file="
				+ plugin + "\n").toUtf8());
		}
		QVERIFY(safestart::install(work.path().toStdString()));
		safestart::beginSession(); // initial safe-start setup before GuiApplication
		QVERIFY(safestart::install(work.path().toStdString()));
		safestart::beginSession(); // GUI setup repeats it after GuiApplication
		QVERIFY(safestart::crashSuspect().present);
		QVERIFY(!ControlRegistry::startupComplete());

		int asked = 0;
		QString prompt;
		setCrashQuarantineAsker([&](const QString& text) { ++asked; prompt = text; return false; });
		QVERIFY2(!offerCrashQuarantine(), "answering no must quarantine nothing");
		QCOMPARE(asked, 1);
		QVERIFY(prompt.contains(plugin));
		QVERIFY(!quarantined().contains(plugin));

		setCrashQuarantineAsker([&](const QString&) { ++asked; return true; });
		QVERIFY(offerCrashQuarantine());
		QVERIFY(quarantined().contains(plugin));

		int failures = 0;
		QString failure;
		setCrashQuarantineFailureReporter([&](const QString& text) { ++failures; failure = text; });
		QVERIFY(!offerCrashQuarantine());
		QCOMPARE(asked, 3);
		QCOMPARE(failures, 1);
		QVERIFY(failure.contains(QStringLiteral("already quarantined")));

		QMenu parent;
		addPluginQuarantineMenu(&parent);
		QDialog* dialog = openQuarantineDialog(parent);
		QVERIFY(dialog != nullptr);
		QListWidget* list = rowsOf(dialog);
		QVERIFY(list != nullptr);
		QCOMPARE(list->count(), 1);
		QCOMPARE(list->item(0)->text(), plugin + QStringLiteral(" (file gone)"));
		QVERIFY(list->item(0)->toolTip().contains(QStringLiteral("scanned")));
		list->setCurrentRow(0);
		QPushButton* release = buttonOf(dialog, "quarantineRelease");
		QVERIFY(release != nullptr);
		release->click();
		QVERIFY2(!quarantined().contains(plugin), "the crash-quarantined entry must be releasable");
		dialog->close();

		setCrashQuarantineAsker({});
		setCrashQuarantineFailureReporter({});
		safestart::endSession();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(PluginQuarantineMenuTest)
#include "PluginQuarantineMenuTest.moc"
