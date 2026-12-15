/*
 * ArrangerZoomBoundTest.cpp - a step zoom at the end of the zoom range says so instead of a silent no-op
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

/*! gui-1106-menu-navigate-zoom-in: Navigate > Zoom In at the maximum zoom (400 px per bar, which the
 *  arranger can inherit from the saved UI settings) answered success and changed nothing, so the menu
 *  closed with no sign of why. Like zoom_back / zoom_forward with nothing to walk, a step zoom already at
 *  the end it steps toward is now refused, and the menu floats the reason. A step that still moves (even
 *  one clamped onto the bound), a zero step and a pixels_per_bar zoom to the current value stay successes.
 *
 *  gui-1201-menu-navigate-zoom-back: the same refusal must reach the screen in an agent instance that has a
 *  visible window (--control-socket next to a display): a notice is read, not answered. Where no window can
 *  show it (offscreen, a tool embedding the registry) the refusal stays in the log, as before.
 *
 *  gui-1202-menu-navigate-fit-selection: the family's Fit Selection entry asks for the same thing when the
 *  selection is empty ("nothing to fit: the selection is empty"), so the visible-agent-run case pins it too. */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>

#include "ArrangerZoom.h"
#include "AutomatableModel.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MenuBarExtras.h"
#include "SongEditor.h"
#include "TextFloat.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The floating messages on screen (a TextFloat is a top-level window of its own).
QString floated()
{
	QString text;
	for (QWidget* window : QApplication::topLevelWidgets())
	{
		if (dynamic_cast<TextFloat*>(window) == nullptr) { continue; }
		for (QLabel* label : window->findChildren<QLabel*>()) { text += label->text() + QLatin1Char(' '); }
	}
	return text;
}

void closeFloats()
{
	for (QWidget* window : QApplication::topLevelWidgets())
	{
		if (dynamic_cast<TextFloat*>(window) != nullptr) { window->close(); delete window; }
	}
}

QAction* navigateAction(const QString& text)
{
	QMenu* menu = installNavigateMenu(getGUI()->mainWindow()->menuBar());
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! A view that was never zoomed: nothing to walk back to, nothing to walk forward to. Asserted, not assumed,
//! so a case that starts after another one's zoom fails loudly instead of testing a different state (the
//! walks are process-wide, ArrangerZoom.cpp, and the cases below zoom).
void requireFreshZoomWalk()
{
	QCOMPARE(arrangerzoom::historySize(), 0);
	QCOMPARE(arrangerzoom::forwardSize(), 0);
}

//! Nothing is selected, so Fit Selection has nothing to fit. Read through the same seam the command reads
//! (ArrangerZoom.h), so a case that starts after a range or clip was selected fails loudly instead of
//! testing a different state.
void requireNothingSelected(SongEditor* editor)
{
	tick_t begin = 0;
	tick_t end = 0;
	QVERIFY2(!arrangerzoom::selectionSpan(editor, &begin, &end), "something is already selected: Fit Selection would fit it");
}

/*! The finding's session: an agent drove this instance (--control-socket), so nobody can answer a dialog,
 *  but it runs on a display, so a notice can be read. Restores both flags however the case ends. */
struct AgentOnADisplay
{
	AgentOnADisplay() :
		m_headless(ControlRegistry::instance()->isHeadless()),
		m_display(ControlRegistry::instance()->isDisplayAvailable())
	{
		ControlRegistry::instance()->setHeadless(true);
		ControlRegistry::instance()->setDisplayAvailable(true);
	}
	~AgentOnADisplay()
	{
		ControlRegistry::instance()->setHeadless(m_headless);
		ControlRegistry::instance()->setDisplayAvailable(m_display);
	}

private:
	bool m_headless;
	bool m_display;
};

//! Trigger @a text's Navigate entry and answer what it floated.
QString triggerNavigate(const QString& text)
{
	QAction* action = navigateAction(text);
	if (action == nullptr) { return QStringLiteral("<no such Navigate entry: %1>").arg(text); }
	action->trigger();
	QCoreApplication::processEvents();
	return floated();
}

} // namespace

class ArrangerZoomBoundTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		ControlRegistry::instance()->setHeadless(false);  // the offscreen platform is a display: a refusal is shown
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
		m_editor = getGUI()->songEditor()->m_editor;
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init() { closeFloats(); }

	//! The finding's repro: a fresh view has no earlier zoom, and an agent instance with a visible window
	//! (--control-socket on a display) must see Navigate > Zoom Back refuse out loud (gui-1201). Declared
	//! before the cases below so the walk starts empty; requireFreshZoomWalk keeps that honest.
	void zoomBackWithoutHistoryFloatsItsRefusalInAVisibleAgentRun()
	{
		requireFreshZoomWalk();
		AgentOnADisplay agentRun;
		IntModel* model = m_editor->zoomingModel();
		const int before = model->value();
		const QString shown = triggerNavigate(QObject::tr("Zoom Back"));
		QCOMPARE(model->value(), before);
		QVERIFY2(shown.contains(QStringLiteral("no earlier zoom")),
			qPrintable(QStringLiteral("a visible agent run floated '%1'").arg(shown)));
	}

	//! The other side of the same walk, so the siblings of the refused step stay consistent.
	void zoomForwardWithoutHistoryFloatsItsRefusalInAVisibleAgentRun()
	{
		requireFreshZoomWalk();
		AgentOnADisplay agentRun;
		IntModel* model = m_editor->zoomingModel();
		const int before = model->value();
		const QString shown = triggerNavigate(QObject::tr("Zoom Forward"));
		QCOMPARE(model->value(), before);
		QVERIFY2(shown.contains(QStringLiteral("no later zoom")),
			qPrintable(QStringLiteral("a visible agent run floated '%1'").arg(shown)));
	}

	//! No display to put a notice on (a tool embedding the registry, an offscreen run): nothing floats, as
	//! before; the refusal is the log line logHeadlessRefusal writes. The zoom model is untouched either way.
	void aRefusalWithoutADisplayFloatsNothing()
	{
		requireFreshZoomWalk();
		ControlRegistry* registry = ControlRegistry::instance();
		const bool headless = registry->isHeadless();
		const bool display = registry->isDisplayAvailable();
		registry->setHeadless(true);           // an agent instance ...
		registry->setDisplayAvailable(false);  // ... with no display at all
		const int before = m_editor->zoomingModel()->value();
		const QString shown = triggerNavigate(QObject::tr("Zoom Back"));
		registry->setHeadless(headless);
		registry->setDisplayAvailable(display);
		QCOMPARE(m_editor->zoomingModel()->value(), before);
		QVERIFY2(shown.isEmpty(), qPrintable(QStringLiteral("with no display it floated '%1'").arg(shown)));
	}

	//! The finding's repro (gui-1202): nothing is selected, so Navigate > Fit Selection refuses - and an agent
	//! instance with a visible window (--control-socket next to a display) must say so, as Zoom Back does. A
	//! refusal writes nothing: the zoom stays where it was.
	void fitSelectionWithNothingSelectedFloatsItsRefusalInAVisibleAgentRun()
	{
		requireNothingSelected(m_editor);
		AgentOnADisplay agentRun;
		IntModel* model = m_editor->zoomingModel();
		const int before = model->value();
		const QString shown = triggerNavigate(QObject::tr("Fit Selection"));
		QCOMPARE(model->value(), before);
		QVERIFY2(shown.contains(QStringLiteral("nothing to fit")),
			qPrintable(QStringLiteral("a visible agent run floated '%1'").arg(shown)));
	}

	//! The finding's repro: the arranger at 400 px per bar, then Navigate > Zoom In.
	void zoomInAtTheMaximumIsRefusedAndSaysSo()
	{
		IntModel* model = m_editor->zoomingModel();
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 400}}).ok);
		QCOMPARE(model->value(), model->maxValue());

		const ControlResult refused = run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("step"), 4}});
		QVERIFY2(!refused.ok, "a zoom in at the maximum answered success without changing the view");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("maximum")), qPrintable(refused.errorMessage));
		QCOMPARE(model->value(), model->maxValue());

		QAction* zoomIn = navigateAction(QObject::tr("Zoom In"));
		QVERIFY(zoomIn != nullptr);
		zoomIn->trigger();
		QCoreApplication::processEvents();
		QVERIFY2(floated().contains(QStringLiteral("maximum")), qPrintable(QStringLiteral("floated: '%1'").arg(floated())));
		QCOMPARE(model->value(), model->maxValue());
	}

	//! The mirror end: Zoom Out at the minimum.
	void zoomOutAtTheMinimumIsRefused()
	{
		IntModel* model = m_editor->zoomingModel();
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 4}}).ok);
		QCOMPARE(model->value(), model->minValue());
		const ControlResult refused = run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("step"), -4}});
		QVERIFY2(!refused.ok, "a zoom out at the minimum answered success without changing the view");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("minimum")), qPrintable(refused.errorMessage));
		QCOMPARE(model->value(), model->minValue());
		// Zooming the other way from the bound still works.
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("step"), 4}}).ok);
		QCOMPARE(model->value(), model->minValue() + 4);
	}

	//! What still succeeds: a step clamped onto the bound (it moves), a zero step, and an absolute zoom to
	//! the value already in force (the presets and the view memory restore).
	void movingClampedZeroAndAbsoluteZoomsStaySuccesses()
	{
		IntModel* model = m_editor->zoomingModel();
		model->setValue(model->maxValue() - 1);
		const ControlResult clamped = run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("step"), 4}});
		QVERIFY2(clamped.ok, qPrintable(clamped.errorMessage));
		QCOMPARE(model->value(), model->maxValue());
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("step"), 0}}).ok);
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 400}}).ok);
		QCOMPARE(model->value(), model->maxValue());
	}

	/*! new-p14-396: a wheel burst that comes back to the zoom it started at leaves nothing to go back to. One notch
	 *  in and one back out are one gesture, so the walk must not keep the extent the burst started from - a Zoom Back
	 *  onto it would answer the zoom the view is already at. Turns are driven with the seam's idle times, so which
	 *  turns are one gesture is fixed by the test and not by the wall clock. */
	void aWheelBurstThatComesBackLeavesNothingToGoBackTo()
	{
		const tick_t anchor = 0;
		IntModel* model = m_editor->zoomingModel();
		// The finding's starting zoom, 300 px a bar, which leaves the extent before it in the walk.
		const int earlier = model->value();
		QVERIFY(run(QStringLiteral("arrangement.zoom"), {{QStringLiteral("pixels_per_bar"), 300}}).ok);
		const int start = model->value();
		QVERIFY2(start != earlier, "the setup zoom did not move the view");
		QVERIFY2(start + arrangerzoom::WheelNotchSteps <= model->maxValue(),
			"the setup zoom leaves no room for a notch in");
		const int history = arrangerzoom::historySize();
		QVERIFY2(history >= 1, "the setup zoom left no earlier extent to walk back to");

		// The finding's burst: one notch in and one back out, both turns of one gesture (idle 0 between them).
		arrangerzoom::wheelZoomAfterIdle(m_editor, 120, false, anchor, arrangerzoom::WheelBurstMs + 1);
		QCOMPARE(model->value(), start + arrangerzoom::WheelNotchSteps);
		arrangerzoom::wheelZoomAfterIdle(m_editor, -120, false, anchor, 0);
		QCOMPARE(model->value(), start);
		QCOMPARE(arrangerzoom::historySize(), history);

		// Zoom Back steps over the extent the burst started from instead of staying where the view already is.
		QVERIFY(run(QStringLiteral("arrangement.zoom_back")).ok);
		QCOMPARE(model->value(), earlier);

		// The sibling: a gesture that ends away from where it started still leaves its one extent to go back to.
		const int walkedBack = arrangerzoom::historySize();
		arrangerzoom::wheelZoomAfterIdle(m_editor, -120, false, anchor, arrangerzoom::WheelBurstMs + 1);
		QCOMPARE(model->value(), earlier - arrangerzoom::WheelNotchSteps);
		QCOMPARE(arrangerzoom::historySize(), walkedBack + 1);
		QVERIFY(run(QStringLiteral("arrangement.zoom_back")).ok);
		QCOMPARE(model->value(), earlier);
	}

private:
	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
};

QTEST_MAIN(ArrangerZoomBoundTest)
#include "ArrangerZoomBoundTest.moc"
