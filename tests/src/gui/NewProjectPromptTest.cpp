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
#include <QFileDialog>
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
#include "Track.h"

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

	//! gui-1202: File > Open over unsaved work, answered Discard and then a file, followed by ONE
	//! Ctrl+Z as a key (not the command). The prompt and the file dialog are modal windows; once both
	//! are gone the main window must be the active one again, or the application-wide Undo shortcut
	//! has no window to arrive in and the displaced session does not come back.
	void ctrlZAfterOpeningOverUnsavedWorkRestoresTheSession()
	{
		const QString baseline = m_home.filePath(QStringLiteral("baseline.mmp"));
		QVERIFY(prepareUnsavedSession(baseline));
		MainWindow* window = getGUI()->mainWindow();

		openAnswering(baseline);
		QVERIFY(trackNames().contains(QStringLiteral("baseline")));
		QVERIFY2(!trackNames().contains(QStringLiteral("unsaved-extra")), "the open did not replace the unsaved session");
		QVERIFY2(QApplication::activeWindow() == window,
			qPrintable(QStringLiteral("after Open the active window is %1, not the main window, so Ctrl+Z goes nowhere")
				.arg(windowName(QApplication::activeWindow()))));

		QWindow* focus = QGuiApplication::focusWindow();
		QVERIFY2(focus != nullptr, "no window has keyboard focus after Open, so Ctrl+Z goes nowhere");
		QTest::keyClick(focus, Qt::Key_Z, Qt::ControlModifier);
		QCoreApplication::processEvents();
		QVERIFY2(trackNames().contains(QStringLiteral("unsaved-extra")),
			qPrintable(QStringLiteral("Ctrl+Z did not restore the unsaved session: ") + trackNames().join(QLatin1Char(','))));
		saveRestoredShot();
	}

private:
	static QString windowName(const QWidget* widget)
	{
		return widget != nullptr ? QString::fromLatin1(widget->metaObject()->className()) : QStringLiteral("none");
	}

	//! A saved project (one sample track) at \a baseline with an unsaved second track on top, the main
	//! window shown and active. The project is cleared first: the stock instruments name plug-ins this
	//! build may not have, and a missing plug-in raises a notice window of its own.
	bool prepareUnsavedSession(const QString& baseline)
	{
		Engine::getSong()->clearProject();
		QCoreApplication::sendPostedEvents(nullptr, 0);
		QCoreApplication::processEvents();
		const bool saved = addTrack(QStringLiteral("baseline")) && ControlRegistry::instance()->invoke(
			QStringLiteral("project.save"), {{QStringLiteral("path"), baseline}}).ok;
		if (!saved || !addTrack(QStringLiteral("unsaved-extra")) || !Engine::getSong()->isModified()) { return false; }
		MainWindow* window = getGUI()->mainWindow();
		window->show();  // a person has the main window up; the offscreen run only shows it on request
		window->activateWindow();
		return QTest::qWaitForWindowActive(window);
	}

	//! Optional (ZENE_TEST_SHOT_RESTORED): the product's own window.screenshot of the restored session.
	void saveRestoredShot() const
	{
		const QString shot = qEnvironmentVariable("ZENE_TEST_SHOT_RESTORED");
		if (shot.isEmpty()) { return; }
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), shot}}).ok);
	}

	bool addTrack(const QString& name) const
	{
		return ControlRegistry::instance()->invoke(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("sample")}, {QStringLiteral("name"), name}}).ok;
	}

	static QStringList trackNames()
	{
		QStringList names;
		for (const Track* track : Engine::getSong()->tracks()) { names << track->name(); }
		return names;
	}

	//! Clicks the header's Open button; the unsaved-work question is answered Discard and the file
	//! dialog is given \a file, each from a timer that only fires inside that modal window's own loop.
	void openAnswering(const QString& file)
	{
		QToolButton* button = headerButton(QStringLiteral("project.open"));
		if (button == nullptr) { QTest::qFail("open button missing", __FILE__, __LINE__); return; }
		QTimer answerer;
		answerer.setInterval(0);
		connect(&answerer, &QTimer::timeout, this, [file] { answerOnce(file); });
		answerer.start();
		button->click();
		answerer.stop();
		QCoreApplication::sendPostedEvents(nullptr, 0);
		QCoreApplication::processEvents();
	}

	static void answerOnce(const QString& file)
	{
		QWidget* modal = QApplication::activeModalWidget();
		if (modal == nullptr) { return; }
		if (auto* box = qobject_cast<QMessageBox*>(modal)) { box->done(QMessageBox::Discard); return; }
		if (auto* dialog = qobject_cast<QFileDialog*>(modal))
		{
			dialog->selectFile(file);
			static_cast<QDialog*>(dialog)->done(QDialog::Accepted);  // QFileDialog::done is protected; QDialog's is public
			return;
		}
		modal->close();
	}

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
