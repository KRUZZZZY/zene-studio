/*
 * RevisionsWorkflowTest.cpp - Project tools > Revisions... driven through a real save / change / save session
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

/*! gui-1129: the workflow the sweep drove by hand. Save a project, mute a track, save again, open
 *  Project tools > Revisions..., compare the older revision with now, restore it. The list has to offer
 *  two entries (the saved older state and the project as it is now), the comparison has to read as a
 *  comparison, and Restore has to bring the OPEN session back to the revision (one undo step puts the
 *  session and the file back). Every step goes through the real list dialog's buttons. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QPushButton>
#include <QStyle>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTemporaryDir>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
#include "CommandMetadata.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "ListTable.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QByteArray readBytes(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QPushButton* buttonNamed(QWidget* parent, const QString& name)
{
	for (QPushButton* button : parent->findChildren<QPushButton*>())
	{
		if (button->text() == name) { return button; }
	}
	return nullptr;
}

CommandListDialog* visibleListDialog()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* dialog = qobject_cast<CommandListDialog*>(widget);
		if (dialog != nullptr && dialog->isVisible()) { return dialog; }
	}
	return nullptr;
}

//! Project tools > Revisions..., the entry the manual names.
CommandListDialog* openRevisions()
{
	QMenu menu;
	ShellCommandMenus::populateProject(&menu);
	for (QAction* action : menu.actions())
	{
		if (action->text() == QStringLiteral("Revisions...")) { action->trigger(); }
	}
	return visibleListDialog();
}

QStringList idsOf(const CommandListDialog* dialog)
{
	QStringList ids;
	for (int i = 0; i < dialog->rowCount(); ++i) { ids.append(dialog->row(i).value(QStringLiteral("id")).toString()); }
	return ids;
}

bool selectRow(CommandListDialog* dialog, const QString& id)
{
	const int row = idsOf(dialog).indexOf(id);
	if (row < 0) { return false; }
	dialog->table()->selectDataRow(row);
	return true;
}

//! Press a row button the way a person does; false when the dialog has no such enabled button.
bool press(CommandListDialog* dialog, const QString& label)
{
	QPushButton* button = buttonNamed(dialog, label);
	if (button == nullptr || !button->isEnabled()) { return false; }
	QTest::mouseClick(button, Qt::LeftButton);
	return true;
}

Track* firstTrack()
{
	const auto& tracks = Engine::getSong()->tracks();
	return tracks.empty() ? nullptr : tracks.front();
}

bool firstTrackMuted()
{
	return firstTrack() != nullptr && firstTrack()->isMuted();
}

QString firstTrackName()
{
	return firstTrack() != nullptr ? firstTrack()->name() : QString();
}

//! The column @a table titles @a title, or -1.
int columnTitled(const QTableWidget* table, const QString& title)
{
	for (int column = 0; column < table->columnCount(); ++column)
	{
		const QTableWidgetItem* header = table->horizontalHeaderItem(column);
		if (header != nullptr && header->text() == title) { return column; }
	}
	return -1;
}

//! The margin the view leaves beside a cell's text on each side (QStyledItemDelegate's own).
int cellMargin(const QTableWidget* table)
{
	return table->style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, table);
}

/*! The first cell of @a column the delegate cannot draw in full, as the reason it is cut - empty when every cell
 *  fits. The measure is the widget's own: QFontMetrics::elidedText in the room the column leaves for text, which is
 *  what draws the "..." beside a value too wide for its column. */
QString cutCell(const QTableWidget* table, int column)
{
	const QFontMetrics metrics(table->font());
	const int room = table->columnWidth(column) - 2 * cellMargin(table);
	for (int row = 0; row < table->rowCount(); ++row)
	{
		const QTableWidgetItem* item = table->item(row, column);
		const QString text = item != nullptr ? item->text() : QString();
		const QString drawn = metrics.elidedText(text, Qt::ElideRight, room);
		if (drawn == text) { continue; }
		return QStringLiteral("row %1's \"%2\" is drawn as \"%3\": the column is %4 px, %5 px of it for text, "
			"\"%2\" needs %6 px").arg(row).arg(text, drawn).arg(table->columnWidth(column)).arg(room)
			.arg(metrics.horizontalAdvance(text) + 2 * cellMargin(table));
	}
	return {};
}

/*! gui-1203: what @a dialog's @a column gets wrong about the revisions' UTC times, or empty when it reads them all.
 *  Every row's cell must carry the revision's own timestamp (the reply's `timestamp` field) and be drawn in full. */
QString timeColumnReason(const CommandListDialog& dialog, int column)
{
	const QTableWidget* table = dialog.table();
	if (table->rowCount() <= 0) { return QStringLiteral("the Revisions list has no rows"); }
	int timed = 0;
	for (int row = 0; row < table->rowCount(); ++row)
	{
		const QTableWidgetItem* item = table->item(row, column);
		const QString shown = item != nullptr ? item->text() : QString();
		const QString listed = dialog.row(row).value(QStringLiteral("timestamp")).toString();
		if (shown != listed) { return QStringLiteral("row %1 shows \"%2\" for the revision's \"%3\"").arg(row).arg(shown, listed); }
		timed += listed.isEmpty() ? 0 : 1;
	}
	if (timed == 0) { return QStringLiteral("no row carries a timestamp"); }
	return cutCell(table, column);
}

/*! Render @a dialog with the product's own window.screenshot command in its "active" form; the offscreen platform
 *  keeps no active-window bookkeeping of its own, so where even an activated dialog is not the active window this
 *  falls back to the dialog's grab(). @a how names the mechanism that produced the PNG. */
bool capture(CommandListDialog& dialog, const QString& dir, QString* how)
{
	const QString path = dir + QStringLiteral("/revisions-timestamps.png");
	dialog.raise();
	dialog.activateWindow();
	QCoreApplication::processEvents();
	const ControlResult taken = run(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
	if (taken.ok && QApplication::activeWindow() == &dialog)
	{
		*how = QStringLiteral("window.screenshot window=active -> ") + path;
		return QFileInfo(path).size() > 0;
	}
	*how = QStringLiteral("QWidget::grab() of the list (no active window on this platform) -> ") + path;
	return dialog.grab().save(path, "PNG") && QFileInfo(path).size() > 0;
}

//! Pictures of the driven interaction, written only when ZENE_REVISIONS_SHOT names a file stem.
void shoot(QWidget* widget, const char* suffix)
{
	const QString stem = qEnvironmentVariable("ZENE_REVISIONS_SHOT");
	if (stem.isEmpty() || widget == nullptr) { return; }
	widget->grab().save(stem + QLatin1String(suffix) + QLatin1String(".png"));
}

} // namespace

class RevisionsWorkflowTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;
	QTemporaryDir m_dir;
	QString m_project;
	QString m_track;
	QString m_captureDir;
	int m_serial = 0;

	//! Save, mute the track, save again: the sweep's setup.
	void saveMuteSave()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch(false);
		const ControlResult added = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}, {QStringLiteral("name"), QStringLiteral("Drums")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		m_track = added.result.value(QStringLiteral("track")).toString();
		m_project = m_dir.filePath(QStringLiteral("song%1.mmp").arg(++m_serial));
		QVERIFY(song->guiSaveProjectAs(m_project));
		QVERIFY(run(QStringLiteral("track.set_mute"),
			{{QStringLiteral("track"), m_track}, {QStringLiteral("muted"), true}}).ok);
		QVERIFY(song->guiSaveProject());
		QVERIFY(firstTrackMuted());
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		QVERIFY(m_dir.isValid());
		qputenv("ZENE_RECOVERY_FILE", m_dir.filePath(QStringLiteral("no-autosave.mmp")).toUtf8());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
		// A person is asked "are you sure"; an unattended instance is not, and a test cannot click a modal box.
		ControlRegistry::instance()->setHeadless(true);
		m_captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_captureDir.isEmpty()) { m_captureDir = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_captureDir), qPrintable(m_captureDir));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init() { saveMuteSave(); }

	void cleanup()
	{
		while (CommandListDialog* dialog = visibleListDialog()) { dialog->close(); dialog->deleteLater(); QCoreApplication::processEvents(); }
	}

	//! Two saves leave two entries to pick from: the older saved state, and the project as it is now.
	void twoSavesListTwoSelectableEntries()
	{
		CommandListDialog* dialog = openRevisions();
		QVERIFY2(dialog != nullptr, "Revisions... opened no list dialog");
		QVERIFY2(dialog->rowCount() >= 2, qPrintable(QStringLiteral("rows: %1").arg(idsOf(dialog).join(QLatin1Char(',')))));
		QVERIFY(idsOf(dialog).contains(QStringLiteral("backup")));
		QVERIFY(idsOf(dialog).contains(QStringLiteral("live")));
	}

	//! Compare With Now reads as a comparison, not as "Comparison: 10 value(s)".
	void compareReadsAsAComparison()
	{
		CommandListDialog* dialog = openRevisions();
		QVERIFY(dialog != nullptr);
		QVERIFY(selectRow(dialog, QStringLiteral("backup")));
		QVERIFY(press(dialog, QStringLiteral("Compare With Now")));
		const QString text = dialog->resultsText();
		QVERIFY2(!text.contains(QStringLiteral("value(s)")), qPrintable(text));
		QVERIFY2(text.contains(QStringLiteral("Identical: no")), qPrintable(text));
		QVERIFY2(text.contains(QStringLiteral("Size:")), qPrintable(text));
		QVERIFY2(text.contains(QStringLiteral("Elements:")), qPrintable(text));
		QVERIFY2(!text.contains(QStringLiteral("Elements: 0")), qPrintable(text));  // the project has elements to count
		shoot(dialog, "-compare");
	}

	//! Restore brings the open session back to the revision, and one undo puts session and file back.
	void restoreReloadsTheOpenSessionInOneUndoStep()
	{
		const QByteArray before = readBytes(m_project);
		CommandListDialog* dialog = openRevisions();
		QVERIFY(dialog != nullptr);
		QVERIFY(selectRow(dialog, QStringLiteral("backup")));
		QVERIFY(press(dialog, QStringLiteral("Restore")));
		QVERIFY2(dialog->statusText().contains(QStringLiteral("done")), qPrintable(dialog->statusText()));
		QVERIFY2(!firstTrackMuted(), "the open session still shows the muted track after Restore");
		QVERIFY(readBytes(m_project) != before);
		shoot(dialog, "-restored");

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(firstTrackMuted(), "undo did not put the session back");
		QCOMPARE(readBytes(m_project), before);
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY2(!firstTrackMuted(), "redo did not restore the revision again");
	}

	//! Unsaved work the restore replaces is still one undo away.
	void restoreKeepsUnsavedWorkReachableByUndo()
	{
		QVERIFY(run(QStringLiteral("track.rename"),
			{{QStringLiteral("track"), m_track}, {QStringLiteral("name"), QStringLiteral("Edited")}}).ok);
		CommandListDialog* dialog = openRevisions();
		QVERIFY(dialog != nullptr);
		QVERIFY(selectRow(dialog, QStringLiteral("backup")));
		QVERIFY(press(dialog, QStringLiteral("Restore")));
		QCOMPARE(firstTrackName(), QStringLiteral("Drums"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(firstTrackName(), QStringLiteral("Edited"));
		QVERIFY(firstTrackMuted());
	}

	//! gui-1203: each revision's UTC time reads in full in the Timestamp column. The sweep saved a project twice,
	//! opened Revisions and saw both times cut to "2026-12-03T..." because the column kept the style's default
	//! width while every spare pixel went to the last column.
	void theTimestampColumnShowsEachRevisionsWholeTime()
	{
		CommandListDialog* dialog = openRevisions();
		QVERIFY2(dialog != nullptr, "Revisions... opened no list dialog");
		const QString title = fieldLabel(QStringLiteral("timestamp"));
		const int column = columnTitled(dialog->table(), title);
		QVERIFY2(column >= 0, qPrintable(QStringLiteral("the list has no %1 column").arg(title)));
		QVERIFY2(dialog->rowCount() >= 2, qPrintable(idsOf(dialog).join(QLatin1Char(','))));
		QString reason = timeColumnReason(*dialog, column);
		QVERIFY2(reason.isEmpty(), qPrintable(reason));
		// The dialog re-reads the list on Refresh and redraws on a header click: the whole time still reads.
		dialog->refresh();
		reason = timeColumnReason(*dialog, column);
		QVERIFY2(reason.isEmpty(), qPrintable(reason));
		dialog->table()->sortRows(column, false);
		reason = timeColumnReason(*dialog, column);
		QVERIFY2(reason.isEmpty(), qPrintable(reason));
		QString how;
		QVERIFY2(capture(*dialog, m_captureDir, &how), qPrintable(how));
		qInfo().noquote() << "captured" << how;
	}

	//! The "current" entry is the project as it is: restoring it is refused and changes nothing.
	void restoringTheCurrentEntryIsRefused()
	{
		const QByteArray before = readBytes(m_project);
		CommandListDialog* dialog = openRevisions();
		QVERIFY(dialog != nullptr);
		QVERIFY(selectRow(dialog, QStringLiteral("live")));
		QVERIFY(press(dialog, QStringLiteral("Restore")));
		QVERIFY2(!dialog->statusText().contains(QStringLiteral("done")), qPrintable(dialog->statusText()));
		QVERIFY(firstTrackMuted());
		QCOMPARE(readBytes(m_project), before);
	}
};

QTEST_MAIN(RevisionsWorkflowTest)
#include "RevisionsWorkflowTest.moc"
