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
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "CommandListDialog.h"
#include "CommandLists.h"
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
