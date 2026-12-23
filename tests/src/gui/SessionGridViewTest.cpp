/*
 * SessionGridViewTest.cpp - R5.3: the clip-launch grid, driven like a person drives it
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

/*! The plan's acceptance for R5.3: launch, stop and scene-launch FROM THE GRID produce the
 *  socket-visible state the commands produce - the engine's own per-column reading in
 *  session.get_state - and every cell is focusable and announced. The engine is the real
 *  one (Engine::init(true) runs the Dummy device), so a launch here is a real launch.
 */

#include <QtTest>

#include <QCoreApplication>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPointer>
#include <QApplication>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QUrl>

#include <tuple>
#include <utility>
#include <vector>

#include "AccessibleWidgets.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "CommandForm.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "MenuTestSupport.h"
#include "SessionAnnouncements.h"
#include "SessionGridCells.h"
#include "SessionGridMenus.h"
#include "SessionGridView.h"
#include "SessionScheduler.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! QDragMoveEvent/QDragEnterEvent position: QPointF on Qt >= 6.12, QPoint on Qt 5.15 - 6.11 (cluster new-p9-420).
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
using DragPos = QPointF;
#else
using DragPos = QPoint;
#endif

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The scene the engine reports column @a track on, or -1 when it is idle.
int playingScene(int track)
{
	for (const QJsonValue& value : run(QStringLiteral("session.get_state")).result
			.value(QStringLiteral("columns")).toArray())
	{
		const QJsonObject column = value.toObject();
		if (column.value(QStringLiteral("track")).toInt() == track
			&& column.value(QStringLiteral("phase")).toString() == QLatin1String("playing"))
		{
			return column.value(QStringLiteral("scene")).toInt();
		}
	}
	return -1;
}

QJsonObject slotState(int track, int scene)
{
	for (const QJsonValue& value : run(QStringLiteral("session.get_state")).result.value(QStringLiteral("slots")).toArray())
	{
		const QJsonObject slot = value.toObject();
		if (slot.value(QStringLiteral("track")).toInt() == track && slot.value(QStringLiteral("scene")).toInt() == scene) { return slot; }
	}
	return {};
}

QJsonObject sceneState(int scene)
{
	return run(QStringLiteral("session.get_state")).result.value(QStringLiteral("scenes")).toArray().at(scene).toObject();
}

//! Column @a track's published phase ("launching", "playing", "stopping"), or empty when it is idle.
QString columnPhase(int track)
{
	for (const QJsonValue& value : run(QStringLiteral("session.get_state")).result
			.value(QStringLiteral("columns")).toArray())
	{
		const QJsonObject column = value.toObject();
		if (column.value(QStringLiteral("track")).toInt() == track)
		{
			return column.value(QStringLiteral("phase")).toString();
		}
	}
	return QString();
}

//! Column @a track's queued launch scene from session.get_state, or -1 when none.
int queuedScene(int track)
{
	for (const QJsonValue& value : run(QStringLiteral("session.get_state")).result
			.value(QStringLiteral("columns")).toArray())
	{
		const QJsonObject column = value.toObject();
		if (column.value(QStringLiteral("track")).toInt() == track)
		{
			return column.value(QStringLiteral("queued_scene")).toInt(-1);
		}
	}
	return -1;
}

//! Drops every launched slot when a test ends - even after an early QVERIFY - and waits for the audio thread to
//! publish no column, so a stop still pending is not the next test's state. The wait only orders the cleanup; no
//! assertion depends on how long it takes.
struct LaunchRestorer
{
	~LaunchRestorer()
	{
		run(QStringLiteral("session.stop_all"));
		for (int attempt = 0; attempt < 200; ++attempt)
		{
			if (run(QStringLiteral("session.get_state")).result.value(QStringLiteral("columns")).toArray().isEmpty()) { return; }
			QTest::qWait(10);
		}
	}
};

//! Puts the 2 x 2 grid back and empties @a slots even when a QVERIFY leaves the test early, so a failure in
//! one test is not a failure in the next.
struct GridRestorer
{
	std::vector<std::pair<int, int>> cells;
	~GridRestorer()
	{
		run(QStringLiteral("session.stop_all"));
		for (const auto& [track, scene] : cells)
		{
			run(QStringLiteral("session.clear_slot"), {{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene}});
		}
		run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}});
	}
};

bool setClip(int track, int scene, const QString& name)
{
	return run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene},
		{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), name + QStringLiteral(".wav")},
		{QStringLiteral("name"), name}}).ok;
}

//! new-p8-220: stops the audio device and renders each period by hand so a queued launch's state is fixed
//! by period count, not wall-clock time. Puts the grid, quantisation and device back even on an early return.
struct PeriodRestorer
{
	AudioEngine* engine = Engine::audioEngine();
	std::vector<std::pair<int, int>> cells;
	bool running = false;
	PeriodRestorer() { running = engine->audioDev()->isRunning(); engine->audioDev()->stopProcessing(); }
	~PeriodRestorer()
	{
		run(QStringLiteral("session.stop_all"));
		render(8);
		for (const auto& [track, scene] : cells)
		{
			run(QStringLiteral("session.clear_slot"), {{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene}});
		}
		run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}});
		run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}});
		if (running && !engine->audioDev()->isRunning()) { engine->audioDev()->startProcessing(); }
	}
	void render(int periods) const { for (int i = 0; i < periods; ++i) { engine->renderNextPeriod(); } }
};

//! The form the cell menu's entry at @a path opens for @a slot, opened the way the menu opens it: the
//! entry is triggered on a menu parented to @a host, so the dialog outlives the menu this function leaves.
CommandForm* cellForm(QWidget* host, const QJsonObject& slot, const QStringList& path, int track = 0, int scene = 0)
{
	auto* menu = new QMenu(host);
	SessionGridMenus::populateCell(menu, track, scene, slot);
	QAction* entry = lmms::test::menuAction(menu, path);
	if (entry == nullptr) { return nullptr; }
	entry->trigger();
	return host->findChild<CommandForm*>();
}

//! The form's own Run button, pressed as a mouse presses it - the second step of the finding's repro.
bool clickRun(CommandForm* form)
{
	for (QPushButton* button : form->findChildren<QPushButton*>())
	{
		if (button->text().remove(QLatin1Char('&')) != QStringLiteral("Run")) { continue; }
		QTest::mouseClick(button, Qt::LeftButton);
		return true;
	}
	return false;
}

/*! gui-1129: what an empty grid's status line has to say. It names the empty grid, it names where
 *  a person sizes it (the Grid... button's Grid Size... entry), and it never names the raw command
 *  id a script would call (session.set_grid) - an id is not a name the interface speaks. */
void verifyEmptyGridText(const QString& line)
{
	QVERIFY2(line.contains(QStringLiteral("empty")), qPrintable(line));
	QVERIFY2(!line.contains(QStringLiteral("session.set_grid")), qPrintable(line));
	QVERIFY2(line.contains(QStringLiteral("Grid Size...")), qPrintable(line));
}

/*! gui-1201: what the launcher's status says when a press lands on an empty cell. It says the cell is
 *  empty and that there is nothing to launch, it says where a clip comes from in the words of the cell's
 *  own menu (Edit Cell...), and it never spells the command key a script would call (session.set_slot, or
 *  any other snake_case id) - an id is not a name the interface speaks. */
void verifyEmptyCellText(const QString& line)
{
	QVERIFY2(line.contains(QStringLiteral("empty")), qPrintable(line));
	QVERIFY2(!line.contains(QStringLiteral("session.")), qPrintable(line));
	QVERIFY2(!line.contains(QLatin1Char('_')), qPrintable(line));
	QVERIFY2(line.contains(QStringLiteral("no clip to launch")), qPrintable(line));
	QVERIFY2(line.contains(QStringLiteral("Edit Cell...")), qPrintable(line));
}

} // namespace

using lmms::test::leafActions;
using lmms::test::menuAction;

class SessionGridViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		while (run(QStringLiteral("track.list")).result.value(QStringLiteral("count")).toInt() < 2)
		{
			QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		}
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		for (const auto& [track, name] : {std::pair{0, QStringLiteral("kick")}, std::pair{1, QStringLiteral("bass")}})
		{
			QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), track}, {QStringLiteral("scene"), 0},
				{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), name + QStringLiteral(".wav")},
				{QStringLiteral("name"), name}}).ok);
		}
	}

	void cleanupTestCase()
	{
		run(QStringLiteral("session.stop_all"));
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void everyCellIsFocusableAndAnnounced()
	{
		SessionGridView view;
		view.refresh();
		QVERIFY(view.cellButton(0, 0)->text().contains(QStringLiteral("kick")));
		QCOMPARE(view.cellButton(0, 0)->accessibleName(), QStringLiteral("Track 1, scene 1: kick"));
		QCOMPARE(view.cellButton(1, 1)->accessibleName(), QStringLiteral("Track 2, scene 2: empty"));
		for (int track = 0; track < 2; ++track)
		{
			for (int scene = 0; scene < 2; ++scene)
			{
				QCOMPARE(view.cellButton(track, scene)->focusPolicy(), Qt::StrongFocus);
				QCOMPARE(view.cellButton(track, scene)->property("controlCommand").toString(),
					QStringLiteral("session.launch_slot"));
			}
		}
		QCOMPARE(view.sceneButton(0)->property("controlCommand").toString(), QStringLiteral("session.launch_scene"));
		QCOMPARE(view.stopAllButton()->property("controlCommand").toString(), QStringLiteral("session.stop_all"));
	}

	void theArrowKeysMoveBetweenCells()
	{
		SessionGridView view;
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.cellButton(0, 0)->setFocus();
		QTest::keyClick(view.cellButton(0, 0), Qt::Key_Down);
		QTRY_VERIFY2(view.cellButton(0, 1)->hasFocus(), "a normal Down press should move to the next scene");
		QTest::keyClick(view.cellButton(0, 1), Qt::Key_Right);
		QTRY_VERIFY(view.cellButton(1, 1)->hasFocus());
		view.cellButton(0, 0)->setFocus(Qt::OtherFocusReason);
		QTRY_VERIFY(view.cellButton(0, 0)->hasFocus());
		QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(view.cellButton(0, 0), &repeat);
		QTRY_VERIFY2(view.cellButton(0, 1)->hasFocus(), "an auto-repeat Down press should still move to the next scene");
	}

	void autoRepeatEnterLaunchesOnlyOnce()
	{
		SessionGridView view;
		view.refresh();
		QSignalSpy clicks(view.sceneButton(0), &QToolButton::clicked);
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(view.sceneButton(0), &press);
		QCOMPARE(clicks.count(), 1);
		QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(view.sceneButton(0), &repeat);
		QCOMPARE(clicks.count(), 1);
		run(QStringLiteral("session.stop_all"));
	}

	/*! cluster new-p15-201: Enter is the two halves of one press. A Gate cell launches while the key is
	 *  down and lets go when it comes up, as it does under the mouse, so a held mode plays for the whole
	 *  hold; one click() - a press and a release in the same event - could never hold one. Auto-repeat of
	 *  either half is swallowed, and the mouse keeps both of its own. */
	void enterHoldsACellUntilTheKeyComesUp()
	{
		// Puts the cell and the session back even when an assertion leaves the test early.
		struct GateRestorer
		{
			~GateRestorer()
			{
				run(QStringLiteral("session.stop_all"));
				run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
					{QStringLiteral("mode"), QStringLiteral("trigger")}});
			}
		} restore;
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("mode"), QStringLiteral("gate")},
			{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		QCOMPARE(slotState(0, 0).value(QStringLiteral("mode")).toString(), QStringLiteral("gate"));

		SessionGridView view;
		view.refresh();
		QToolButton* cell = view.cellButton(0, 0);
		QVERIFY(cell != nullptr);
		QSignalSpy pressed(cell, &QToolButton::pressed);
		QSignalSpy released(cell, &QToolButton::released);

		QKeyEvent down(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(cell, &down);
		QVERIFY2(pressed.count() == 1, "one Enter press should press the cell once");
		QVERIFY2(released.count() == 0, "the cell let go while Enter was still held: no Gate or Repeat cell can be held");

		// The auto-repeat of a held key is the same press: not a second one, and never a release.
		QKeyEvent again(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(cell, &again);
		QCOMPARE(pressed.count(), 1);
		QCOMPARE(released.count(), 0);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);  // held: the engine plays this column

		QKeyEvent up(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
		QApplication::sendEvent(cell, &up);
		QCOMPARE(released.count(), 1);
		QCOMPARE(pressed.count(), 1);
		QKeyEvent upAgain(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(cell, &upAgain);
		QCOMPARE(released.count(), 1);  // the auto-repeat release is not a second release
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);

		// The mouse keeps its own two halves: the other path into the same commands.
		QTest::mousePress(cell, Qt::LeftButton);
		QCOMPARE(pressed.count(), 2);
		QCOMPARE(released.count(), 1);
		QTest::mouseRelease(cell, Qt::LeftButton);
		QCOMPARE(released.count(), 2);
	}

	/*! Cluster new-p15-201, round 2: the cell Enter pressed is the one let go, wherever the focus is by the
	 *  time the key comes up. A release sent to whatever cell has the focus would leave the launched one
	 *  playing for good; losing the focus, and a rebuild that replaces every button, take the key-up away
	 *  the same way, so each of those lets go of the held cell as well - once. */
	void enterReleasesTheHeldCellWhereverTheFocusWent()
	{
		// Puts the cell, the mode and the grid back even when an assertion leaves the test early.
		struct HeldRestorer
		{
			~HeldRestorer()
			{
				run(QStringLiteral("session.stop_all"));
				run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
					{QStringLiteral("mode"), QStringLiteral("trigger")}});
				run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}});
			}
		} restore;
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("mode"), QStringLiteral("gate")},
			{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		SessionGridView view;
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.refresh();
		QToolButton* gate = view.cellButton(0, 0);
		QToolButton* next = view.cellButton(1, 0);
		QVERIFY(gate != nullptr && next != nullptr);
		QSignalSpy gateReleased(gate, &QToolButton::released);
		QSignalSpy nextReleased(next, &QToolButton::released);
		QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
		QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);

		// Held on (0,0), then Right moves the focus to (1,0): the cell that lets go is the one that launched.
		gate->setFocus();
		QApplication::sendEvent(gate, &press);
		QCOMPARE(gateReleased.count(), 0);
		QTest::keyClick(gate, Qt::Key_Right);
		QTRY_VERIFY(next->hasFocus());
		QVERIFY2(gateReleased.count() == 1, "the cell Enter pressed was not let go when the focus moved");
		QCOMPARE(nextReleased.count(), 0);  // the newly focused cell was never held
		QApplication::sendEvent(next, &release);  // the real key-up lands on the cell that has the focus now
		QCOMPARE(gateReleased.count(), 1);  // and is not a second release of the launched cell
		QCOMPARE(nextReleased.count(), 0);  // nor a release of a cell that never launched

		// Focus lost to a control outside the grid: the key-up can no longer arrive, so the held cell lets go.
		next->setFocus();
		QApplication::sendEvent(next, &press);
		QCOMPARE(nextReleased.count(), 0);
		view.sceneButton(0)->setFocus();
		QTRY_VERIFY(view.sceneButton(0)->hasFocus());
		QVERIFY2(nextReleased.count() == 1, "the held cell was not let go when the focus left the grid");

		// A rebuild replaces every button: the held cell lets go there too, and the clip really stops.
		gate->setFocus();
		QApplication::sendEvent(gate, &press);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 3}}).ok);
		view.refresh();  // the grid is another size: rebuild
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);
	}

	void theGridLaunchesAndStopsWhatTheSocketReports()
	{
		SessionGridView view;
		view.refresh();
		QTest::mouseClick(view.sceneButton(0), Qt::LeftButton);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), 0, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(view.cellButton(0, 0)->isChecked(), 3000);
		QVERIFY(view.cellButton(0, 0)->accessibleName().endsWith(QStringLiteral("playing")));

		QTest::mouseClick(view.stopButton(0), Qt::LeftButton);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);
		QCOMPARE(playingScene(1), 0);

		// Enter on a focused cell launches it, as a click does.
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.cellButton(0, 0)->setFocus();
		QTest::keyClick(view.cellButton(0, 0), Qt::Key_Return);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);

		QTest::mouseClick(view.stopAllButton(), Qt::LeftButton);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), -1, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(!view.cellButton(0, 0)->isChecked(), 3000);
	}

	/*! 0.5.0 W1 (WF-054/058/059/062): the right-click menus edit the launcher through the
	 *  session.* commands - every entry names a registered command, a pick from a list writes
	 *  what session.get_state then reports, and an entry with nothing to act on is disabled. */
	void theMenusEditTheLauncherThroughTheRegistry()
	{
		SessionGridView view;
		view.refresh();
		for (QToolButton* button : {view.cellButton(0, 0), view.sceneButton(0), static_cast<QToolButton*>(nullptr)})
		{
			QMenu menu;
			view.populateMenu(&menu, button);
			QVERIFY(!leafActions(&menu).isEmpty());
			for (QAction* action : leafActions(&menu))
			{
				const QString id = action->property("controlCommand").toString();
				QVERIFY2(ControlRegistry::instance()->hasCommand(id), qPrintable(action->text() + QStringLiteral(" -> ") + id));
			}
		}

		QMenu cell;
		view.populateMenu(&cell, view.cellButton(0, 0));
		QAction* chain = menuAction(&cell, {QStringLiteral("Follow Action Chain...")});
		QVERIFY2(chain, "the cell menu should offer the per-cell Follow Action Chain... editor (WF-061)");
		QCOMPARE(chain->property("controlCommand").toString(), QStringLiteral("session.set_slot"));
		menuAction(&cell, {QStringLiteral("Launch Mode"), QStringLiteral("Gate")})->trigger();
		QCOMPARE(slotState(0, 0).value(QStringLiteral("mode")).toString(), QStringLiteral("gate"));
		menuAction(&cell, {QStringLiteral("Launch Mode"), QStringLiteral("Trigger")})->trigger();
		QCOMPARE(slotState(0, 0).value(QStringLiteral("mode")).toString(), QStringLiteral("trigger"));
		QVERIFY(menuAction(&cell, {QStringLiteral("Clear Cell")})->isEnabled());
		QMenu empty;
		view.populateMenu(&empty, view.cellButton(1, 1));
		QVERIFY2(!menuAction(&empty, {QStringLiteral("Clear Cell")})->isEnabled(), "an empty cell offered Clear");

		QMenu scene;
		view.populateMenu(&scene, view.sceneButton(1));
		QAction* sceneChain = menuAction(&scene, {QStringLiteral("Follow Action Chain...")});
		QVERIFY2(sceneChain, "the scene menu should offer the scene Follow Action Chain... editor (WF-061)");
		QCOMPARE(sceneChain->property("controlCommand").toString(), QStringLiteral("session.set_scene"));
		QVERIFY(!menuAction(&scene, {QStringLiteral("Tempo Override Off")})->isEnabled());
		QVERIFY(run(QStringLiteral("session.set_scene"), {{QStringLiteral("scene"), 1}, {QStringLiteral("tempo"), 150}}).ok);
		view.refresh();
		QMenu overridden;
		view.populateMenu(&overridden, view.sceneButton(1));
		QAction* off = menuAction(&overridden, {QStringLiteral("Tempo Override Off")});
		QVERIFY(off->isEnabled());
		off->trigger();
		QCOMPARE(sceneState(1).value(QStringLiteral("tempo_enabled")).toBool(), false);

		QMenu grid;
		view.populateMenu(&grid, nullptr);
		menuAction(&grid, {QStringLiteral("Launch Quantisation"), QStringLiteral("Bar")})->trigger();
		QCOMPARE(run(QStringLiteral("session.get_state")).result.value(QStringLiteral("quantisation")).toString(), QStringLiteral("bar"));
		menuAction(&grid, {QStringLiteral("Launch Quantisation"), QStringLiteral("None")})->trigger();
		QCOMPARE(run(QStringLiteral("session.get_state")).result.value(QStringLiteral("quantisation")).toString(), QStringLiteral("none"));
		QCOMPARE(view.gridButton()->text(), QStringLiteral("Grid..."));
	}

	//! WF-062 / WF-054 (review W1-1 #5, #8): a scene has a colour the grid paints, and a cell
	//! takes a pattern by name from the Set Pattern menu.
	void aSceneColourIsPaintedAndACellTakesAPatternByName()
	{
		const ControlResult coloured = run(QStringLiteral("session.set_scene"),
			{{QStringLiteral("scene"), 0}, {QStringLiteral("color"), QStringLiteral("#00aaff")}});
		QVERIFY2(coloured.ok, qPrintable(coloured.errorMessage));
		QCOMPARE(sceneState(0).value(QStringLiteral("color")).toString(), QStringLiteral("#00aaff"));
		QCOMPARE(run(QStringLiteral("session.set_scene"), {{QStringLiteral("scene"), 0}, {QStringLiteral("color"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		SessionGridView view;
		view.refresh();
		QVERIFY(view.sceneButton(0)->styleSheet().contains(QStringLiteral("#00aaff")));
		QVERIFY(run(QStringLiteral("session.set_scene"), {{QStringLiteral("scene"), 0}, {QStringLiteral("color"), QString()}}).ok);
		view.refresh();
		QVERIFY(view.sceneButton(0)->styleSheet().isEmpty());

		const QJsonArray patterns = run(QStringLiteral("session.pattern_list")).result.value(QStringLiteral("patterns")).toArray();
		QMenu cell;
		view.populateMenu(&cell, view.cellButton(1, 1));
		QAction* picker = menuAction(&cell, {QStringLiteral("Set Pattern")});
		QVERIFY(picker != nullptr);
		QCOMPARE(picker->menu()->actions().size(), patterns.size());
		if (patterns.isEmpty()) { return; }  // a project with no pattern: the menu is empty and disabled
		picker->menu()->actions().first()->trigger();
		QCOMPARE(slotState(1, 1).value(QStringLiteral("type")).toString(), QStringLiteral("midi"));
		QCOMPARE(slotState(1, 1).value(QStringLiteral("pattern")).toInt(), patterns.first().toObject().value(QStringLiteral("pattern")).toInt());
		QVERIFY(run(QStringLiteral("session.clear_slot"), {{QStringLiteral("track"), 1}, {QStringLiteral("scene"), 1}}).ok);
	}

	//! Q050-320: a queued launch is silent, a completed state change is said once, a
	//! whole scene start/stop is one scene message, and view.announcements gates it.
	void theAnnouncerSpeaksCompletedLaunchesOnceAndHonoursTheLevel()
	{
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
		const auto makeState = [](bool launching, bool track0, bool track1) {
			QJsonArray slotList;
			for (const auto& [track, scene, name] : {std::tuple{0, 0, QStringLiteral("kick")}, std::tuple{1, 0, QStringLiteral("bass")}})
			{
				slotList.append(QJsonObject{{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene},
					{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("name"), name}});
			}
			QJsonArray columns;
			if (track0) { columns.append(QJsonObject{{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
				{QStringLiteral("phase"), launching ? QStringLiteral("launching") : QStringLiteral("playing")}}); }
			if (track1) { columns.append(QJsonObject{{QStringLiteral("track"), 1}, {QStringLiteral("scene"), 0},
				{QStringLiteral("phase"), launching ? QStringLiteral("launching") : QStringLiteral("playing")}}); }
			return QJsonObject{{QStringLiteral("grid"), QJsonObject{{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}},
				{QStringLiteral("slots"), slotList}, {QStringLiteral("columns"), columns},
				{QStringLiteral("scenes"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("Intro")}},
					QJsonObject{{QStringLiteral("name"), QString()}}}}};
		};
		QWidget source;
		SessionAnnouncer announcer;
		announcer.observe(makeState(false, false, false));  // seeds silently
		announcer.observe(makeState(true, true, true));  // queued, not playing
		// A refused launch changes no published state, so it says nothing. Stop All with nothing
		// playing is likewise silent. Both routes (UI, bound controller, agent) end in this state.
		QVERIFY(!run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 99}, {QStringLiteral("scene"), 0}}).ok);
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		announcer.observe(makeState(false, false, false));
		QVERIFY(announcer.lastMessage().isEmpty());
		QVERIFY(announcer.lastMessage().isEmpty());
		a11y::announceStatus(&source, QStringLiteral("session watch marker one"));
		const QString marker = a11y::lastAnnouncement();
		announcer.observe(makeState(false, true, true));
		QCOMPARE(announcer.lastMessage(), QStringLiteral("Intro playing"));
		QCOMPARE(a11y::lastAnnouncement(), QStringLiteral("Intro playing"));
		announcer.observe(makeState(false, true, true));  // unchanged: no second word
		QCOMPARE(a11y::lastAnnouncement(), QStringLiteral("Intro playing"));
		QVERIFY(marker != a11y::lastAnnouncement());

		// One cell stopping is that cell; every cell of the row stopping is the scene once.
		announcer.observe(makeState(false, true, false));
		QVERIFY2(announcer.lastMessage().endsWith(QStringLiteral("bass stopped")), qPrintable(announcer.lastMessage()));
		announcer.reset();
		announcer.observe(makeState(false, false, false));
		announcer.observe(makeState(false, true, true));
		const QString playing = announcer.lastMessage();
		QVERIFY(playing.endsWith(QStringLiteral("playing")));
		announcer.observe(makeState(false, false, false));
		QCOMPARE(announcer.lastMessage(), QStringLiteral("Intro stopped"));
		announcer.observe(makeState(false, false, false));
		QCOMPARE(announcer.lastMessage(), QStringLiteral("Intro stopped"));

		// errors and off suppress the ordinary launch message.
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("errors")}}).ok);
		announcer.reset();
		announcer.observe(makeState(false, false, false));
		a11y::announceStatus(&source, QStringLiteral("session watch marker two"));
		const QString errorsMarker = a11y::lastAnnouncement();
		announcer.observe(makeState(false, true, true));
		QVERIFY(announcer.lastMessage().endsWith(QStringLiteral("playing")));
		QCOMPARE(a11y::lastAnnouncement(), errorsMarker);
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("off")}}).ok);
		announcer.reset();
		announcer.observe(makeState(false, false, false));
		announcer.observe(makeState(false, true, true));
		QCOMPARE(a11y::lastAnnouncement(), errorsMarker);
		QVERIFY(run(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("all")}}).ok);
	}

	//! 0.5.0 theme 14: a scene's state is its row's - queued over playing over stopped over empty - and a cell's
	//! play mark says its column's phase by its shape.
	void theSceneStateIsItsRowsAndTheMarksAreShapes()
	{
		using sessiongrid::SceneState;
		const std::vector<QString> names{QStringLiteral("kick"), QString(), QStringLiteral("bass"), QString()};  // 2 x 2
		const std::vector<QString> idle{QString(), QString()};
		QCOMPARE(sessiongrid::sceneState(0, 2, names, {-1, -1}, idle), SceneState::Stopped);
		QCOMPARE(sessiongrid::sceneState(1, 2, names, {-1, -1}, idle), SceneState::Empty);
		QCOMPARE(sessiongrid::sceneState(0, 2, names, {0, -1}, {QStringLiteral("playing"), QString()}), SceneState::Playing);
		QCOMPARE(sessiongrid::sceneState(0, 2, names, {0, 0}, {QStringLiteral("playing"), QStringLiteral("launching")}),
			SceneState::Queued);
		QCOMPARE(sessiongrid::sceneState(2, 2, names, {-1, -1}, idle), SceneState::Empty);
		QCOMPARE(sessiongrid::sceneState(-1, 2, names, {-1, -1}, {QStringLiteral("playing"), QString()}), SceneState::Empty);
		QCOMPARE(sessiongrid::sceneState(0, 0, names, {0, -1}, {QStringLiteral("playing"), QString()}), SceneState::Empty);
		QVERIFY(sessiongrid::cellMark(QString(), false).isEmpty());  // an empty cell has nothing to launch
		QVERIFY(sessiongrid::cellMark(QString(), true) != sessiongrid::cellMark(QStringLiteral("playing"), true));
		QVERIFY(sessiongrid::cellMark(QStringLiteral("launching"), true) != sessiongrid::cellMark(QStringLiteral("playing"), true));
		const int songTracks = static_cast<int>(Engine::getSong()->tracks().size());
		QCOMPARE(sessiongrid::columnTitle(songTracks), QStringLiteral("Track %1").arg(songTracks + 1));  // no such track
	}

	//! Cluster new-p14-298: a scene whose cell is stopping is not stopped - the slot is still active until its
	//! quantised stop fires, so the row says "stopping" and shows the same stop square its cell does.
	void aSceneWhoseCellIsStoppingIsNotStopped()
	{
		using sessiongrid::SceneState;
		const std::vector<QString> names{QStringLiteral("kick"), QString(), QStringLiteral("bass"), QString()};  // 2 x 2
		const std::vector<QString> idle{QString(), QString()};
		const QString stopping = QStringLiteral("stopping");
		const QString stoppingCell = sessiongrid::cellMark(stopping, true);
		const SceneState row = sessiongrid::sceneState(0, 2, names, {0, -1}, {stopping, QString()});
		QVERIFY2(sessiongrid::stateText(row) == QStringLiteral("stopping"), qPrintable(sessiongrid::stateText(row)));
		QVERIFY2(row != SceneState::Stopped, "a row whose cell is stopping is not stopped");
		QCOMPARE(sessiongrid::sceneMark(row), stoppingCell);  // one stopping shape for the row and its cell
		QVERIFY2(sessiongrid::sceneMark(SceneState::Stopped) != stoppingCell, "the stopped mark must not be the stopping one");
		// The row's precedence is queued over playing over stopping over stopped.
		QCOMPARE(sessiongrid::stateText(sessiongrid::sceneState(0, 2, names, {0, 0}, {stopping, QStringLiteral("playing")})),
			QStringLiteral("playing"));
		QCOMPARE(sessiongrid::stateText(sessiongrid::sceneState(0, 2, names, {0, 0}, {stopping, QStringLiteral("launching")})),
			QStringLiteral("queued"));
		QCOMPARE(sessiongrid::stateText(sessiongrid::sceneState(0, 2, names, {-1, -1}, idle)), QStringLiteral("stopped"));
		// Off the grid, and a phase list shorter than the columns, read as they did.
		QCOMPARE(sessiongrid::stateText(sessiongrid::sceneState(2, 2, names, {0, 0}, {stopping, stopping})),
			QStringLiteral("empty"));
		QCOMPARE(sessiongrid::stateText(sessiongrid::sceneState(0, 2, names, {0}, {})), QStringLiteral("empty"));
	}

	//! Cluster new-p14-298: the engine's own pending stop drives the scene button. A toggle cell launched at
	//! once and pressed again with an eight-bar quantisation waits for that grid line with its slot still
	//! active: the row says stopping and keeps the stop square. Only the fired stop is stopped.
	void aSceneButtonSaysStoppingWhileItsCellWaitsToStop()
	{
		LaunchRestorer launched;
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("mode"), QStringLiteral("toggle")}, {QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		QTRY_COMPARE_WITH_TIMEOUT(columnPhase(0), QStringLiteral("playing"), 5000);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0},
			{QStringLiteral("mode"), QStringLiteral("toggle")}, {QStringLiteral("quantisation"), QStringLiteral("8_bars")}}).ok);
		QTRY_COMPARE_WITH_TIMEOUT(columnPhase(0), QStringLiteral("stopping"), 5000);
		SessionGridView view;
		view.refresh();
		const QString stoppingCell = sessiongrid::cellMark(QStringLiteral("stopping"), true);
		QVERIFY2(view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("stopping")),
			qPrintable(view.sceneButton(0)->accessibleName()));
		QVERIFY2(view.sceneButton(0)->text().startsWith(stoppingCell), qPrintable(view.sceneButton(0)->text()));
		QVERIFY2(view.cellButton(0, 0)->text().startsWith(stoppingCell), qPrintable(view.cellButton(0, 0)->text()));
		run(QStringLiteral("session.stop_all"));
		QTRY_COMPARE_WITH_TIMEOUT(columnPhase(0), QString(), 5000);
		view.refresh();
		QVERIFY2(view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("stopped")),
			qPrintable(view.sceneButton(0)->accessibleName()));
	}

	//! 0.5.0 theme 14: the columns are headed by their tracks' names; the scene buttons and the filled cells carry a
	//! play mark and say their state; a cell in a playing column says what launching it replaces.
	void theColumnsAreNamedAndTheScenesShowTheirState()
	{
		Track* first = Engine::getSong()->tracks().front();
		const QString kept = first->name();
		first->setName(QStringLiteral("Drums"));
		SessionGridView view;
		view.refresh();
		QCOMPARE(view.columnHeader(0)->accessibleName(), QStringLiteral("Track 1: Drums"));
		QVERIFY(view.columnHeader(0)->text().startsWith(QStringLiteral("Dr")));
		QVERIFY(view.columnHeader(1)->accessibleName().startsWith(QStringLiteral("Track 2: ")));
		QCOMPARE(view.cellButton(0, 0)->focusPolicy(), Qt::StrongFocus);
		QCOMPARE(view.columnHeader(0)->focusPolicy(), Qt::NoFocus);  // a header is read, not pressed

		QVERIFY(view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("stopped")));
		QVERIFY(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("empty")));
		QVERIFY2(view.sceneButton(1)->font().italic(), "an empty scene is not told apart but by its words");
		QVERIFY(view.cellButton(0, 0)->text().startsWith(sessiongrid::cellMark(QString(), true)));
		QVERIFY(view.cellButton(1, 1)->text().isEmpty());

		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1},
			{QStringLiteral("type"), QStringLiteral("audio")}, {QStringLiteral("source"), QStringLiteral("snare.wav")},
			{QStringLiteral("name"), QStringLiteral("snare")}}).ok);
		QTest::mouseClick(view.sceneButton(0), Qt::LeftButton);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("playing")), 3000);
		QVERIFY(view.sceneButton(0)->text().startsWith(sessiongrid::sceneMark(sessiongrid::SceneState::Playing)));
		QVERIFY2(view.cellButton(0, 1)->toolTip().contains(QStringLiteral("kick")), qPrintable(view.cellButton(0, 1)->toolTip()));
		QCOMPARE(view.cellButton(0, 1)->accessibleDescription(), view.cellButton(0, 1)->toolTip());

		run(QStringLiteral("session.stop_all"));
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);
		QVERIFY(run(QStringLiteral("session.clear_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1}}).ok);
		first->setName(kept);
	}

	//! 0.5.0 theme 14: an audio file dragged over a filled cell shows the replacement before the drop; the drop is
	//! one undo step, says what it replaced, and Undo Replace puts the clip back.
	void aDropOnAFilledCellShowsTheReplacementAndUndoes()
	{
		QTemporaryDir dir;
		const QString file = dir.filePath(QStringLiteral("snare.wav"));
		QFile audio(file);
		QVERIFY(audio.open(QIODevice::WriteOnly));
		audio.close();
		SessionGridView view;
		view.refresh();
		QToolButton* cell = view.cellButton(0, 0);  // holds kick
		QMimeData mime;
		mime.setUrls({QUrl::fromLocalFile(file)});

		QDragEnterEvent enter(DragPos(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &enter);
		QVERIFY(enter.isAccepted());
		QCOMPARE(view.dropPreviewCell(), 0);
		QVERIFY2(cell->text().contains(QStringLiteral("Replace kick")), qPrintable(cell->text()));
		QVERIFY2(view.statusLine().contains(QStringLiteral("replace kick")), qPrintable(view.statusLine()));

		// Cluster new-p9-420: the pointer moving over the cell (DragMove) must be accepted and keep the preview,
		// or Qt can cancel the drag the DragEnter accepted.
		QDragMoveEvent move(DragPos(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &move);
		QVERIFY2(move.isAccepted(), "DragMove over a valid audio file must be accepted");
		QCOMPARE(view.dropPreviewCell(), 0);
		QVERIFY2(cell->text().contains(QStringLiteral("Replace kick")), qPrintable(cell->text()));

		// A DragMove carrying a non-audio file is not accepted and clears the preview.
		QMimeData invalidMime;
		invalidMime.setUrls({QUrl::fromLocalFile(dir.filePath(QStringLiteral("notes.txt")))});
		QFile textFile(dir.filePath(QStringLiteral("notes.txt")));
		QVERIFY(textFile.open(QIODevice::WriteOnly));
		textFile.close();
		QDragMoveEvent invalidMove(DragPos(4, 4), Qt::CopyAction, &invalidMime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &invalidMove);
		QVERIFY(!invalidMove.isAccepted());
		QCOMPARE(view.dropPreviewCell(), -1);

		QDragMoveEvent moveAgain(DragPos(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &moveAgain);
		QVERIFY(moveAgain.isAccepted());
		QCOMPARE(view.dropPreviewCell(), 0);

		view.refresh();  // the timer's redraw keeps the preview
		QVERIFY(cell->text().contains(QStringLiteral("Replace kick")));

		// GUI harness capture (cluster new-p9-420): the cell showing the replace preview after the DragMove.
		{
			const QString shot = QString::fromLocal8Bit(qgetenv("ZENE_SESSION_DROP_SHOT"));
			if (!shot.isEmpty())
			{
				view.resize(1100, 700);
				view.show();
				view.raise();
				view.activateWindow();
				QCoreApplication::processEvents();
				const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
					{{QStringLiteral("path"), shot}, {QStringLiteral("window"), QStringLiteral("active")}});
				const bool windowShot = taken.ok && QApplication::activeWindow() == &view;
				qInfo().noquote() << "captured the session grid drop preview"
					<< (windowShot ? QStringLiteral("with window.screenshot window=active:") : QStringLiteral("with QWidget::grab() (window.screenshot unavailable):"))
					<< shot;
				QVERIFY2(windowShot ? true : view.grab().save(shot, "PNG"), "drop preview screenshot must be written");
			}
		}

		QDragLeaveEvent leave;
		QCoreApplication::sendEvent(cell, &leave);
		QCOMPARE(view.dropPreviewCell(), -1);
		QVERIFY(!cell->text().contains(QStringLiteral("Replace")));

		QDragEnterEvent again(DragPos(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &again);
		QDropEvent drop(QPointF(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &drop);
		QVERIFY(slotState(0, 0).value(QStringLiteral("source")).toString().endsWith(QStringLiteral("snare.wav")));
		QCOMPARE(slotState(0, 0).value(QStringLiteral("name")).toString(), QStringLiteral("snare"));
		QVERIFY2(view.statusLine().contains(QStringLiteral("Replaced kick")), qPrintable(view.statusLine()));
		QVERIFY(!view.undoReplaceButton()->isHidden());

		QTest::mouseClick(view.undoReplaceButton(), Qt::LeftButton);  // one step puts kick back
		QCOMPARE(slotState(0, 0).value(QStringLiteral("name")).toString(), QStringLiteral("kick"));
		QCOMPARE(slotState(0, 0).value(QStringLiteral("source")).toString(), QStringLiteral("kick.wav"));
		QVERIFY(view.undoReplaceButton()->isHidden());
	}

	/*! new-p8-218: Undo Replace must refuse when the drop was undone and a different edit brings the undo
	 *  depth back to the marked value. Depth and evictions alone repeat in that shape, so the button has to
	 *  name the drop's own step: after Edit > Undo took the drop back and a new edit pushed a fresh step in
	 *  its place, clicking Undo Replace must refuse ("Something else changed") and leave the new edit
	 *  standing, instead of unwinding it. */
	void undoReplaceRefusesWhenADepthRepeatHidesANewerEdit()
	{
		GridRestorer restore{{{1, 1}}};
		QTemporaryDir dir;
		const QString file = dir.filePath(QStringLiteral("snare.wav"));
		QFile audio(file);
		QVERIFY(audio.open(QIODevice::WriteOnly));
		audio.close();
		SessionGridView view;
		view.refresh();
		QToolButton* cell = view.cellButton(0, 0);  // holds kick
		QMimeData mime;
		mime.setUrls({QUrl::fromLocalFile(file)});
		QDragEnterEvent enter(QPoint(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &enter);
		QDropEvent drop(QPointF(4, 4), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		QCoreApplication::sendEvent(cell, &drop);
		QCOMPARE(slotState(0, 0).value(QStringLiteral("name")).toString(), QStringLiteral("snare"));
		QVERIFY(!view.undoReplaceButton()->isHidden());
		const QJsonObject marked = run(QStringLiteral("control.undo_depth")).result;
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // Edit > Undo: the drop is already undone
		QCOMPARE(slotState(0, 0).value(QStringLiteral("name")).toString(), QStringLiteral("kick"));
		QVERIFY(setClip(1, 1, QStringLiteral("hat")));  // a later edit: depth returns to the marked value
		const QJsonObject repeated = run(QStringLiteral("control.undo_depth")).result;
		QCOMPARE(repeated.value(QStringLiteral("depth")), marked.value(QStringLiteral("depth")));
		QCOMPARE(repeated.value(QStringLiteral("evicted")), marked.value(QStringLiteral("evicted")));

		QTest::mouseClick(view.undoReplaceButton(), Qt::LeftButton);
		QCOMPARE(slotState(1, 1).value(QStringLiteral("name")).toString(), QStringLiteral("hat"));  // not unwound
		QCOMPARE(slotState(0, 0).value(QStringLiteral("name")).toString(), QStringLiteral("kick"));
		QVERIFY(view.undoReplaceButton()->isHidden());
		QVERIFY2(view.statusLine().contains(QStringLiteral("Something else changed after the drop")),
			qPrintable(view.statusLine()));
		// The refusal as the grid shows it, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_UNDO_REPLACE_REFUSAL_SHOT");
		if (!shot.isEmpty())
		{
			view.show();
			view.resize(1400, 800);
			QVERIFY(QTest::qWaitForWindowExposed(&view));
			QVERIFY2(view.grab().save(shot), qPrintable(shot));
		}
	}

	//! Q050-489: Clear Cell on a PLAYING cell stops it - the launcher follows the grid - and the undo puts the clip
	//! back without launching it.
	void clearingAPlayingCellFromItsMenuStopsIt()
	{
		SessionGridView view;
		view.refresh();
		QTest::mouseClick(view.cellButton(1, 0), Qt::LeftButton);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), 0, 3000);
		QMenu menu;
		view.populateMenu(&menu, view.cellButton(1, 0));
		menuAction(&menu, {QStringLiteral("Clear Cell")})->trigger();
		QVERIFY(slotState(1, 0).isEmpty());
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), -1, 3000);
		QTRY_VERIFY_WITH_TIMEOUT(!view.cellButton(1, 0)->isChecked(), 3000);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(slotState(1, 0).value(QStringLiteral("name")).toString(), QStringLiteral("bass"));
		QTest::qWait(100);
		QCOMPARE(playingScene(1), -1);
	}

	//! Cluster 5360: the model's grid stays 256 x 512, but the launcher draws at most 64 x 64
	//! cell buttons - 4,096 widgets, not one for every track/scene pair.
	void aLargeGridIsDrawnWithBoundedCellWidgets()
	{
		constexpr int UI_TRACKS = 64;
		constexpr int UI_SCENES = 64;
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 256}, {QStringLiteral("scenes"), 512}}).ok);
		const QJsonObject maximum = run(QStringLiteral("session.get_state")).result.value(QStringLiteral("grid")).toObject();
		QCOMPARE(maximum.value(QStringLiteral("tracks")).toInt(), 256);
		QCOMPARE(maximum.value(QStringLiteral("scenes")).toInt(), 512);

		QVERIFY(run(QStringLiteral("session.set_grid"),
			{{QStringLiteral("tracks"), UI_TRACKS + 1}, {QStringLiteral("scenes"), UI_SCENES + 1}}).ok);
		SessionGridView view;
		view.refresh();
		int cellButtons = 0;
		for (QToolButton* button : view.findChildren<QToolButton*>())
		{
			if (button->property("controlCommand").toString() == QLatin1String("session.launch_slot")) { ++cellButtons; }
		}
		QCOMPARE(cellButtons, UI_TRACKS * UI_SCENES);
		QVERIFY(view.cellButton(UI_TRACKS - 1, UI_SCENES - 1) != nullptr);
		QCOMPARE(view.cellButton(UI_TRACKS, 0), nullptr);
		QCOMPARE(view.cellButton(0, UI_SCENES), nullptr);
		QVERIFY2(view.statusLine().contains(QStringLiteral("showing the first 64 x 64")), qPrintable(view.statusLine()));

		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		view.refresh();
		QVERIFY(view.cellButton(1, 1) != nullptr);
	}

	//! Cluster 5360: a grid taller than the 64 scene rows the launcher draws still tells each visible cell what
	//! launching it replaces, when its track plays a clip in a row that is not drawn.
	void aCellNamesTheClipItsTrackPlaysInAnUndrawnScene()
	{
		constexpr int DRAWN = 64;
		GridRestorer restore{{{1, 1}, {1, DRAWN}}};
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), DRAWN + 1}}).ok);
		QVERIFY(setClip(1, 1, QStringLiteral("kick")));
		QVERIFY(setClip(1, DRAWN, QStringLiteral("deep")));
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 1}, {QStringLiteral("scene"), DRAWN}}).ok);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), DRAWN, 3000);
		SessionGridView view;
		view.refresh();
		QCOMPARE(view.cellButton(1, DRAWN), nullptr);  // the playing scene is not drawn
		const QString tip = view.cellButton(1, 1)->toolTip();
		QVERIFY2(tip.contains(QStringLiteral("replaces deep")), qPrintable(tip));

		run(QStringLiteral("session.stop_all"));
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), -1, 3000);
	}

	//! Cluster 5360: a grid wider than the 64 columns the launcher draws still reports each scene row over every
	//! track - a clip only on track 65 makes its row stopped, and playing while that track plays it.
	void aSceneButtonCountsTheTracksThatAreNotDrawn()
	{
		constexpr int DRAWN = 64;
		while (run(QStringLiteral("track.list")).result.value(QStringLiteral("count")).toInt() < DRAWN + 1)
		{
			QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		}
		GridRestorer restore{{{DRAWN, 1}}};
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), DRAWN + 1}, {QStringLiteral("scenes"), 2}}).ok);
		SessionGridView view;
		view.refresh();
		QCOMPARE(view.cellButton(DRAWN, 0), nullptr);  // track 65 is not drawn
		QVERIFY(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("empty")));  // nothing on scene 2 yet

		QVERIFY(setClip(DRAWN, 1, QStringLiteral("deep")));
		view.refresh();
		QVERIFY2(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("stopped")), qPrintable(view.sceneButton(1)->accessibleName()));
		QVERIFY2(!view.sceneButton(1)->font().italic(), "a scene holding a clip is not italic");

		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), DRAWN}, {QStringLiteral("scene"), 1}}).ok);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(DRAWN), 1, 3000);
		view.refresh();
		QVERIFY2(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("playing")), qPrintable(view.sceneButton(1)->accessibleName()));

		run(QStringLiteral("session.stop_all"));
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(DRAWN), -1, 3000);
	}

	//! new-p8-220: with a clip playing and another queued behind it on the same column, the grid paints the
	//! audible clip as playing and the queued one as launching, and the column Stop silences the column - the
	//! queued launch is stopped too, so it never starts. The device is stopped and the periods rendered here, so
	//! no wall-clock time decides the outcome.
	void aQueuedLaunchKeepsThePlayingCellAndTheColumnStopSilencesBoth()
	{
		PeriodRestorer periods;
		periods.cells = {{0, 1}};
		const SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		for (int i = 0; i < 50 && playingScene(0) != -1; ++i) { periods.render(1); }
		QCOMPARE(playingScene(0), -1);
		QVERIFY(setClip(0, 1, QStringLiteral("snare")));

		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 0}}).ok);
		for (int i = 0; i < 50 && playingScene(0) != 0; ++i) { periods.render(1); }
		QCOMPARE(playingScene(0), 0);

		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("bar")}}).ok);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1}}).ok);
		periods.render(2);  // the next bar line is hundreds of periods away
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::LaunchPending);
		QCOMPARE(queuedScene(0), 1);

		SessionGridView view;
		view.refresh();
		QVERIFY(view.cellButton(0, 0)->isChecked());
		QVERIFY(view.cellButton(0, 0)->accessibleName().endsWith(QStringLiteral("playing")));
		QVERIFY(view.cellButton(0, 1)->accessibleName().endsWith(QStringLiteral("launching")));
		QVERIFY(!view.cellButton(0, 1)->isChecked());
		QVERIFY(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("queued")));

		QTest::mouseClick(view.stopButton(0), Qt::LeftButton);
		periods.render(1);
		// The playing clip is stopped (it was launched unquantised, so its stop lands at once)...
		QVERIFY(scheduler.slotPhase(0, 0) != SlotPhase::Playing);
		// ...and the queued launch is withdrawn rather than left to start at its bar line.
		QVERIFY(scheduler.slotPhase(0, 1) != SlotPhase::LaunchPending);
		for (int i = 0; i < 4000 && (scheduler.slotPhase(0, 0) != SlotPhase::Idle
			|| scheduler.slotPhase(0, 1) != SlotPhase::Idle); ++i) { periods.render(1); }
		QCOMPARE(scheduler.slotPhase(0, 0), SlotPhase::Idle);
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::Idle);
		QCOMPARE(playingScene(0), -1);  // the queued clip never started
	}

	//! new-p8-220: the launcher draws 64 x 64, but the queued and sounding readings stay correct on the authored
	//! grid beyond it - an undrawn track's queued launch marks its row, a drawn cell queued behind an undrawn
	//! sounding scene shows launching, and the column Stop reaches both scene ids even outside the drawn rows.
	void aQueuedLaunchBeyondTheDrawnGridStaysPublishedAndColumnStopReachesBoth()
	{
		constexpr int DRAWN = 64;
		PeriodRestorer periods;
		periods.cells = {{0, 1}, {0, DRAWN}, {DRAWN, 0}, {DRAWN, 1}};
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		while (run(QStringLiteral("track.list")).result.value(QStringLiteral("count")).toInt() < DRAWN + 1)
		{
			QVERIFY(run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}}).ok);
		}
		const SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();

		// Track 65 is not drawn: its playing clip and its queued launch still mark the drawn scene rows.
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), DRAWN + 1}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(setClip(DRAWN, 0, QStringLiteral("far")));
		QVERIFY(setClip(DRAWN, 1, QStringLiteral("far-queued")));
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		periods.render(8);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), DRAWN}, {QStringLiteral("scene"), 0}}).ok);
		for (int i = 0; i < 50 && playingScene(DRAWN) != 0; ++i) { periods.render(1); }
		QCOMPARE(playingScene(DRAWN), 0);
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("bar")}}).ok);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), DRAWN}, {QStringLiteral("scene"), 1}}).ok);
		periods.render(2);
		QCOMPARE(scheduler.slotPhase(DRAWN, 1), SlotPhase::LaunchPending);
		QCOMPARE(queuedScene(DRAWN), 1);
		SessionGridView view;
		view.refresh();
		QVERIFY2(view.sceneButton(0)->accessibleName().endsWith(QStringLiteral("playing")), qPrintable(view.sceneButton(0)->accessibleName()));
		QVERIFY2(view.sceneButton(1)->accessibleName().endsWith(QStringLiteral("queued")), qPrintable(view.sceneButton(1)->accessibleName()));
		QVERIFY(!view.cellButton(0, 1)->accessibleName().endsWith(QStringLiteral("launching")));  // track 1 is idle

		// Track 1 plays a scene row below the drawn 64 (scene 65), and queues a drawn one (scene 2).
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		periods.render(8);
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), DRAWN + 1}}).ok);
		QVERIFY(setClip(0, 1, QStringLiteral("near")));
		QVERIFY(setClip(0, DRAWN, QStringLiteral("deep")));
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("none")}}).ok);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), DRAWN}}).ok);
		for (int i = 0; i < 50 && playingScene(0) != DRAWN; ++i) { periods.render(1); }
		QCOMPARE(playingScene(0), DRAWN);
		QVERIFY(run(QStringLiteral("session.set_quantisation"), {{QStringLiteral("quantisation"), QStringLiteral("bar")}}).ok);
		QVERIFY(run(QStringLiteral("session.launch_slot"), {{QStringLiteral("track"), 0}, {QStringLiteral("scene"), 1}}).ok);
		periods.render(2);
		QCOMPARE(scheduler.slotPhase(0, 1), SlotPhase::LaunchPending);
		QCOMPARE(queuedScene(0), 1);
		view.refresh();
		QVERIFY2(view.cellButton(0, 1)->accessibleName().endsWith(QStringLiteral("launching")), qPrintable(view.cellButton(0, 1)->accessibleName()));
		QVERIFY(!view.cellButton(0, 0)->isChecked());
		QCOMPARE(view.cellButton(0, DRAWN), nullptr);  // the sounding scene row is not drawn

		QTest::mouseClick(view.stopButton(0), Qt::LeftButton);
		periods.render(1);
		QVERIFY(scheduler.slotPhase(0, DRAWN) != SlotPhase::Playing);  // the undrawn sounding scene was stopped
		QVERIFY(scheduler.slotPhase(0, 1) != SlotPhase::LaunchPending);  // and the queued launch withdrawn
	}

	/*! gui-1129: an empty Session View (no columns, or no scenes) says so in a person's words, and a
	 *  raw command id (session.set_grid) never reaches the status line. Both ways into the empty
	 *  state - session.set_grid with no tracks and with no scenes - say the same thing. */
	void anEmptyGridSaysWhereToSizeItNotTheCommandId()
	{
		GridRestorer restore{};
		SessionGridView view;
		for (const auto& [tracks, scenes] : {std::pair{0, 2}, std::pair{2, 0}})
		{
			QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), tracks}, {QStringLiteral("scenes"), scenes}}).ok);
			view.refresh();
			QVERIFY2(view.cellButton(0, 0) == nullptr, "an empty grid draws no cell");
			verifyEmptyGridText(view.statusLine());
		}
		// The fixture initTestCase leaves behind (a shrink drops the cells it no longer holds).
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(setClip(0, 0, QStringLiteral("kick")));
		QVERIFY(setClip(1, 0, QStringLiteral("bass")));
	}

	/*! gui-1201: a press on an empty cell is refused by session.launch_slot, and the grid shows that
	 *  refusal in its status line, where it stays after the click until the next action succeeds. The
	 *  line a person reads must not carry the raw command key the refusal used to name; it must still
	 *  say the way forward (T13). The same press on a filled cell is accepted and leaves no refusal, so
	 *  the wording belongs to the empty cell and launching is otherwise untouched. */
	void anEmptyCellSaysWhereToFillItNotTheCommandId()
	{
		GridRestorer restore{};
		restore.cells.push_back({1, 1});
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(run(QStringLiteral("session.set_slot"), {{QStringLiteral("track"), 1}, {QStringLiteral("scene"), 1},
			{QStringLiteral("type"), QStringLiteral("empty")}}).ok);
		SessionGridView view;
		view.refresh();
		const QString idle = view.statusLine();
		QTest::mouseClick(view.cellButton(1, 1), Qt::LeftButton);  // the last cell: the grid's own bound
		QVERIFY2(view.statusLine() != idle, qPrintable(view.statusLine()));
		verifyEmptyCellText(view.statusLine());
		// The press on a cell that holds a clip is not refused: the refusal is the empty cell's, and the
		// status it leaves carries no trace of it.
		QVERIFY(setClip(1, 1, QStringLiteral("snare")));
		view.refresh();
		QTest::mouseClick(view.cellButton(1, 1), Qt::LeftButton);
		QVERIFY2(!view.statusLine().contains(QStringLiteral("no clip to launch")), qPrintable(view.statusLine()));
	}

	/*! new-p9-424: releasing a cell whose session.release_slot is refused (the bounded scheduler
	 *  queue is full) must show that refusal in the status line, like every other grid action,
	 *  instead of discarding the result and leaving a held Gate/Repeat clip sounding silently.
	 *  The dummy device is stopped so nothing drains the queue (SessionAudioRecordTest's fixture
	 *  does the same); the press enqueues first, the queue is filled synchronously, then the
	 *  release is sent. Cleanup restarts the device and stops the clip before the assertion is
	 *  read, so a failure here cannot strand a full queue or a stopped device for the next test. */
	void aRefusedReleaseIsShownInTheStatusLine()
	{
		bool restarted = false;
		Engine::audioEngine()->audioDev()->stopProcessing();
		const auto restartDevice = qScopeGuard([&restarted] {
			if (!restarted) { Engine::audioEngine()->audioDev()->startProcessing(); }
		});
		GridRestorer restore{};
		restore.cells.push_back({1, 1});
		QVERIFY(run(QStringLiteral("session.set_grid"), {{QStringLiteral("tracks"), 2}, {QStringLiteral("scenes"), 2}}).ok);
		QVERIFY(setClip(1, 1, QStringLiteral("snare")));
		SessionGridView view;
		view.refresh();
		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		SessionClockContext clock;
		clock.ticksPerBar = 192;
		clock.framesPerTick = 4.0f;
		clock.transportRunning = true;
		scheduler.processAudio(clock, 16);  // no queued leftover may refuse the press below
		QToolButton* cell = view.cellButton(1, 1);
		QVERIFY(cell != nullptr);
		QTest::mousePress(cell, Qt::LeftButton);  // the press half: launch_slot enqueues and succeeds
		while (scheduler.commandQueueSpace() > 0)
		{
			QVERIFY(scheduler.requestStop(999, 0, LaunchMode::Trigger, LaunchQuantisation::None));
		}
		const std::uint64_t dropped = scheduler.droppedCommands();
		QTest::mouseRelease(cell, Qt::LeftButton);  // the release half: queue full, so it is refused
		const QString line = view.statusLine();
		// For the evidence run that asks for it, not an assertion: the grid with the refusal in its
		// status line, as the release left it (the pattern ZENE_GRID_SIZE_DIALOG_SHOT uses).
		const QString shot = qEnvironmentVariable("ZENE_REFUSED_RELEASE_SHOT");
		if (!shot.isEmpty())
		{
			view.resize(720, 420);
			QVERIFY2(view.grab().save(shot), qPrintable(shot));
		}
		const bool releaseWasDropped = scheduler.droppedCommands() > dropped;
		restarted = true;
		Engine::audioEngine()->audioDev()->startProcessing();
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), -1, 3000);
		QVERIFY(releaseWasDropped);
		QVERIFY2(line.contains(QStringLiteral("the session command queue is full")), qPrintable(line));
	}

	/*! gui-1129: the Grid Size... dialog names itself in words - its title says Grid Size - and it does
	 *  not spell out the id a script would call. This drives the launcher's own entry, the way the menu
	 *  does: populateGrid's action opens the form with the grid's current size in it. The footer's
	 *  contract for every other form (commandFormId names the command) is asserted by CommandFormTest
	 *  and MasteringReleaseGuiTest, which pass unchanged. */
	void theGridSizeDialogNamesItselfWithoutTheRawCommandId()
	{
		QWidget host;
		QMenu menu(&host);
		SessionGridMenus::populateGrid(&menu, 2, 3);
		QAction* entry = menuAction(&menu, {QStringLiteral("Grid Size...")});
		QVERIFY2(entry != nullptr, "the grid menu should offer Grid Size...");
		entry->trigger();
		auto* form = host.findChild<CommandForm*>();
		QVERIFY2(form != nullptr, "Grid Size... should open its dialog");
		QCOMPARE(form->windowTitle(), QStringLiteral("Grid Size"));
		QVERIFY2(form->findChild<QLabel*>(QStringLiteral("commandFormId")) == nullptr,
			"the Grid Size dialog still shows the raw command id");
		for (QLabel* label : form->findChildren<QLabel*>())
		{
			QVERIFY2(!label->text().contains(QStringLiteral("session.set_grid")), qPrintable(label->text()));
		}
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QCOMPARE(args.value(QStringLiteral("tracks")).toInt(), 2);  // the dialog still opens on the grid's size
		QCOMPARE(args.value(QStringLiteral("scenes")).toInt(), 3);
		// The dialog as it is drawn, for the evidence run that asks for it: not an assertion, a picture.
		const QString shot = qEnvironmentVariable("ZENE_GRID_SIZE_DIALOG_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(560, 420);  // the whole form in one picture, as the launcher opens it wide enough to read
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
	}

	/*! gui-1203: Edit Cell... on a cell that holds audio opens at the cell's own settings and saves
	 *  the one field a person changes. A cell's state always reports `pattern`, and an audio (or
	 *  empty) cell's is -1 - "no pattern" - which session.set_slot's schema does not take (it wants
	 *  an id of 0 or more). Carrying that -1 into the form refused an unrelated gain edit before it
	 *  was dispatched: the finding's "-6 dB, Run" answered "Pattern: -1 is outside the range 0 to
	 *  2147483647" and saved nothing. A MIDI cell still opens with the pattern it plays, so the
	 *  entry keeps editing what it did. */
	void editCellSavesAnAudioCellsGainWithoutItsMissingPattern()
	{
		const QJsonObject audio = slotState(0, 0);
		QVERIFY2(audio.value(QStringLiteral("type")).toString() == QStringLiteral("audio"),
			qPrintable(audio.value(QStringLiteral("type")).toString()));
		QVERIFY2(audio.value(QStringLiteral("pattern")).toInt() < 0, "the fixture's audio cell reports a pattern id");
		QWidget host;
		QPointer<CommandForm> form = cellForm(&host, audio, {QStringLiteral("Edit Cell...")});
		QVERIFY2(form != nullptr, "Edit Cell... opened no form");
		QVERIFY2(form->setField(QStringLiteral("gain_db"), -6.0), "the cell's form has no gain field");
		// The form as the finding's repro leaves it before Run, for the evidence run that asks for it:
		// not an assertion, a picture - Gain (dB) reads -6 and no refusal line.
		const QString shot = qEnvironmentVariable("ZENE_EDIT_CELL_FORM_SHOT");
		if (!shot.isEmpty())
		{
			form->resize(600, 640);  // the whole form in one picture
			QVERIFY2(form->grab().save(shot), qPrintable(shot));
		}
		QJsonObject args;
		QString error;
		QVERIFY2(form->collect(&args, &error), qPrintable(error));
		QVERIFY2(!args.contains(QStringLiteral("pattern")), "the form still carries the cell's missing pattern");
		QVERIFY2(clickRun(form), "the form has no Run button");
		QTRY_COMPARE_WITH_TIMEOUT(slotState(0, 0).value(QStringLiteral("gain_db")).toDouble(), -6.0, 3000);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

		// The sibling: a cell that plays a MIDI pattern still opens with that pattern id in its form.
		QJsonObject midi = audio;
		midi.insert(QStringLiteral("type"), QStringLiteral("midi"));
		midi.insert(QStringLiteral("pattern"), 0);
		midi.insert(QStringLiteral("source"), QString());
		QWidget midiHost;
		QPointer<CommandForm> midiForm = cellForm(&midiHost, midi, {QStringLiteral("Edit Cell...")});
		QVERIFY2(midiForm != nullptr, "Edit Cell... opened no form for a MIDI cell");
		QJsonObject midiArgs;
		QString midiError;
		QVERIFY2(midiForm->collect(&midiArgs, &midiError), qPrintable(midiError));
		QCOMPARE(midiArgs.value(QStringLiteral("pattern")).toInt(), 0);
		midiForm->close();
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

		// The state the Run left, for the evidence run that asks for it: the cell's playback form starts
		// at the cell's own values, so its Gain (dB) reading -6 is the level the finding's edit saved.
		const QString savedShot = qEnvironmentVariable("ZENE_EDIT_CELL_SAVED_SHOT");
		if (!savedShot.isEmpty())
		{
			QWidget shotHost;
			CommandForm* playback = cellForm(&shotHost, slotState(0, 0),
				{QStringLiteral("Playback and Warp"), QStringLiteral("Gain, Pitch, Loop and Warp...")});
			QVERIFY2(playback != nullptr, "the cell's playback entry opened no form after the gain was saved");
			playback->resize(600, 640);  // the whole form in one picture
			QVERIFY2(playback->grab().save(savedShot), qPrintable(savedShot));
		}
		// ONE honest undo step: a single undo puts the gain back, and the cell is still the audio clip it was.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(slotState(0, 0).value(QStringLiteral("gain_db")).toDouble(), 0.0);
		QCOMPARE(slotState(0, 0).value(QStringLiteral("type")).toString(), QStringLiteral("audio"));
	}

};

QTEST_MAIN(SessionGridViewTest)
#include "SessionGridViewTest.moc"
