/*
 * CrashReportMenu.cpp - Help > Crash Reports: arm the reporter, see its report, keep or delete it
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

#include "CrashReportMenu.h"

#include <QAction>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

#include "ControlRegistry.h"

namespace lmms::gui
{

namespace
{

std::function<bool(const QString&)> s_confirm;
std::function<bool(const QString&)> s_opener;

bool confirmDelete(const QString& reportPath)
{
	if (s_confirm) { return s_confirm(reportPath); }
	return QMessageBox::question(nullptr, QMenu::tr("Delete Crash Report"),
		QMenu::tr("Delete %1? Its content cannot be recovered.").arg(reportPath),
		QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

//! Opens @a directory, and answers whether it opened: openUrl reports that, so the seam does too.
bool openFolder(const QString& directory)
{
	if (s_opener) { return s_opener(directory); }
	return QDesktopServices::openUrl(QUrl::fromLocalFile(directory));
}

/*! The visible answer to a folder that did not open. The popup closes on the click that asked for
 *  the folder (the reason Show Reports... opens a window of its own), so the submenu's line cannot
 *  carry it: a non-modal notice, parented to @a parent, which owns it (WA_DeleteOnClose). Until this
 *  existed the answer was dropped, and a system with no program that opens a folder did nothing.
 */
void showFolderFailure(QWidget* parent, const QString& directory)
{
	QMessageBox* notice = new QMessageBox(QMessageBox::Warning, QMenu::tr("Crash Reports"), QString(),
		QMessageBox::Ok, parent);
	notice->setObjectName(QStringLiteral("crashReportFolderFailure"));
	// A path is data, not markup: an unescaped '<' in it would be read as rich text.
	notice->setTextFormat(Qt::PlainText);
	notice->setText(QMenu::tr("Could not open the report folder %1: this system has no program that "
		"opens a folder.").arg(directory));
	notice->setAttribute(Qt::WA_DeleteOnClose);
	// Window-modal rather than exec(): the window is blocked until the user reads it, and the menu's
	// own event loop is not.
	notice->setWindowModality(Qt::WindowModal);
	notice->show();
}

struct CrashItems
{
	QAction* arm;
	QAction* status;
	QAction* folder;
	QAction* acknowledge;
	QAction* discard;
};

ControlResult invoke(const char* id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(QLatin1String(id), args);
}

//! Sets every item from crash.list_reports; @a refusal, when non-empty, replaces the line.
void showState(const CrashItems& items, const QString& refusal = QString())
{
	const ControlResult state = invoke("crash.list_reports");
	const QJsonObject r = state.result;
	{
		const QSignalBlocker block(items.arm);
		items.arm->setEnabled(state.ok);
		// A failed read has no answer: the empty result is not "not armed". Keep the last state the
		// reporter itself reported, and let the line below say why it could not be read.
		if (state.ok) { items.arm->setChecked(r.value(QStringLiteral("armed")).toBool()); }
	}
	const bool hasReport = r.value(QStringLiteral("report_count")).toInt() > 0;
	items.folder->setEnabled(!r.value(QStringLiteral("report_directory")).toString().isEmpty());
	items.acknowledge->setEnabled(r.value(QStringLiteral("pending")).toBool());
	items.discard->setEnabled(hasReport);
	items.status->setText(!refusal.isEmpty() ? refusal
		: state.ok ? crashReportStatusText(r) : state.errorMessage);
}

QString refusalOf(const ControlResult& result)
{
	return result.ok ? QString() : QMenu::tr("Refused: %1").arg(result.errorMessage);
}

//! How big the report is, in the reader's own units.
QString reportSizeText(const QJsonObject& report)
{
	return QLocale().formattedDataSize(static_cast<qint64>(report.value(QStringLiteral("bytes")).toDouble()));
}

//! When it was written, in the reader's own date format; the reply's 0 means "not written yet".
QString reportTimeText(const QJsonObject& report)
{
	const qint64 writtenAt = static_cast<qint64>(report.value(QStringLiteral("modified_unix")).toDouble());
	return writtenAt > 0 ? QLocale().toString(QDateTime::fromSecsSinceEpoch(writtenAt), QLocale::ShortFormat)
		: QMenu::tr("not written yet");
}

//! One row per report the reply names; @a empty replaces the table when there is none, or says why
//! the read failed - "there is no report" is an answer, not an error (crash.list_reports).
void fillReportList(QTableWidget* table, QLabel* empty, const ControlResult& state)
{
	const QJsonArray listed = state.result.value(QStringLiteral("reports")).toArray();
	table->setRowCount(int(listed.size()));
	for (int row = 0; row < table->rowCount(); ++row)
	{
		const QJsonObject report = listed.at(row).toObject();
		const QString path = report.value(QStringLiteral("path")).toString();
		table->setItem(row, 0, new QTableWidgetItem(QFileInfo(path).fileName()));
		table->setItem(row, 1, new QTableWidgetItem(reportSizeText(report)));
		table->setItem(row, 2, new QTableWidgetItem(reportTimeText(report)));
		// The file's full path, which the name column cannot show.
		table->item(row, 0)->setToolTip(path);
	}
	const bool held = table->rowCount() > 0;
	table->setVisible(held);
	empty->setText(state.ok ? QMenu::tr("No crash report is saved. The reporter writes one file when the "
			"program crashes while Report Crashes is armed.")
		: QMenu::tr("The reports could not be read: %1").arg(state.errorMessage));
	empty->setVisible(!held);
}

} // namespace

void setCrashReportDeleteConfirm(std::function<bool(const QString&)> confirm) { s_confirm = std::move(confirm); }
void setCrashReportFolderOpener(std::function<bool(const QString&)> opener) { s_opener = std::move(opener); }

QString crashReportStatusText(const QJsonObject& state)
{
	const QString armed = state.value(QStringLiteral("armed")).toBool() ? QMenu::tr("Armed") : QMenu::tr("Not armed");
	const int reportCount = state.value(QStringLiteral("report_count")).toInt();
	if (reportCount == 0)
	{
		return QMenu::tr("%1, no report").arg(armed);
	}
	if (reportCount == 1)
	{
		return state.value(QStringLiteral("pending")).toBool()
			? QMenu::tr("%1, one report not yet offered").arg(armed)
			: QMenu::tr("%1, one report (already offered)").arg(armed);
	}
	return state.value(QStringLiteral("pending")).toBool()
		? QMenu::tr("%1, %2 reports not yet offered").arg(armed).arg(reportCount)
		: QMenu::tr("%1, %2 reports (already offered)").arg(armed).arg(reportCount);
}

QDialog* createCrashReportList(QWidget* parent)
{
	QDialog* dialog = new QDialog(parent);
	dialog->setObjectName(QStringLiteral("crashReportList"));
	dialog->setWindowTitle(QMenu::tr("Crash Reports"));
	dialog->resize(560, 280);
	QVBoxLayout* layout = new QVBoxLayout(dialog);

	QLabel* intro = new QLabel(QMenu::tr("Reports the crash reporter has written on this machine. Nothing "
		"is ever sent: attach a report to a bug report by hand."), dialog);
	intro->setWordWrap(true);
	layout->addWidget(intro);

	QTableWidget* table = new QTableWidget(0, 3, dialog);
	table->setObjectName(QStringLiteral("crashReportListTable"));
	table->setHorizontalHeaderLabels({QMenu::tr("Report"), QMenu::tr("Size"), QMenu::tr("Last written")});
	table->setEditTriggers(QAbstractItemView::NoEditTriggers);
	table->setSelectionBehavior(QAbstractItemView::SelectRows);
	table->verticalHeader()->setVisible(false);
	table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
	// The size and the date are what the user came to read: neither may elide.
	table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
	table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
	layout->addWidget(table, 1);

	QLabel* empty = new QLabel(dialog);
	empty->setObjectName(QStringLiteral("crashReportListEmpty"));
	empty->setWordWrap(true);
	layout->addWidget(empty);

	QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
	layout->addWidget(buttons);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

	fillReportList(table, empty, invoke("crash.list_reports"));
	return dialog;
}

QMenu* addCrashReportMenu(QMenu* menu)
{
	QMenu* crash = menu->addMenu(QMenu::tr("Crash Reports"));
	QAction* arm = crash->addAction(QMenu::tr("Report Crashes"));
	QAction* status = crash->addAction(QString());
	crash->addSeparator();
	QAction* showList = crash->addAction(QMenu::tr("Show Reports..."));
	QAction* folder = crash->addAction(QMenu::tr("Show Report Folder"));
	QAction* acknowledge = crash->addAction(QMenu::tr("Stop Offering the Report"));
	QAction* discard = crash->addAction(QMenu::tr("Delete the Report..."));
	const CrashItems items{arm, status, folder, acknowledge, discard};

	status->setEnabled(false);
	// The line shows crash.list_reports; declaring it keeps the item a registry action (A15).
	status->setData(QStringLiteral("crash.list_reports"));
	showList->setData(QStringLiteral("crash.list_reports"));
	showList->setToolTip(QMenu::tr("Open the list of crash reports saved on this machine"));
	arm->setCheckable(true);
	arm->setData(QStringLiteral("crash.enable"));
	arm->setToolTip(QMenu::tr("Write a local report file if the program crashes. Nothing is ever sent: "
		"attach the file to a bug report by hand"));
	folder->setData(QStringLiteral("crash.list_reports"));
	acknowledge->setData(QStringLiteral("crash.acknowledge_report"));
	discard->setData(QStringLiteral("crash.discard_report"));

	QObject::connect(arm, &QAction::toggled, crash, [items](bool on) {
		showState(items, refusalOf(invoke(on ? "crash.enable" : "crash.disable")));
	});
	// The list belongs to the menu's own WINDOW, not to the menu: a popup that closes on the click
	// that opened it must not take the report it shows with it.
	QObject::connect(showList, &QAction::triggered, crash, [menu] {
		QDialog* list = createCrashReportList(menu->parentWidget());
		list->setAttribute(Qt::WA_DeleteOnClose);
		list->setAttribute(Qt::WA_QuitOnClose, false);
		list->show();
		list->raise();
	});
	QObject::connect(folder, &QAction::triggered, crash, [menu] {
		const QString directory =
			invoke("crash.list_reports").result.value(QStringLiteral("report_directory")).toString();
		if (directory.isEmpty() || openFolder(directory)) { return; }
		showFolderFailure(menu->parentWidget(), directory);
	});
	QObject::connect(acknowledge, &QAction::triggered, crash, [items] {
		showState(items, refusalOf(invoke("crash.acknowledge_report")));
	});
	QObject::connect(discard, &QAction::triggered, crash, [items] {
		const QString path = invoke("crash.list_reports").result.value(QStringLiteral("report_path")).toString();
		if (!confirmDelete(path)) { return; }
		showState(items, refusalOf(invoke("crash.discard_report")));
	});
	QObject::connect(crash, &QMenu::aboutToShow, crash, [items] { showState(items); });
	showState(items);
	return crash;
}

} // namespace lmms::gui
