/*
 * NewProjectPromptTest.cpp - File > New / Open on an untouched new project asks nothing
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

/*! gui-1129 B17. The REAL main window is built; the header's "Create new project" and "Open existing
 *  project" buttons are CLICKED, the way a person does, on a project nobody has edited. Those
 *  buttons run MainWindow::mayChangeProject, which opens a modal "Project not saved" question when
 *  Song::isModified() is true. The test watches for modal windows while the click is handled: a
 *  watcher timer runs inside the dialog's own event loop, records and screenshots the window, and
 *  closes it (so a regression fails instead of hanging). Nothing here sleeps or races: the watcher
 *  only fires when a modal loop is already running, and the outcome asserted is which window
 *  (if any) the click opened.
 *
 *  Set ZENE_B17_SHOT_DIR to keep the PNGs. */

#include <QtTest>

#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! What the watcher found while a click was being handled.
struct ModalSeen
{
	QString className;
	QString text;
};

QString shotPath(const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_B17_SHOT_DIR");
	if (dir.isEmpty()) { return QString(); }
	QDir().mkpath(dir);
	return QDir(dir).filePath(name + QStringLiteral(".png"));
}

void saveShot(QWidget* widget, const QString& name)
{
	const QString path = shotPath(name);
	if (!path.isEmpty() && widget != nullptr) { widget->grab().save(path, "PNG"); }
}

} // namespace

class NewProjectPromptTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void newOnAnUntouchedNewProjectAsksNothing()
	{
		for (int round = 1; round <= 2; ++round)
		{
			freshProject();
			const QString shot = QStringLiteral("new-click-%1").arg(round);
			const QList<ModalSeen> seen = clickWatching(QStringLiteral("project.new"), shot);
			QVERIFY2(seen.isEmpty(), qPrintable(describe(seen)));
			saveShot(getGUI()->mainWindow(), shot + QStringLiteral("-result"));
			QVERIFY(!Engine::getSong()->isModified());
		}
	}

	void openOnAnUntouchedNewProjectAsksNothingBeforeTheFileDialog()
	{
		for (int round = 1; round <= 2; ++round)
		{
			freshProject();
			const QList<ModalSeen> seen = clickWatching(QStringLiteral("project.open"),
				QStringLiteral("open-click-%1").arg(round));
			QVERIFY2(!sawUnsavedQuestion(seen), qPrintable(describe(seen)));
		}
	}

	void anEditedProjectStillAsks()
	{
		freshProject();
		Engine::getSong()->setModified();
		const QList<ModalSeen> seen = clickWatching(QStringLiteral("project.new"), QStringLiteral("edited-new-click"));
		QVERIFY2(sawUnsavedQuestion(seen), qPrintable(describe(seen)));
		QVERIFY(Engine::getSong()->isModified());  // the question was dismissed: nothing was replaced
	}

private:
	//! project.new through the registry, then the posted events that build the track views, as the
	//! event loop does for a person.
	void freshProject()
	{
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("project.new"), {}).ok);
		QCoreApplication::sendPostedEvents(nullptr, 0);
		QCoreApplication::processEvents();
	}

	QToolButton* headerButton(const QString& command) const
	{
		for (QToolButton* button : getGUI()->mainWindow()->findChildren<QToolButton*>())
		{
			if (button->property("controlCommand").toString() == command) { return button; }
		}
		return nullptr;
	}

	//! Clicks the header button for \a command; every modal window that opens while the click is
	//! handled is recorded, screenshotted as \a shot, and closed.
	QList<ModalSeen> clickWatching(const QString& command, const QString& shot)
	{
		QToolButton* button = headerButton(command);
		if (button == nullptr) { QTest::qFail(qPrintable(command + " button missing"), __FILE__, __LINE__); return {}; }
		QList<ModalSeen> seen;
		QTimer watcher;
		watcher.setInterval(0);
		connect(&watcher, &QTimer::timeout, this, [&seen, shot] { watchOnce(&seen, shot); });
		watcher.start();
		button->click();
		watcher.stop();
		return seen;
	}

	static void watchOnce(QList<ModalSeen>* seen, const QString& shot)
	{
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr) { return; }
		ModalSeen found{QString::fromLatin1(modal->metaObject()->className()), QString()};
		if (auto* box = qobject_cast<QMessageBox*>(modal)) { found.text = box->text(); }
		seen->append(found);
		saveShot(modal, shot + QStringLiteral("-dialog"));
		modal->close();
	}

	static bool sawUnsavedQuestion(const QList<ModalSeen>& seen)
	{
		for (const ModalSeen& one : seen)
		{
			if (one.text.contains(QStringLiteral("modified since last saving"))) { return true; }
		}
		return false;
	}

	static QString describe(const QList<ModalSeen>& seen)
	{
		QStringList parts;
		for (const ModalSeen& one : seen) { parts << one.className + QStringLiteral(": ") + one.text; }
		return QStringLiteral("modal windows opened: [%1]").arg(parts.join(QStringLiteral("; ")));
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(NewProjectPromptTest)

#include "NewProjectPromptTest.moc"
