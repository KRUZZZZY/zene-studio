/*
 * ControlCommandsSaveVersionTest.cpp - the agent surface's project.save_version must REFUSE a
 * project whose file name carries a version number that cannot be advanced, and it must do so
 * at once: the name would not change, so the "first free name" loop would look at the same file
 * for ever.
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QAction>
#include <QFile>
#include <QGuiApplication>
#include <QJsonObject>
#include <QList>
#include <QListWidget>
#include <QMenuBar>
#include <QScreen>
#include <QToolTip>

#include <limits>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"
#include "UndoHistoryPanel.h"
#include "VersionedSaveDialog.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QByteArray readBytes(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

//! The File menu's action with this text, found by walking the real menu bar.
QAction* fileMenuAction(const QString& text)
{
	for (QAction* top : getGUI()->mainWindow()->menuBar()->actions())
	{
		if (top->menu() == nullptr) { continue; }
		for (QAction* action : top->menu()->actions())
		{
			if (action->text().remove(QLatin1Char('&')) == text) { return action; }
		}
	}
	return nullptr;
}

//! The newest record is this save_version's, and it declares the file write and the
//! filename change irreversible, naming both files.
void checkSaveVersionTransaction(ControlRegistry* registry, const QString& previous,
	const QString& current)
{
	const ControlRegistry::Transaction* tx = registry->lastTransaction();
	QVERIFY(tx != nullptr);
	QCOMPARE(tx->command, QStringLiteral("project.save_version"));
	QCOMPARE(tx->cls, QStringLiteral("irreversible"));
	QVERIFY2(!tx->reversible, "save_version must not claim to be reversible");
	QCOMPARE(tx->before.value(QStringLiteral("previous_file")).toString(), previous);
	QCOMPARE(tx->before.value(QStringLiteral("file")).toString(), current);
	QVERIFY2(tx->mechanism.contains(QStringLiteral("previous version is untouched")),
		qPrintable(tx->mechanism));
}

//! The project at \a path on disk, ready for the next version to follow it.
void writeStartingProject(Song* song, const QString& path)
{
	QVERIFY2(song->guiSaveProjectAs(path), "the test could not write the project it needs");
	QCOMPARE(song->projectFileName(), path);
	QVERIFY(!readBytes(path).isEmpty());
}

//! Show \a item's own tooltip over the panel - explicitly, at the row, not by hovering
//! (no wall-clock wait) - and capture the whole screen to \a path, so the PNG carries
//! the tooltip text itself, not only the row it belongs to. False when no tooltip is
//! showing or the screen cannot be grabbed.
bool capturePanelWithTooltip(QWidget* panel, QListWidget* list, const QListWidgetItem* item,
	const QString& path)
{
	list->setCurrentItem(const_cast<QListWidgetItem*>(item));
	list->scrollToItem(item);
	QCoreApplication::processEvents();
	const QRect rect = list->visualItemRect(item);
	const QPoint at = list->viewport()->mapToGlobal(rect.bottomLeft()) + QPoint(4, 2);
	QToolTip::showText(at, item->toolTip(), panel);
	QCoreApplication::processEvents();
	if (!QToolTip::isVisible()) { return false; }
	QScreen* screen = QGuiApplication::primaryScreen();
	if (screen == nullptr) { return false; }
	const QPixmap shot = screen->grabWindow(0);
	return !shot.isNull() && shot.save(path, "PNG");
}

} // namespace

class ControlCommandsSaveVersionTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		VersionedSaveDialog::setVersionNumberHook(nullptr);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A project whose name ends in the widest version number: there is no next version to
	//! write, so project.save_version must REFUSE - at once - and leave the file it cannot
	//! replace exactly as it was.
	void refusesWhenTheVersionCannotBeAdvanced()
	{
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		const QString path = m_home.filePath(QStringLiteral("mix-18446744073709551615.mmp"));
		QVERIFY2(song->guiSaveProjectAs(path), "the test could not write the project it needs");
		QCOMPARE(song->projectFileName(), path);
		const QByteArray before = readBytes(path);
		QVERIFY(!before.isEmpty());

		// The version numbers this name answers with, in order. The first one is the widest
		// version number, so the first answer refuses exactly as the digits in the name do.
		// The second one is a small number, so a caller that IGNORES the refusal gets a
		// name that is free and its loop ends: the test is bounded by what the hook says,
		// not by a timer and not by touching the file.
		QList<qulonglong> answers{std::numeric_limits<qulonglong>::max(), 42};
		VersionedSaveDialog::setVersionNumberHook(
			[answers](const QString&, qulonglong& version) mutable {
				if (answers.isEmpty()) { version = 1; return true; }
				version = answers.takeFirst();
				return true;
			});

		const ControlResult result =
			ControlRegistry::instance()->invoke(QStringLiteral("project.save_version"));

		VersionedSaveDialog::setVersionNumberHook(nullptr);

		QVERIFY2(!result.ok, "project.save_version did not refuse a version it cannot advance");
		QVERIFY(result.errorKind == ControlErrorKind::Refused);
		QVERIFY2(result.errorMessage.contains(QStringLiteral("version")),
			qPrintable(result.errorMessage));
		QCOMPARE(readBytes(path), before);
		QCOMPARE(song->projectFileName(), path);
	}

	//! A successful Save as New Version writes a NEW file and makes it the project's file,
	//! and that file write plus filename change cannot be undone. The registry's transaction
	//! record must say so honestly: class `irreversible`, reversible false, the before-state
	//! naming the file it replaced as the project's file and the new one it wrote, and a
	//! mechanism explaining that nothing was overwritten and the previous version stays
	//! untouched on disk. control.undo then refuses typed instead of unwinding an older edit.
	void saveVersionRecordsAnIrreversibleTransaction()
	{
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		const QString path = m_home.filePath(QStringLiteral("versioned-01.mmp"));
		writeStartingProject(song, path);
		const QByteArray before = readBytes(path);

		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		const ControlResult result =
			registry->invoke(QStringLiteral("project.save_version"));
		QVERIFY2(result.ok, qPrintable(result.errorMessage));

		const QString newPath = song->projectFileName();
		QVERIFY(newPath != path);
		QVERIFY(QFile::exists(newPath));
		QCOMPARE(readBytes(path), before);
		checkSaveVersionTransaction(registry, path, newPath);

		const ControlResult undo = registry->invoke(QStringLiteral("control.undo"));
		QVERIFY2(!undo.ok, "control.undo must refuse a save_version");
		QVERIFY(undo.errorKind == ControlErrorKind::Irreversible);
		QVERIFY2(undo.errorMessage.contains(QStringLiteral("project.save_version")),
			qPrintable(undo.errorMessage));
		QVERIFY2(undo.errorMessage.contains(QStringLiteral("previous version is untouched")),
			qPrintable(undo.errorMessage));
		QCOMPARE(song->projectFileName(), newPath);
		QVERIFY(QFile::exists(newPath));
		QCOMPARE(readBytes(path), before);
	}

	//! The same declaration through the entry point a person uses: File > Save as New
	//! Version is triggered as the menu action it is, and the Undo History panel then
	//! lists the save as a step that cannot be undone, its tooltip carrying the mechanism.
	//! With ZENE_SAVE_VERSION_SCREENSHOT set to an absolute PNG path the panel is also
	//! captured there with the row's tooltip actually shown over it (see
	//! capturePanelWithTooltip), for the fix report's screenshot evidence; the
	//! assertions run either way.
	void saveVersionMenuActionRecordsAnIrreversibleTransaction()
	{
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		const QString path = m_home.filePath(QStringLiteral("menu-01.mmp"));
		writeStartingProject(song, path);

		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		QAction* action = fileMenuAction(QStringLiteral("Save as New Version"));
		QVERIFY2(action != nullptr, "the File menu has no Save as New Version action");
		action->trigger();
		QCoreApplication::processEvents();

		const QString newPath = song->projectFileName();
		QVERIFY(newPath != path);
		QVERIFY(QFile::exists(newPath));
		checkSaveVersionTransaction(registry, path, newPath);

		UndoHistoryPanel panel;
		panel.resize(920, 560);
		panel.show();
		QCoreApplication::processEvents();
		QListWidget* list = panel.findChild<QListWidget*>();
		QVERIFY(list != nullptr);
		const QListWidgetItem* explaining = nullptr;
		for (int i = 0; i < list->count(); ++i)
		{
			const QListWidgetItem* item = list->item(i);
			if (item->toolTip().contains(QStringLiteral("previous version is untouched")))
			{
				explaining = item;
			}
		}
		QVERIFY2(explaining != nullptr, "no panel row tooltip explains the irreversible save");
		QVERIFY2(explaining->text().contains(QStringLiteral("cannot be undone")),
			"the explaining row is not marked cannot-be-undone");

		const QByteArray shotPath = qgetenv("ZENE_SAVE_VERSION_SCREENSHOT");
		if (!shotPath.isEmpty())
		{
			QVERIFY2(capturePanelWithTooltip(&panel, list, explaining,
					QString::fromUtf8(shotPath)),
				"the Undo History panel with its tooltip could not be captured");
		}
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ControlCommandsSaveVersionTest)
#include "ControlCommandsSaveVersionTest.moc"
