/*
 * TouchWorkspaceTest.cpp - Q050-235: the touch workspace's launcher tap targets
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
/*! Q050-235 (touch workspace, stage 1/3): the workspace is an appearance field that applies at once
 *  (a restart reads it too), and in it the launcher's cells, scene buttons and stop buttons - Stop All included - have real hit
 *  rectangles of at least 44 x 44 Qt logical pixels at 100% zoom, not just larger artwork. A press near
 *  a cell's corner still launches it, which is what makes the rectangle the target; the touch workspace
 *  does NOT turn accessible mode on, and choosing another workspace re-sizes the open launcher at once.
 *  The process starts with ui/workspace="touch" in its config, exactly as a restart after the choice.
 */

#include <QtTest>

#include <QAction>
#include <QJsonArray>
#include <QJsonObject>
#include <QLayout>
#include <QMenu>
#include <QTemporaryDir>
#include <QToolButton>
#include <algorithm>
#include <utility>
#include <vector>

#include "Appearance.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "MenuTestSupport.h"
#include "SessionGridView.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;
using lmms::test::menuAction;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! A launcher button's real hit rectangle: the size it is laid out at (never its artwork's).
bool reachesTouchMinimum(const QWidget* button)
{
	return button != nullptr && button->width() >= appearance::touchTargetSide
		&& button->height() >= appearance::touchTargetSide;
}

//! Every launcher button - cells, scene buttons, stop buttons, Stop All and Undo Replace - as laid out now.
std::vector<const QWidget*> launcherButtons(SessionGridView& view)
{
	// A minimum size changed: lay the grid out now. The grid host's own layout is re-laid out by a posted LayoutRequest,
	// so deliver exactly those (no waiting, no timer) rather than leave them for the next event-loop turn.
	QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
	view.layout()->activate();
	std::vector<const QWidget*> out{view.stopAllButton(), view.undoReplaceButton()};
	for (int track = 0; track < 2; ++track)
	{
		out.push_back(view.stopButton(track));
		out.push_back(view.sceneButton(track));
		for (int scene = 0; scene < 2; ++scene) { out.push_back(view.cellButton(track, scene)); }
	}
	return out;
}

bool launcherIsTouch(SessionGridView& view)
{
	const auto buttons = launcherButtons(view);
	return std::all_of(buttons.begin(), buttons.end(), [](const QWidget* button) {
		return button != nullptr && button->minimumHeight() >= appearance::touchTargetSide
			&& (button->isHidden() || reachesTouchMinimum(button));
	});
}

bool launcherIsStandard(SessionGridView& view)
{
	const auto buttons = launcherButtons(view);
	return std::all_of(buttons.begin(), buttons.end(), [](const QWidget* button) {
		return button != nullptr && button->minimumHeight() < appearance::touchTargetSide
			&& (button->isHidden() || button->height() < appearance::touchTargetSide);
	});
}

//! The texts of the entries of @a menu that carry the tick - the one choice in force, when the
//! submenu marks it.
QStringList tickedTexts(QMenu* menu)
{
	QStringList out;
	for (QAction* action : menu->actions())
	{
		if (action->isChecked()) { out.append(action->text().remove(QLatin1Char('&'))); }
	}
	return out;
}

//! The scene engine column @a track is playing, or -1 when it is idle (session.get_state's own reading).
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

} // namespace

class TouchWorkspaceTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		qputenv("HOME", m_home.path().toLocal8Bit());
		qputenv("ZENE_UI_SCALE_FILE", m_home.filePath(QStringLiteral("scale")).toLocal8Bit());
		// The restart after the choice: the config already carries the touch workspace before anything reads it.
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("workspace"), QStringLiteral("touch"));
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
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The started workspace is touch, read once; it is not accessible mode, and it asks for 44 logical pixels.
	void theTouchWorkspaceIsTheStartedOne()
	{
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
		QCOMPARE(appearance::startedWith().workspace, QStringLiteral("touch"));
		QVERIFY(tokens::touchWorkspace());
		QCOMPARE(appearance::options().scale, 1.0);  // 100% global zoom
		QVERIFY(tokens::tapTargetSize() >= appearance::touchTargetSide);
		// Separate preferences: the touch workspace changes no palette, motion or density.
		QVERIFY(!tokens::accessibleMode());
		QVERIFY(!appearance::options().accessible);
	}

	//! Every launcher cell, scene button and stop button - Stop All too - is at least 44 x 44.
	void launcherCellsAndSceneStopActionsReachTheTouchMinimum()
	{
		SessionGridView view;
		view.resize(1024, 768);
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.refresh();
		QTRY_VERIFY(view.cellButton(0, 0) != nullptr && view.cellButton(0, 0)->isVisible());
		for (int track = 0; track < 2; ++track)
		{
			for (int scene = 0; scene < 2; ++scene)
			{
				QToolButton* cell = view.cellButton(track, scene);
				QVERIFY2(reachesTouchMinimum(cell), qPrintable(QStringLiteral("cell %1,%2 is %3x%4")
					.arg(track).arg(scene).arg(cell->width()).arg(cell->height())));
			}
			QToolButton* stop = view.stopButton(track);
			QVERIFY2(reachesTouchMinimum(stop), qPrintable(QStringLiteral("stop %1 is %2x%3")
				.arg(track).arg(stop->width()).arg(stop->height())));
		}
		for (int scene = 0; scene < 2; ++scene)
		{
			QToolButton* launch = view.sceneButton(scene);
			QVERIFY2(reachesTouchMinimum(launch), qPrintable(QStringLiteral("scene %1 is %2x%3")
				.arg(scene).arg(launch->width()).arg(launch->height())));
		}
		QVERIFY2(reachesTouchMinimum(view.stopAllButton()), qPrintable(QStringLiteral("stop all is %1x%2")
			.arg(view.stopAllButton()->width()).arg(view.stopAllButton()->height())));
	}

	//! The rectangle is the target: a press near a cell's top-left corner launches it, not only its centre.
	void aPressNearTheCellCornerLaunchesIt()
	{
		SessionGridView view;
		view.resize(1024, 768);
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.refresh();
		QToolButton* cell = view.cellButton(0, 0);
		QVERIFY(cell != nullptr && cell->width() >= appearance::touchTargetSide);
		QVERIFY(run(QStringLiteral("session.stop_all")).ok);
		QTest::mouseClick(cell, Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
		QTRY_VERIFY_WITH_TIMEOUT(cell->isChecked(), 3000);
		// And a scene button's corner launches its row, while a stop button's corner stops the column.
		QTest::mouseClick(view.sceneButton(0), Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), 0, 3000);
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(1), 0, 3000);
		QTest::mouseClick(view.stopButton(0), Qt::LeftButton, Qt::NoModifier, QPoint(2, 2));
		QTRY_COMPARE_WITH_TIMEOUT(playingScene(0), -1, 3000);
		QCOMPARE(playingScene(1), 0);
	}

	//! The finding: choosing the workspace in Customise > Theme > Workspace re-sizes the launcher that is already
	//! on screen - to Standard and back to Touch - without a restart, and one undo does the same.
	void theRunningLauncherFollowsTheMenuChoice()
	{
		SessionGridView view;
		view.resize(1024, 768);
		view.show();
		QVERIFY(QTest::qWaitForWindowExposed(&view));
		view.refresh();
		QVERIFY2(launcherIsTouch(view), "the process starts in the touch workspace");

		QMenu menu;
		populateCustomiseExtras(&menu);
		QAction* standard = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace"), QStringLiteral("Standard")});
		QAction* touch = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace"), QStringLiteral("Touch")});
		QVERIFY(standard != nullptr && touch != nullptr);

		standard->trigger();
		QVERIFY2(launcherIsStandard(view), "choosing Standard shrinks the launcher that is already open");
		QVERIFY(!tokens::touchWorkspace());
		touch->trigger();
		QVERIFY2(launcherIsTouch(view), "choosing Touch again enlarges it again");
		QVERIFY(tokens::touchWorkspace());

		standard->trigger();
		QVERIFY(launcherIsStandard(view));
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // back to touch: undo re-sizes it too
		QVERIFY(launcherIsTouch(view));
	}

	//! The GUI entry point: Customise > Theme > Workspace lists the choices and runs the same command;
	//! one undo puts the prior choice back, and the change applies to the running interface at once.
	void theMenuChoosesTheWorkspaceThroughTheCommand()
	{
		QMenu menu;
		populateCustomiseExtras(&menu);
		QAction* standard = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace"),
			QStringLiteral("Standard")});
		QAction* touch = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace"), QStringLiteral("Touch")});
		QVERIFY2(standard != nullptr && touch != nullptr, "Customise > Theme > Workspace should offer both choices");
		QCOMPARE(standard->property("controlCommand").toString(), QStringLiteral("window.appearance"));
		QCOMPARE(touch->property("controlCommand").toString(), QStringLiteral("window.appearance"));

		standard->trigger();
		QCOMPARE(appearance::options().workspace, QStringLiteral("standard"));
		QCOMPARE(appearance::startedWith().workspace, QStringLiteral("touch"));  // this run started in touch...
		QVERIFY(!tokens::touchWorkspace());                                     // ...and now draws standard
		const ControlResult read = run(QStringLiteral("window.appearance"));
		QVERIFY2(read.ok, qPrintable(read.errorMessage));
		QCOMPARE(read.result.value(QStringLiteral("workspace")).toString(), QStringLiteral("standard"));
		QCOMPARE(read.result.value(QStringLiteral("workspace_applies")).toString(), QStringLiteral("now"));
		QVERIFY(!read.result.value(QStringLiteral("restart_pending")).toBool());  // the workspace needs no restart

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
		// And the choice was written to the user's config now, not only at quit.
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("workspace")), QStringLiteral("touch"));
	}

	//! The submenu says which workspace is chosen: the tick follows the choice, and undo, when the
	//! submenu is opened - the menu is built once, so it reads the preference as it shows.
	void theWorkspaceSubmenuTicksTheChoiceInForce()
	{
		QMenu menu;
		populateCustomiseExtras(&menu);
		QAction* entry = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace")});
		QVERIFY2(entry != nullptr && entry->menu() != nullptr, "Customise > Theme > Workspace is missing");
		QMenu* workspace = entry->menu();
		// This process's config says touch before any menu exists, and the submenu was built then:
		// opening it says what is in force now, not what was in force when the window was made.
		QCOMPARE(tickedTexts(workspace), QStringList{QStringLiteral("Touch")});
		QVERIFY(QMetaObject::invokeMethod(workspace, "aboutToShow"));

		QAction* standard = menuAction(&menu, {QStringLiteral("Theme"), QStringLiteral("Workspace"),
			QStringLiteral("Standard")});
		QVERIFY2(standard != nullptr, "the standard choice is missing");
		QVERIFY2(standard->isCheckable(), "a workspace entry has to be able to show that it is the one in force");
		standard->trigger();
		QCOMPARE(appearance::options().workspace, QStringLiteral("standard"));
		QVERIFY(QMetaObject::invokeMethod(workspace, "aboutToShow"));
		QCOMPARE(tickedTexts(workspace), QStringList{QStringLiteral("Standard")});

		// Set elsewhere - here by undo - the tick still follows the preference, not the last click.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
		QVERIFY(QMetaObject::invokeMethod(workspace, "aboutToShow"));
		QCOMPARE(tickedTexts(workspace), QStringList{QStringLiteral("Touch")});
	}

	//! 'touch' the density value keeps meaning accessible mode; it does not silently become the workspace.
	void theOldTouchDensityStillMeansAccessibleMode()
	{
		const ControlResult set = run(QStringLiteral("window.appearance"), {{QStringLiteral("density"), QStringLiteral("touch")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QVERIFY(appearance::options().accessible);
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!appearance::options().accessible);
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
	}

	//! A workspace name outside the list is refused typed, as the schema promises.
	void anUnknownWorkspaceIsRefused()
	{
		const ControlResult refused = run(QStringLiteral("window.appearance"), {{QStringLiteral("workspace"), QStringLiteral("tablet")}});
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(appearance::options().workspace, QStringLiteral("touch"));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(TouchWorkspaceTest)
#include "TouchWorkspaceTest.moc"
