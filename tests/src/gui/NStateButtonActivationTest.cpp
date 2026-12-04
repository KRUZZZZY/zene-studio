/*
 * NStateButtonActivationTest.cpp - a multi-state button advances on every way of activating it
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

/*! cluster gui-1030-main-loop-points: the timeline's "Loop points" button (an NStateButton) advanced
 *  its state only in mousePressEvent, so the activations that never press the mouse - the accessible
 *  button action (QAbstractButton::click()), the keyboard's Space - emitted clicked() and left the
 *  state, the Timeline's loop flag and the ruler unchanged. Each path is driven here on the real
 *  toolbar TimeLineWidget::addToolButtons builds, and the mouse path is held so it still advances
 *  exactly once per click. */

#include <QtTest>

#include <QAccessible>
#include <QApplication>
#include <QHelpEvent>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>

#include <memory>

#include "Engine.h"
#include "NStateButton.h"
#include "Song.h"
#include "TimeLineWidget.h"
#include "Timeline.h"

using namespace lmms;
using namespace lmms::gui;

class NStateButtonActivationTest : public QObject
{
	Q_OBJECT

private:
	static void addTwoStates(NStateButton& button)
	{
		QPixmap off(16, 16);
		off.fill(Qt::black);
		QPixmap on(16, 16);
		on.fill(Qt::white);
		button.addState(off);
		button.addState(on);
	}

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void init()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		timeline.setLoopEnabled(false);
		m_ruler = std::make_unique<TimeLineWidget>(0, 0, 16.f, timeline, TimePos(0), nullptr);
		m_bar = std::make_unique<QToolBar>();
		m_ruler->addToolButtons(m_bar.get());
		m_loop = nullptr;
		for (auto* button : m_bar->findChildren<NStateButton*>())
		{
			if (button->accessibleName() == QStringLiteral("Loop points")) { m_loop = button; }
		}
		QVERIFY2(m_loop, "the toolbar has no 'Loop points' button");
		QCOMPARE(m_loop->state(), 0);
		QVERIFY(!timeline.loopEnabled());
	}

	void cleanup()
	{
		m_loop = nullptr;
		m_bar.reset();
		m_ruler.reset();
	}

	// The finding: the accessible button action is QAbstractButton::click().
	void anAccessibleActivationEnablesTheLoop()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		QSignalSpy changed(m_loop, &NStateButton::changedState);

		m_loop->click();
		QCOMPARE(m_loop->state(), 1);
		QVERIFY(timeline.loopEnabled());
		QCOMPARE(changed.count(), 1);

		m_loop->click();  // and a second activation turns it off again
		QCOMPARE(m_loop->state(), 0);
		QVERIFY(!timeline.loopEnabled());
	}

	// The keyboard path into the same handler: Space on the focused button.
	void theSpaceKeyEnablesTheLoop()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		QTest::keyClick(m_loop, Qt::Key_Space);
		QCOMPARE(m_loop->state(), 1);
		QVERIFY(timeline.loopEnabled());
	}

	// The mouse path must keep advancing exactly once per click (not zero, not twice).
	void aMouseClickAdvancesExactlyOneState()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		QSignalSpy changed(m_loop, &NStateButton::changedState);

		QTest::mouseClick(m_loop, Qt::LeftButton);
		QCOMPARE(m_loop->state(), 1);
		QVERIFY(timeline.loopEnabled());
		QCOMPARE(changed.count(), 1);

		QTest::mouseClick(m_loop, Qt::LeftButton);
		QCOMPARE(m_loop->state(), 0);
		QVERIFY(!timeline.loopEnabled());
	}

	// Only the left button activates it: a right click does not move the state.
	void aRightClickLeavesTheStateAlone()
	{
		QTest::mouseClick(m_loop, Qt::RightButton);
		QCOMPARE(m_loop->state(), 0);
	}

	// The timeline's own change (a loop toggled from the ruler's menu) still drives the button.
	void aTimelineChangeStillMovesTheButton()
	{
		Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		timeline.setLoopEnabled(true);
		QCOMPARE(m_loop->state(), 1);
		m_loop->click();
		QCOMPARE(m_loop->state(), 0);
		QVERIFY(!timeline.loopEnabled());
	}

	// The other multi-state buttons share the class: the three-state auto-scroll cycles by click().
	void aThreeStateButtonCyclesThroughAllItsStates()
	{
		NStateButton* scroll = nullptr;
		for (auto* button : m_bar->findChildren<NStateButton*>())
		{
			if (button->accessibleName() != QStringLiteral("Loop points") && button->toolTip().contains(QStringLiteral("scroll"), Qt::CaseInsensitive))
			{
				scroll = button;
			}
		}
		QVERIFY2(scroll, "no auto-scroll button");
		const int start = scroll->state();
		scroll->click();
		QCOMPARE(scroll->state(), (start + 1) % 3);
		scroll->click();
		scroll->click();
		QCOMPARE(scroll->state(), start);
	}

	static QPixmap plainIcon()
	{
		QPixmap pixmap(16, 16);
		pixmap.fill(Qt::gray);
		return pixmap;
	}

	static void addStateWithToolTip(NStateButton& button, const QString& toolTip)
	{
		button.addState(plainIcon(), toolTip);
	}

	//! What the button shows on hover and what a screen reader announces are the same text.
	static void checkToolTipAndName(const NStateButton& button, const QString& expected)
	{
		QCOMPARE(button.toolTip(), expected);
		QCOMPARE(button.accessibleName(), expected);
	}

	//! Writes the tooltip chip the button shows now to the absolute path in ZENE_PROOF_SCREENSHOT, when that
	//! names one. The application's tooltip is a top-level Qt::ToolTip window, which window.screenshot - it
	//! grabs the main window, or the active one - cannot reach, so the chip is grabbed itself.
	static void saveToolTipProof()
	{
		const QString path = qEnvironmentVariable("ZENE_PROOF_SCREENSHOT");
		if (path.isEmpty()) { return; }
		QWidget* chip = nullptr;
		for (QWidget* top : QApplication::topLevelWidgets())
		{
			if ((top->windowFlags() & Qt::WindowType_Mask) == Qt::ToolTip) { chip = top; }
		}
		QVERIFY2(chip != nullptr, "the button shows a tooltip chip");
		const QPixmap image = chip->grab();
		QVERIFY2(image.save(path, "PNG"), qPrintable(path));
		qInfo() << "captured the hovered Loop points tooltip:" << path << image.size();
	}

private slots:
	// The finding: a state with no tooltip of its own shows the general one, so a new general
	// tooltip must reach the button now, not at its next state change.
	void aGeneralToolTipChangeReachesTheCurrentState()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		QSignalSpy changed(&button, &NStateButton::changedState);

		button.setGeneralToolTip(QStringLiteral("Loop points"));
		QCOMPARE(button.state(), 0);
		checkToolTipAndName(button, QStringLiteral("Loop points"));
		QCOMPARE(changed.count(), 0); // nothing but the text moves

		button.setGeneralToolTip(QStringLiteral("Loop points and the play range"));
		checkToolTipAndName(button, QStringLiteral("Loop points and the play range"));
		QCOMPARE(changed.count(), 0);
	}

	// A state's own tooltip wins, exactly as changeState() decides it: the general fallback must
	// not overwrite it now, and a later state change must use the new fallback.
	void aGeneralToolTipChangeKeepsAStateToolTip()
	{
		NStateButton button(nullptr);
		addStateWithToolTip(button, QStringLiteral("Loop points off"));
		addStateWithToolTip(button, QString());
		checkToolTipAndName(button, QStringLiteral("Loop points off"));

		button.setGeneralToolTip(QStringLiteral("Loop points"));
		checkToolTipAndName(button, QStringLiteral("Loop points off"));

		button.changeState(1);
		checkToolTipAndName(button, QStringLiteral("Loop points"));
	}

	// Before the first state there is nothing to refresh: the text is kept for the state to come.
	void aGeneralToolTipBeforeTheFirstStateIsUsedByIt()
	{
		NStateButton button(nullptr);
		QCOMPARE(button.state(), -1);
		button.setGeneralToolTip(QStringLiteral("Loop points"));
		QCOMPARE(button.state(), -1);
		addStateWithToolTip(button, QString());
		checkToolTipAndName(button, QStringLiteral("Loop points"));
	}

	// Clearing the fallback leaves no stale name behind, and the state's own tooltip still wins.
	void aClearedGeneralToolTipLeavesNoStaleName()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.setGeneralToolTip(QStringLiteral("Loop points"));
		checkToolTipAndName(button, QStringLiteral("Loop points"));

		button.setGeneralToolTip(QString());
		QVERIFY(button.toolTip().isEmpty());
		QVERIFY(button.accessibleName().isEmpty());
	}

	// The production button: the timeline's Loop points, whose two states carry no tooltip of their own.
	void theTimelineLoopButtonFollowsAGeneralToolTipChange()
	{
		QCOMPARE(m_loop->state(), 0);
		const QString hoveredBefore = m_loop->toolTip();
		m_loop->setGeneralToolTip(QStringLiteral("Loop points of the play range"));
		QCOMPARE(m_loop->toolTip(), QStringLiteral("Loop points of the play range"));
		QCOMPARE(m_loop->accessibleName(), QStringLiteral("Loop points of the play range"));

		// What a person sees: the application's own tooltip path for this button now shows the new text.
		QHelpEvent help(QEvent::ToolTip, QPoint(5, 5), m_loop->mapToGlobal(QPoint(5, 5)));
		QApplication::sendEvent(m_loop, &help);
		QVERIFY2(hoveredBefore != QToolTip::text(), qPrintable(hoveredBefore));
		QCOMPARE(QToolTip::text(), QStringLiteral("Loop points of the play range"));
		saveToolTipProof();
		QToolTip::hideText();
	}

	// The finding: QAbstractButton::click() (no mouse event) must advance the state.
	void programmaticClickAdvancesTheState()
	{
		NStateButton button(nullptr);
		button.setGeneralToolTip("Loop points");
		addTwoStates(button);
		QSignalSpy spy(&button, &NStateButton::changedState);
		QCOMPARE(button.state(), 0);

		button.click();
		QCOMPARE(button.state(), 1);
		QCOMPARE(spy.count(), 1);
		QCOMPARE(spy.at(0).at(0).toInt(), 1);

		button.click();
		QCOMPARE(button.state(), 0);
		QCOMPARE(spy.count(), 2);
	}

	// The accessibility press action, the path Luna's sweep drove.
	void accessiblePressActionAdvancesTheState()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.show();
		QAccessibleInterface* iface = QAccessible::queryAccessibleInterface(&button);
		QVERIFY(iface != nullptr);
		QAccessibleActionInterface* actions = iface->actionInterface();
		QVERIFY(actions != nullptr);
		QVERIFY(actions->actionNames().contains(QAccessibleActionInterface::pressAction()));

		actions->doAction(QAccessibleActionInterface::pressAction());
		QCOMPARE(button.state(), 1);
	}

	// Keyboard activation (Space) goes through click() as well.
	void spaceKeyAdvancesTheState()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		QTest::keyClick(&button, Qt::Key_Space);
		QCOMPARE(button.state(), 1);
	}

	// A mouse click still advances exactly once, at press time as before.
	void mouseClickAdvancesExactlyOnce()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.resize(20, 20);
		QSignalSpy spy(&button, &NStateButton::changedState);

		QTest::mousePress(&button, Qt::LeftButton, {}, QPoint(5, 5));
		QCOMPARE(button.state(), 1);
		QTest::mouseRelease(&button, Qt::LeftButton, {}, QPoint(5, 5));
		QCOMPARE(button.state(), 1);
		QCOMPARE(spy.count(), 1);
	}

	// A press released off the button keeps its press-time advance (no clicked()), and the
	// next programmatic activation is not swallowed.
	void pressReleasedOffTheButtonDoesNotSwallowTheNextClick()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.resize(20, 20);

		QTest::mousePress(&button, Qt::LeftButton, {}, QPoint(5, 5));
		QTest::mouseRelease(&button, Qt::LeftButton, {}, QPoint(200, 200));
		QCOMPARE(button.state(), 1);

		button.click();
		QCOMPARE(button.state(), 0);
	}

	// If the button is disabled before release, QAbstractButton consumes that event without
	// calling mouseReleaseEvent(); the interrupted mouse gesture must not poison the next click.
	void disabledDuringMousePressDoesNotSwallowTheNextClick()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.resize(20, 20);

		QTest::mousePress(&button, Qt::LeftButton, {}, QPoint(5, 5));
		QCOMPARE(button.state(), 1);
		button.setEnabled(false);
		QTest::mouseRelease(&button, Qt::LeftButton, {}, QPoint(5, 5));
		button.setEnabled(true);

		button.click();
		QCOMPARE(button.state(), 0);
	}

	// A right click does not advance on any path.
	void rightClickDoesNotAdvance()
	{
		NStateButton button(nullptr);
		addTwoStates(button);
		button.resize(20, 20);
		QTest::mouseClick(&button, Qt::RightButton, {}, QPoint(5, 5));
		QCOMPARE(button.state(), 0);
	}

	// A button with no states ignores activation.
	void emptyButtonIgnoresActivation()
	{
		NStateButton button(nullptr);
		button.click();
		QCOMPARE(button.state(), -1);
	}
private:
	std::unique_ptr<TimeLineWidget> m_ruler;
	std::unique_ptr<QToolBar> m_bar;
	NStateButton* m_loop = nullptr;
};

QTEST_MAIN(NStateButtonActivationTest)
#include "NStateButtonActivationTest.moc"
