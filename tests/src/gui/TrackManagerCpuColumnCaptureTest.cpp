/*
 * TrackManagerCpuColumnCaptureTest.cpp - the GUI capture harness for cluster
 *                                        gui-1201-menu-window-track-manager-t16-005dcb217181: the Track
 *                                        Manager's CPU (%) column reads a percentage as a person reads it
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

/*! Cluster gui-1201 (UX T16). The regression itself is tests/src/gui/CommandFormTest.cpp, which needs no real
 *  interface; this harness produces the REPORT's GUI artifact, because the review asks to see the entry point
 *  driven and the state it leaves. It runs the REAL GuiApplication and the shell's own Window menu, CLICKS that
 *  menu's "Track Manager..." entry the way the sweep did - the entry builds the list (WorkspaceMenus.cpp
 *  fillWindowMenu, `list(menu, tr("Track Manager..."), CommandLists::trackManager)`) - and asserts that every
 *  cell of the CPU (%) column the dialog draws reads as a percentage (one decimal, "0.1"), never as the raw
 *  digits of the measured float the sweep saw ("0.1151963472366333"). The dialog is rendered with the product's
 *  `window.screenshot` command (src/gui/ControlCommandsShell.cpp registerScreenshot) in its `window: "active"`
 *  form; the PNG goes to $QWEN_CAPTURE_DIR, or to the throwaway home when unset, as
 *  track-manager-cpu-column.png. The cell texts and the reply's raw figures are printed, so the log shows the
 *  reading beside the number it came from. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTemporaryDir>

#include "CommandListDialog.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "ListTable.h"
#include "MainWindow.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A percentage cell as the column shows it: digits, one decimal point, one decimal place.
const QRegularExpression& percentCell()
{
	static const QRegularExpression cell(QStringLiteral("^\\d+\\.\\d$"));
	return cell;
}

//! The product's Window menu, installed the way the shell installs it (WorkspaceMenus.cpp
//! installWorkspaceMenus, which the shell runs when the main window is first shown), and its
//! "Track Manager..." entry - the click this capture drives.
QAction* trackManagerEntry(MainWindow* window)
{
	installWorkspaceMenus(window->menuBar());
	for (QAction* top : window->menuBar()->actions())
	{
		QMenu* menu = top->menu();
		if (menu == nullptr || menu->objectName() != QStringLiteral("workspaceMenu")) { continue; }
		for (QAction* entry : menu->actions())
		{
			if (entry->text() == QStringLiteral("Track Manager...")) { return entry; }
		}
	}
	return nullptr;
}

//! The list dialog @a entry opened when it was triggered, or nullptr.
CommandListDialog* openedBy(QAction* entry)
{
	entry->trigger();
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* dialog = qobject_cast<CommandListDialog*>(widget);
		if (dialog != nullptr && dialog->isVisible()) { return dialog; }
	}
	return nullptr;
}

//! The column of @a table titled @a title, or -1.
int columnTitled(const QTableWidget* table, const QString& title)
{
	for (int column = 0; column < table->columnCount(); ++column)
	{
		const QTableWidgetItem* header = table->horizontalHeaderItem(column);
		if (header != nullptr && header->text() == title) { return column; }
	}
	return -1;
}

//! The text a cell shows (empty for no cell at all, so a missing one fails an assertion instead of crashing).
QString cellText(const CommandListDialog& dialog, int row, int column)
{
	const QTableWidgetItem* item = dialog.table()->item(row, column);
	return item != nullptr ? item->text() : QString();
}

//! Each row's CPU cell beside the reply's own figure - the number the cell is a reading of.
QString cpuReadings(const CommandListDialog& dialog, int column)
{
	QStringList lines;
	for (int row = 0; row < dialog.rowCount(); ++row)
	{
		const double raw = dialog.row(row).value(QStringLiteral("cpu_percent")).toDouble();
		lines.append(QStringLiteral("\"%1\" <- %2").arg(cellText(dialog, row, column), QString::number(raw, 'g', 17)));
	}
	return lines.join(QStringLiteral("; "));
}

} // namespace

class TrackManagerCpuColumnCaptureTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		QCoreApplication::processEvents();
		ControlRegistry::setReady(true);
		m_dir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_dir.isEmpty()) { m_dir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_dir), qPrintable(m_dir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported interaction, in the real interface: two tracks in a fresh project, then Window >
	//! Track Manager... - the entry the product builds, triggered rather than a command called directly - opens
	//! the shared list over track.overview, whose CPU (%) column shows each track's measured load at the
	//! precision a person reads; the capture shows that column as rendered.
	void theCpuColumnReadsAsAPercentage()
	{
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")},
			{QStringLiteral("name"), QStringLiteral("Bass")}}).ok);
		QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")},
			{QStringLiteral("name"), QStringLiteral("Drums")}}).ok);
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		QAction* entry = trackManagerEntry(window);
		QVERIFY2(entry != nullptr, "the Window menu has no Track Manager... entry");
		QCOMPARE(entry->property("controlCommand").toString(), QStringLiteral("track.overview"));
		CommandListDialog* dialog = openedBy(entry);
		QVERIFY2(dialog != nullptr, "Track Manager... opened no list");
		const int cpu = columnTitled(dialog->table(), QStringLiteral("CPU (%)"));
		QVERIFY2(cpu >= 0, "the list has no CPU (%) column");
		QVERIFY2(dialog->rowCount() >= 2, qPrintable(QString::number(dialog->rowCount())));
		qInfo().noquote() << "CPU (%) cells:" << cpuReadings(*dialog, cpu);
		for (int row = 0; row < dialog->rowCount(); ++row)
		{
			const QString cell = cellText(*dialog, row, cpu);
			QVERIFY2(percentCell().match(cell).hasMatch(),
				qPrintable(QStringLiteral("row %1's CPU cell reads \"%2\"").arg(row).arg(cell)));
		}
		QVERIFY2(capture(*dialog), qPrintable(m_mechanism));
	}

private:
	//! Render @a dialog with the product's own window.screenshot command, in its "active" form. "active" is the
	//! dialog only when the platform reports one; the offscreen platform keeps no active-window bookkeeping of
	//! its own, so the dialog is asked to activate itself first, and when even that leaves another window active
	//! the harness falls back to the dialog's own grab() and records which mechanism produced the PNG.
	bool capture(CommandListDialog& dialog)
	{
		const QString path = m_dir + QStringLiteral("/track-manager-cpu-column.png");
		dialog.raise();
		dialog.activateWindow();
		QCoreApplication::processEvents();
		const ControlResult taken = run(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok && QApplication::activeWindow() == &dialog)
		{
			m_mechanism = QStringLiteral("window.screenshot window=active -> ") + path;
			qInfo().noquote() << "captured with" << m_mechanism;
			return true;
		}
		m_mechanism = QStringLiteral("QWidget::grab() of the list (no active window on this platform) -> ") + path;
		qInfo().noquote() << "captured with" << m_mechanism;
		return dialog.grab().save(path, "PNG") && QFileInfo(path).size() > 0;
	}

	QTemporaryDir m_home;
	QString m_dir;
	QString m_mechanism;
};

QTEST_MAIN(TrackManagerCpuColumnCaptureTest)
#include "TrackManagerCpuColumnCaptureTest.moc"
