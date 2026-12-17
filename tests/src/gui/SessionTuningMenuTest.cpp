/*
 * SessionTuningMenuTest.cpp - Edit > Session Tuning loads a Scala scale and resets to 12-TET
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

/*! A 3-degree just scale written to a throwaway file: Load Scala Scale... (a cancelled pick loads
 *  nothing) activates the session table with that scale and the line names it; Reset to 12-TET turns
 *  it off again; Publish as MTS-ESP Master is offered exactly when the library is present.
 *
 *  cluster gui-1129: a load that is REFUSED used to leave nothing. The picker closed, the previous
 *  scale stayed (correctly), and the menu said its name again - and because this process is
 *  unattended (isUnattendedRun(), offscreen) no message box could say why. The refusal is now said
 *  in the main window's status bar, where it can be read, as ControlCommandsShell says its own
 *  refusals. Held here: the reason the registry gives is the reason the window shows, the scale
 *  that was active stays active, and a load that works still says nothing.
 *
 *  cluster gui-1201: the status bar was the ONLY place a refusal was said, so the warning dialog the
 *  use describes never appeared (and a status bar elides a long reason). Every refusal now also raises
 *  the window's warning box - shown, never exec()'ed, so an agent instance cannot wait on a click - and
 *  a load that works still raises nothing. Held here: the box carries the registry's own reason, it is
 *  the active window an agent's screenshot names, and the sibling entry raises its own.
 *
 *  cluster gui-1202: the status bar said "Could not run mts.load_scale: '<path>' does not look like a
 *  .scl file (...)" - the control command's own id, then a path and a parser's sentence, which is
 *  wider than the window, so the line was clipped and still said nothing a person could do. Held
 *  here: the status line names the entry in words ("Could not load the Scala scale"), never the
 *  command id and never the file's path, offers the way forward in one short sentence, and the
 *  warning box carries that same way forward under the registry's full reason. */


#include <QtTest>

#include <QAction>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QStatusBar>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SessionTuningMenu.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! One status line. Past it the bar draws the sentence wider than the label that holds it and the
//! end is cut off, which is what the finding saw: the old text carried a control id, a path and a
//! parser's detail. A short sentence with the way forward fits (gui-1202).
constexpr int kOneStatusLine = 120;

QJsonObject tuning()
{
	return ControlRegistry::instance()->invoke(QStringLiteral("mts.get_state"), QJsonObject{}).result;
}

QAction* item(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! A Session Tuning entry, found through the command it declares (not by its label).
QAction* entryFor(QMenu* menu, const QString& command)
{
	for (QAction* action : menu->actions())
	{
		if (action->data().toString() == command) { return action; }
	}
	return nullptr;
}

//! Edit > Session Tuning as the product builds it, or nullptr when the build has no such menu.
QMenu* sessionTuningMenu()
{
	const QList<QAction*> menus = getGUI()->mainWindow()->menuBar()->actions();
	for (QAction* top : menus)
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		for (QAction* entry : menu->actions())
		{
			QMenu* submenu = entry->menu();
			if (submenu != nullptr && entryFor(submenu, QStringLiteral("mts.load_scale")) != nullptr) { return submenu; }
		}
	}
	return nullptr;
}

//! @a text written to @a name in the throwaway home; empty when the file could not be written.
QString written(const QTemporaryDir& home, const QString& name, const QByteArray& text)
{
	const QString path = home.filePath(name);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) { return QString(); }
	file.write(text);
	return path;
}

//! The menu entry @a label with @a path picked, triggered - the way a person opening the submenu and
//! choosing the file runs it. False when the build has no such entry.
bool triggerLoad(QMenu* menu, const QString& label, const QString& path)
{
	setSessionTuningPicker([path](const QString&) { return path; });
	QAction* entry = item(menu, label);
	if (entry == nullptr) { return false; }
	entry->trigger();
	return true;
}

//! The warning box the product raised for a refusal whose reason is @a reason, or nullptr. Found by the
//! name the product gives it, so a box another case left open cannot stand in for this one.
QMessageBox* refusalBox(MainWindow* window, const QString& reason)
{
	const QList<QMessageBox*> boxes = window->findChildren<QMessageBox*>();
	for (QMessageBox* box : boxes)
	{
		if (box->objectName() == QStringLiteral("sessionTuningRefusal") && box->text() == reason) { return box; }
	}
	return nullptr;
}

//! Close @a box and let Qt delete it (Qt::WA_DeleteOnClose deletes through the event loop), so the next
//! case starts from the window it expects.
void dismiss(QMessageBox* box)
{
	if (box == nullptr) { return; }
	box->close();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

//! new-p17-169: forces the test build's MTS-ESP presence probe (the LMMS_TESTING env override in
//! SessionTuning::mtsEspLibraryPresent) to "present" for its scope, so the master entry is offered on a
//! box with no libMTS.so; the previous environment comes back on destruction, early returns included.
struct ForcedMtsEspPresence
{
	ForcedMtsEspPresence()
		: m_hadValue(qEnvironmentVariableIsSet("ZENE_TEST_MTS_ESP_PRESENT"))
		, m_value(qgetenv("ZENE_TEST_MTS_ESP_PRESENT"))
	{
		qputenv("ZENE_TEST_MTS_ESP_PRESENT", "1");
	}
	~ForcedMtsEspPresence()
	{
		if (m_hadValue) { qputenv("ZENE_TEST_MTS_ESP_PRESENT", m_value); }
		else { qunsetenv("ZENE_TEST_MTS_ESP_PRESENT"); }
	}
	ForcedMtsEspPresence(const ForcedMtsEspPresence&) = delete;
	ForcedMtsEspPresence& operator=(const ForcedMtsEspPresence&) = delete;
	bool m_hadValue;
	QByteArray m_value;
};

//! A session table with one unmapped key (60 = 0 Hz): MTS-ESP's master table wants 128 live frequencies,
//! so it cannot be published. True when the registry took it.
bool installHoledTable()
{
	QJsonArray frequencies;
	for (int key = 0; key < 128; ++key) { frequencies.append(key == 60 ? 0.0 : 440.0); }
	return ControlRegistry::instance()->invoke(QStringLiteral("mts.set_tuning"),
		{{QStringLiteral("frequencies"), frequencies}, {QStringLiteral("source"), QStringLiteral("holed fixture")}}).ok;
}

} // namespace

class SessionTuningMenuTest : public QObject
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
		ControlRegistry::instance()->invoke(QStringLiteral("mts.reset"), QJsonObject{});
		setSessionTuningPicker({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aScaleIsLoadedAndResetFromTheMenu()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString scl = dir.filePath(QStringLiteral("ji3.scl"));
		{
			QFile file(scl);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
			file.write("! ji3.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		}
		QMenu parent;
		QMenu* menu = addSessionTuningMenu(&parent);
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("12-TET (no session table)"));

		setSessionTuningPicker([](const QString&) { return QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		QVERIFY(!tuning().value(QStringLiteral("active")).toBool());

		setSessionTuningPicker([scl](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? scl : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		QVERIFY(tuning().value(QStringLiteral("active")).toBool());
		// The line carries the scale's own description line, as mts.get_state reports it.
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));

		item(menu, QStringLiteral("Reset to 12-TET"))->trigger();
		QVERIFY(!tuning().value(QStringLiteral("active")).toBool());
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("12-TET (no session table)"));

		QAction* master = item(menu, QStringLiteral("Publish as MTS-ESP Master"));
		QVERIFY(master != nullptr);
		QCOMPARE(master->isEnabled(), tuning().value(QStringLiteral("mts_library")).toString() == QStringLiteral("present"));
	}

	//! gui-1129: the finding's own fixture - a count of 5 over two interval lines. The load is
	//! refused, the previous scale stays active, and the window says the reason it was refused.
	//! gui-1202: it says it in words - the entry's name and the way forward - instead of the control
	//! command's id and the refused file's path, which ran past the window and were clipped.
	void aRefusedScaleLoadIsSaidInTheStatusBar()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString ji = written(m_home, QStringLiteral("ji3.scl"),
			"! ji3.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		QVERIFY(!ji.isEmpty());
		QVERIFY(loadThrough(menu, ji));
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));

		const QString broken = written(m_home, QStringLiteral("broken.scl"),
			"! broken.scl\n!\nan invalid scale: the count says 5 but there are 2 lines\n 5\n!\n 100.0\n not-a-number\n");
		QVERIFY(!broken.isEmpty());
		// What the registry answers for that file, so the window is held to the SAME reason.
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		setSessionTuningPicker([broken](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? broken : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();

		const QString message = window->statusBar()->currentMessage();
		// gui-1202: the entry's own name, in words. `mts.load_scale` is the registry's id; a person
		// reading the window has no use for it, and it was the head of the clipped line.
		QVERIFY2(message.startsWith(QStringLiteral("Could not load the Scala scale")), qPrintable(message));
		QVERIFY2(!message.contains(QStringLiteral("mts.")), qPrintable(message));
		// The path and the parser's sentence are the box's job: in the status bar they are what pushed
		// the line past the window.
		QVERIFY2(!message.contains(broken), qPrintable(message));
		// The way forward, and what the refusal left alone.
		QVERIFY2(message.contains(QStringLiteral(".scl")), qPrintable(message));
		QVERIFY2(message.contains(QStringLiteral("unchanged")), qPrintable(message));
		QVERIFY2(message.size() <= kOneStatusLine, qPrintable(message));
		// Refused, not half-applied: the scale that was active is still the one the line names.
		QVERIFY(tuning().value(QStringLiteral("active")).toBool());
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));
		// Evidence on request (the review screenshot): the window as the refusal left it.
		const QByteArray shot = qgetenv("SESSION_TUNING_MENU_SHOT");
		if (!shot.isEmpty()) { QVERIFY(window->grab().save(QString::fromLocal8Bit(shot))); }
	}

	//! The sibling entry: Load Keymap... goes through the same run() and is said the same way - its own
	//! name, no `mts.` id, no path, and a way forward that names the file kind it wants (gui-1202).
	void aRefusedKeymapLoadIsSaidTheSameWay()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString broken = written(m_home, QStringLiteral("broken.kbm"), "! broken.kbm\n0\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_keymap"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		setSessionTuningPicker([broken](const QString& filter) { return filter.contains(QStringLiteral("kbm")) ? broken : QString(); });
		item(menu, QStringLiteral("Load Keymap..."))->trigger();

		const QString message = window->statusBar()->currentMessage();
		QVERIFY2(message.startsWith(QStringLiteral("Could not load the keymap")), qPrintable(message));
		QVERIFY2(!message.contains(QStringLiteral("mts.")), qPrintable(message));
		QVERIFY2(!message.contains(broken), qPrintable(message));
		QVERIFY2(message.contains(QStringLiteral(".kbm")), qPrintable(message));
		QVERIFY2(message.contains(QStringLiteral("unchanged")), qPrintable(message));
		QVERIFY2(message.size() <= kOneStatusLine, qPrintable(message));
	}

	//! The path that works stays quiet: no failure is claimed over a load that loaded.
	void aLoadThatWorksSaysNothingInTheStatusBar()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString just = written(m_home, QStringLiteral("just.scl"),
			"! just.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		QVERIFY(!just.isEmpty());

		MainWindow* window = getGUI()->mainWindow();
		window->statusBar()->clearMessage();
		QVERIFY(loadThrough(menu, just));

		const QString message = window->statusBar()->currentMessage();
		QVERIFY2(message.isEmpty(), qPrintable(message));
		QCOMPARE(menu->actions().first()->text(), QStringLiteral("Scale: 3-note just scale"));
	}

	//! gui-1201: the refusal is also a warning DIALOG, the box the use describes - not only a status bar
	//! that elides a long reason - and nothing waits on it: Qt::NonModal and shown, never exec(), so an
	//! agent instance keeps answering while it is up.
	void aRefusedScaleLoadRaisesANonModalWarning()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString broken = written(m_home, QStringLiteral("warn.scl"),
			"! warn.scl\n!\nan invalid scale: the count says 5 but there are 2 lines\n 5\n!\n 100.0\n not-a-number\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		QVERIFY(triggerLoad(menu, QStringLiteral("Load Scala Scale..."), broken));
		QMessageBox* box = refusalBox(getGUI()->mainWindow(), refused.errorMessage);
		QVERIFY2(box != nullptr, "no warning box: the reason is only in the status bar");
		QVERIFY2(box->isVisible(), "the warning box was built but never shown");
		QVERIFY2(!box->isModal(), "a modal refusal is a wait on a click that never comes");
		// QVERIFY on the enum, as MissingDevicesPreserveTest does: no Qt 5 QCOMPARE overload for it.
		QVERIFY2(box->windowModality() == Qt::NonModal, "a modal refusal is a wait on a click that never comes");
		dismiss(box);
	}

	//! The sibling entry, the same run(): Load Keymap... raises its own box, with its own reason.
	void aRefusedKeymapLoadRaisesItsOwnWarning()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString broken = written(m_home, QStringLiteral("warn.kbm"), "! warn.kbm\n0\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_keymap"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		QVERIFY(triggerLoad(menu, QStringLiteral("Load Keymap..."), broken));
		QMessageBox* box = refusalBox(getGUI()->mainWindow(), refused.errorMessage);
		QVERIFY2(box != nullptr, "the keymap refusal raised no warning box");
		QVERIFY2(!box->isModal(), "a modal refusal is a wait on a click that never comes");
		dismiss(box);
	}

	//! gui-1202: the box says what to do about it, not only what went wrong. The registry's reason is
	//! the parser's sentence about the file ("does not look like a .scl file"); the informative line
	//! under it is the way forward a person needs, and it names the file kind to pick instead.
	void theRefusalBoxSaysWhatToDoNext()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const QString broken = written(m_home, QStringLiteral("forward.scl"),
			"! forward.scl\n!\nan invalid scale: the count says 5 but there are 2 lines\n 5\n!\n 100.0\n not-a-number\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		QVERIFY(triggerLoad(menu, QStringLiteral("Load Scala Scale..."), broken));
		QMessageBox* box = refusalBox(getGUI()->mainWindow(), refused.errorMessage);
		QVERIFY2(box != nullptr, "the refusal raised no warning box");
		// The reason alone is the parser talking; the way forward is what makes the box actionable.
		QVERIFY2(!box->text().contains(QStringLiteral("mts.")), qPrintable(box->text()));
		const QString forward = box->informativeText();
		QVERIFY2(forward.contains(QStringLiteral(".scl")), qPrintable(forward));
		QVERIFY2(forward.contains(QStringLiteral("unchanged")), qPrintable(forward));
		dismiss(box);
	}

	//! Exhaustion: a second refusal while the first box is still up raises its own box, and the window
	//! keeps answering - nothing is parked in a dialog's nested loop.
	void repeatedRefusalsLeaveTheWindowAnswering()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		MainWindow* window = getGUI()->mainWindow();
		const int before = window->findChildren<QMessageBox*>().size();
		QVERIFY(refuseThrough(menu, QStringLiteral("twice-a.scl")));
		QVERIFY(refuseThrough(menu, QStringLiteral("twice-b.scl")));
		QCOMPARE(window->findChildren<QMessageBox*>().size(), before + 2);
		QVERIFY2(ControlRegistry::instance()->invoke(QStringLiteral("mts.get_state"), QJsonObject{}).ok,
			"the window stopped answering while the boxes were up");
		dismissAll(window);
	}

	//! The path that works raises nothing: no failure is claimed over a load that loaded.
	void aLoadThatWorksRaisesNoWarning()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		MainWindow* window = getGUI()->mainWindow();
		const int before = window->findChildren<QMessageBox*>().size();
		const QString just = written(m_home, QStringLiteral("quiet.scl"),
			"! quiet.scl\n3-note just scale\n3\n1/1\n5/4\n3/2\n");
		QVERIFY(!just.isEmpty());
		QVERIFY(triggerLoad(menu, QStringLiteral("Load Scala Scale..."), just));
		QVERIFY(tuning().value(QStringLiteral("active")).toBool());
		QCOMPARE(window->findChildren<QMessageBox*>().size(), before);
	}

	//! The evidence a review reads: the box the refusal raised, rendered as the window it is - a dialog
	//! that paints, not an object nobody sees. Writes the PNG when SESSION_TUNING_NOTICE_SHOT names a path.
	void theRefusalBoxIsARenderedWindow()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		MainWindow* window = getGUI()->mainWindow();
		window->show();
		const QString broken = written(m_home, QStringLiteral("shot.scl"),
			"! shot.scl\n!\nan invalid scale: the count says 5 but there is 1 line\n 5\n!\n 100.0\n");
		QVERIFY(!broken.isEmpty());
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), broken}});
		QVERIFY2(!refused.ok, "the fixture loaded, so this test would hold nothing");

		QVERIFY(triggerLoad(menu, QStringLiteral("Load Scala Scale..."), broken));
		QMessageBox* box = refusalBox(window, refused.errorMessage);
		QVERIFY2(box != nullptr, "the refusal raised no warning box");
		QVERIFY2(captureNotice(box), "the refusal box could not be rendered");
		dismiss(box);
	}

	//! new-p17-169: arming the master over a table with unmapped keys is refused with the registry's
	//! reason (it names the unmapped keys); the way-forward line under it must not blame a missing
	//! library, which is installed here (presence forced), but offer both causes. Driven through the
	//! menu's own entry; writes the PNG when SESSION_TUNING_MASTER_SHOT names a path.
	void aRefusedMasterOverUnmappedKeysSaysAReasonNeutralWayForward()
	{
		QMenu* menu = sessionTuningMenu();
		QVERIFY2(menu != nullptr, "no Edit > Session Tuning menu in this build");
		const ForcedMtsEspPresence present;
		QVERIFY(installHoledTable());
		QAction* master = entryFor(menu, QStringLiteral("mts.master_set"));
		QVERIFY2(master != nullptr, "no Publish as MTS-ESP Master entry");
		emit menu->aboutToShow(); // opening the submenu re-reads the library state
		QVERIFY2(master->isEnabled(), "the master entry is not offered with the library present");
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.master_set"), {{QStringLiteral("enabled"), true}});
		QVERIFY2(!refused.ok && refused.errorMessage.contains(QStringLiteral("unmapped")), qPrintable(refused.errorMessage));

		master->trigger();
		QMessageBox* box = refusalBox(getGUI()->mainWindow(), refused.errorMessage);
		QVERIFY2(box != nullptr, "the refused master raised no warning box");
		const QString forward = box->informativeText();
		QVERIFY2(forward.contains(QStringLiteral("unmapped keys")), qPrintable(forward));
		QVERIFY2(forward.contains(QStringLiteral("12-TET")), qPrintable(forward));
		QVERIFY2(forward.contains(QStringLiteral("MTS-ESP library")), qPrintable(forward));
		QVERIFY2(!master->isChecked() && !tuning().value(QStringLiteral("mts_master")).toBool(),
			"a refused arm left the master claiming publication");
		QVERIFY2(captureNotice(box, "SESSION_TUNING_MASTER_SHOT"), "the refusal box could not be rendered");
		dismiss(box);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("mts.reset"), QJsonObject{}).ok);
	}

private:
	//! A load of a file that is not a .scl, named @a name and driven through the menu: true when a box
	//! carrying the registry's own reason for that file is up.
	bool refuseThrough(QMenu* menu, const QString& name)
	{
		const QString path = written(m_home, name, "! not a scale\n!\nan invalid scale\n 5\n!\n 100.0\n");
		if (path.isEmpty()) { return false; }
		const ControlResult refused = ControlRegistry::instance()->invoke(
			QStringLiteral("mts.load_scale"), {{QStringLiteral("path"), path}});
		if (refused.ok || !triggerLoad(menu, QStringLiteral("Load Scala Scale..."), path)) { return false; }
		return refusalBox(getGUI()->mainWindow(), refused.errorMessage) != nullptr;
	}

	//! Close every box the window holds and let Qt delete them, so the next case starts clean.
	void dismissAll(MainWindow* window)
	{
		for (QMessageBox* box : window->findChildren<QMessageBox*>()) { box->close(); }
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

	//! Save @a box as the PNG SESSION_TUNING_NOTICE_SHOT names - the rendering a review reads - and hold it
	//! to a painted image of the box's own size. No variable named, nothing to write: true, nothing done.
	bool captureNotice(QMessageBox* box, const char* variable = "SESSION_TUNING_NOTICE_SHOT")
	{
		const QString path = QString::fromLocal8Bit(qgetenv(variable));
		if (path.isEmpty()) { return true; }
		const QPixmap image = box->grab();
		return !image.isNull() && image.width() == box->width() && image.save(path, "PNG");
	}

	//! Load Scala Scale... with @a path picked; true when the session table took the scale.
	bool loadThrough(QMenu* menu, const QString& path)
	{
		setSessionTuningPicker([path](const QString& filter) { return filter.contains(QStringLiteral("scl")) ? path : QString(); });
		item(menu, QStringLiteral("Load Scala Scale..."))->trigger();
		return tuning().value(QStringLiteral("active")).toBool();
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(SessionTuningMenuTest)
#include "SessionTuningMenuTest.moc"
