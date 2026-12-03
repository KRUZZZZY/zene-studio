/*
 * FileDialogRaiseTest.cpp - the picker shows itself on top of the window it belongs to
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

/*! gui-1202: the Run Script picker can appear behind the main window. File > Run Script opens the
 *  product's own FileDialog (src/gui/modals/FileDialog.cpp, through FileDialog::getOpenFileName), and
 *  nothing in it ever asked the window system to put the picker above the window it belongs to: the only
 *  show was the one inside QDialog::exec(). A desktop window manager does that by itself, so the dialog
 *  looked right there; the sweep runs Xvfb with NO window manager, where a window is raised and focused
 *  only because a client asks, and the picker stayed behind the main window until the sweep raised it by
 *  hand (shot 32: the arranger alone; shot 33: the picker, after the raise).
 *
 *  What this harness can hold is the REQUEST, because the offscreen platform it runs on keeps no stacking
 *  order and activates a dialog on its own. FileDialog::showEvent raises and activates the picker as it is
 *  shown and, in a test build, records that in the dynamic property `pickerShowOnTop`; the cases below
 *  drive the product's own entry points - the File > Run Script menu entry and the three static helpers -
 *  and answer the pickers they open. The last state is rendered with the product's own window.screenshot,
 *  so the artifact shows the picker that was on screen and not another window.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QTimer>

#include <functional>

#include "ControlRegistry.h"
#include "Engine.h"
#include "FileDialog.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The dynamic property FileDialog::showEvent sets in a test build when the picker it is showing raised
//! and activated itself (src/gui/modals/FileDialog.cpp). The offscreen platform keeps no stacking order,
//! so this record of the request is the part of "on top" a test can hold.
constexpr auto kShownOnTop = "pickerShowOnTop";

//! What the picker reported while it waited, read outside its modal loop: a QVERIFY that returns early
//! from the answer would leave exec() waiting forever.
struct PickerFacts
{
	QPointer<QFileDialog> picker;   //!< cleared when the picker closes: the facts below outlive it
	bool recorded = false;         //!< the facts below were read while the picker was on screen
	bool shownOnTop = false;       //!< the picker raised and activated itself as it was shown
	bool visible = false;          //!< ... and it was on screen while it waited
	QString shot;                  //!< where window.screenshot wrote the active window, when asked for one
	bool shotIsThePicker = false;  //!< ... and the PNG is the picker's own size, not another window's
};

//! The menu entry that dispatches @a command: every Zene menu entry declares the registered command it
//! runs as the dynamic property "controlCommand" (MainWindow's declares helper). The menus are parented to
//! the window, not to its menu bar, so the whole window is searched.
QAction* menuEntry(const QString& command)
{
	MainWindow* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
	if (window == nullptr) { return nullptr; }
	for (QAction* entry : window->findChildren<QAction*>())
	{
		if (entry->property("controlCommand").toString() == command) { return entry; }
	}
	return nullptr;
}

//! Renders the window the platform names as active - the picker just shown - with the product's own
//! window.screenshot into @a path, and reports the PNG's size. False when the harness asked for no capture.
bool captureActiveWindow(QWidget& picker, const QString& path, QSize& written)
{
	if (path.isEmpty()) { return false; }
	// The picker asks for the keyboard as it is shown (FileDialog::showEvent); let the platform deliver that
	// first, so the window the command names as active is the picker and not the window behind it. Each turn
	// is event delivery, not a wait, and the answer that follows dismisses the picker either way.
	for (int turn = 0; turn < 50 && QApplication::activeWindow() != &picker; ++turn)
	{
		QCoreApplication::processEvents();
	}
	const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
		{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
	if (!taken.ok) { return false; }
	written = QSize(taken.result.value(QStringLiteral("width")).toInt(),
		taken.result.value(QStringLiteral("height")).toInt());
	return QFileInfo(path).size() > 0;
}

/*! Answers the picker the product opens next, and records what it reported while it waited.
 *
 *  The picker is found by its own Show event - the platform is not asked which window is modal - and the
 *  answer repeats on a short timer while it is still on screen, because a dismiss that lands before exec()
 *  starts its own loop is undone by the show exec() performs afterwards. Every repeat is event driven (a
 *  timer tick needs a running loop, and exec()'s is the one that runs), and the bound turns a picker that
 *  never opens into a failed case instead of a hung suite.
 */
class PickerAnswer : public QObject
{
public:
	explicit PickerAnswer(const QString& shot) : m_shot(shot)
	{
		m_timer.setInterval(1);
		connect(&m_timer, &QTimer::timeout, this, &PickerAnswer::tick);
		qApp->installEventFilter(this);
	}
	~PickerAnswer() override { qApp->removeEventFilter(this); }

	//! The person cancels the picker.
	void cancel()
	{
		m_answer = [](QFileDialog& picker) { picker.reject(); };
	}

	//! The person picks @a name, one of the files in the picker's own directory.
	void pick(const QString& name)
	{
		m_answer = [name](QFileDialog& picker)
		{
			picker.selectFile(name);
			// QFileDialog hides accept() as protected; QDialog's public slot is the same call.
			static_cast<QDialog&>(picker).accept();
		};
	}

	PickerFacts facts;

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		auto* picker = qobject_cast<QFileDialog*>(watched);
		if (picker == nullptr || !picker->isWindow() || event->type() != QEvent::Show)
		{
			return QObject::eventFilter(watched, event);
		}
		if (facts.picker == nullptr) { facts.picker = picker; }
		if (!m_timer.isActive()) { m_timer.start(); }
		return QObject::eventFilter(watched, event);
	}

private:
	void tick()
	{
		// Delivering events from here (the capture's activation turn) runs this timer again; the nested tick
		// has nothing to add, and answering twice would act on a picker that is already closing.
		if (m_answering) { return; }
		QFileDialog* picker = facts.picker.data();
		if (picker == nullptr || !picker->isVisible() || ++m_ticks > 2000) { m_timer.stop(); return; }
		m_answering = true;
		if (!facts.recorded) { record(*picker); }
		picker = facts.picker.data();  // the capture turns the loop: the picker may be gone
		if (picker != nullptr && m_answer) { m_answer(*picker); }
		m_answering = false;
		if (picker == nullptr || !picker->isVisible()) { m_timer.stop(); }
	}

	void record(QFileDialog& picker)
	{
		facts.recorded = true;
		facts.shownOnTop = picker.property(kShownOnTop).toBool();
		facts.visible = picker.isVisible();
		QSize written;
		if (captureActiveWindow(picker, m_shot, written))
		{
			facts.shot = m_shot;
			facts.shotIsThePicker = (written == picker.size());
		}
	}

	QString m_shot;
	std::function<void(QFileDialog&)> m_answer;
	QTimer m_timer;
	int m_ticks = 0;
	bool m_answering = false;
};

} // namespace

/*! The regression holds the contract the finding names - the picker raises and activates itself as it is
 *  shown, before it takes over - on every entry point into FileDialog, and the last state is captured for a
 *  person to look at. Stacking itself belongs to the window manager; see the note at the top.
 */
class FileDialogRaiseTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		Engine::getSong()->setLoadOnLaunch(false);
		MainWindow* window = getGUI()->mainWindow();
		QVERIFY(window != nullptr);
		window->show();
		window->activateWindow();
		m_shots = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (!m_shots.isEmpty()) { QVERIFY(QDir().mkpath(m_shots)); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The reported case: File > Run Script opens the picker, and the picker puts itself on top of the
	//! window the menu closed back to. The capture is of the active window, i.e. of that picker.
	void theRunScriptPickerShowsItselfOnTop()
	{
		QAction* entry = menuEntry(QStringLiteral("script.run"));
		QVERIFY2(entry != nullptr, "no menu entry carries script.run");
		const QString shot = m_shots.isEmpty() ? QString() : m_shots + QStringLiteral("/run-script-picker.png");
		PickerAnswer answer(shot);
		answer.cancel();
		entry->trigger();  // the menu entry itself, not the script.run command behind it
		QVERIFY2(answer.facts.recorded, "the Run Script entry opened no picker");
		QVERIFY2(answer.facts.visible, "the picker was not on screen while it waited");
		QVERIFY2(answer.facts.shownOnTop,
			"the picker was shown without raising or activating itself: it can open behind the main window");
		if (!m_shots.isEmpty())
		{
			QVERIFY2(answer.facts.shot == shot, "window.screenshot wrote no PNG");
			QVERIFY2(answer.facts.shotIsThePicker, "window.screenshot rendered another window than the picker");
		}
	}

	//! The other three ways into FileDialog: a straight getOpenFileName, the folder picker, and the audio
	//! picker the sample editor and waveform loading use. Each is the same show, so each asks for the same.
	void theStaticEntryPointsShowTheirPickerOnTop_data()
	{
		QTest::addColumn<QString>("entry");
		QTest::newRow("FileDialog::getOpenFileName") << QStringLiteral("open");
		QTest::newRow("FileDialog::getExistingDirectory") << QStringLiteral("directory");
		QTest::newRow("FileDialog::openAudioFile") << QStringLiteral("audio");
	}

	void theStaticEntryPointsShowTheirPickerOnTop()
	{
		QFETCH(QString, entry);
		PickerAnswer answer{QString()};
		answer.cancel();
		QString picked;
		MainWindow* window = getGUI()->mainWindow();
		if (entry == QLatin1String("open")) { picked = FileDialog::getOpenFileName(window, QStringLiteral("Open"), m_home.path()); }
		else if (entry == QLatin1String("directory")) { picked = FileDialog::getExistingDirectory(window, QStringLiteral("Pick a folder"), m_home.path()); }
		else { picked = FileDialog::openAudioFile(); }
		QVERIFY2(answer.facts.recorded, "the entry point opened no picker");
		QVERIFY2(picked.isEmpty(), "a cancelled picker answered a path");
		QVERIFY2(answer.facts.shownOnTop, "this entry point's picker was shown without raising or activating itself");
	}

	//! No collateral damage: the picker still returns the file the person chose, and the cancel path still
	//! answers nothing.
	void answeringThePickerStillReturnsWhatItPicked()
	{
		const QString script = m_home.filePath(QStringLiteral("pick-me.lua"));
		QFile file(script);
		QVERIFY(file.open(QIODevice::WriteOnly));
		QCOMPARE(file.write("-- gui-1202\n"), qint64(12));
		file.close();
		const QString name = QFileInfo(script).fileName();
		PickerAnswer answer{QString()};
		answer.pick(name);
		const QString picked = FileDialog::getOpenFileName(getGUI()->mainWindow(), QStringLiteral("Run Lua Script"),
			QFileInfo(script).absolutePath(), QStringLiteral("Lua scripts (*.lua)"));
		QVERIFY2(answer.facts.recorded, "the picker was never opened");
		QVERIFY2(answer.facts.shownOnTop, "the picker was shown without raising or activating itself");
		QCOMPARE(QFileInfo(picked).fileName(), name);
		QCOMPARE(QFileInfo(picked).absolutePath(), QFileInfo(script).absolutePath());
	}

private:
	QTemporaryDir m_home;
	QString m_shots;
};

QTEST_MAIN(FileDialogRaiseTest)
#include "FileDialogRaiseTest.moc"
