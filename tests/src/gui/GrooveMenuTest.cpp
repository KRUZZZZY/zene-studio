/*
 * GrooveMenuTest.cpp - the piano roll's Groove menu extracts, applies and quantises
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Over a real clip of swung notes: Extract groove... puts a named groove in the pool
 *  (groove.list lists it), the rebuilt menu offers it under Apply groove and applying it to a
 *  straight clip at 100 % moves notes, and Quantize with strength... at 100 % puts a late note back
 *  on the grid - each through its groove.* command. A command that REFUSES (an empty clip carries
 *  no note a groove can be measured from) says so: the refusal is shown to the person who asked
 *  for it, not swallowed. The test runs the REAL application, because the refusal is shown the
 *  way the interface shows it - as a floating message over the main window. */

#include <QtTest>

#include <algorithm>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QMenuBar>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QMenuBar>
#include <QScreen>
#include <QMenuBar>
#include <QScreen>
#include <QScreen>
#include <QScreen>
#include <QMenuBar>
#include <QRect>
#include <QMenuBar>
#include <QMenuBar>
#include <QMenuBar>
#include <QMenuBar>
#include <QScreen>
#include <QTemporaryDir>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GrooveMenu.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MenuBarExtras.h"
#include "MidiClip.h"
#include "Note.h"
#include "ShellSelection.h"
#include "Song.h"
#include "TextFloat.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QAction* named(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
		if (action->menu() != nullptr)
		{
			if (QAction* inner = named(action->menu(), text)) { return inner; }
		}
	}
	return nullptr;
}

MidiClip* clipWith(const std::vector<int>& positions)
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	for (int position : positions) { clip->addNote(Note(TimePos(6), TimePos(position), 60, 100), false); }
	return clip;
}

std::vector<int> positionsOf(const MidiClip* clip)
{
	std::vector<int> out;
	for (const Note* note : clip->notes()) { out.push_back(note->pos().getTicks()); }
	return out;
}

bool allDisabled(QMenu* menu)
{
	for (QAction* action : menu->actions())
	{
		if (action->isEnabled()) { return false; }
		if (action->menu() != nullptr && !allDisabled(action->menu())) { return false; }
	}
	return true;
}

void saveGrooveEvidence(QMenu* menu, QWidget* host)
{
	const QString path = qEnvironmentVariable("ZENE_EVIDENCE_PNG");
	if (path.isEmpty() || menu == nullptr || host == nullptr) { return; }
	menu->popup(host->mapToGlobal(QPoint(10, 10)));
	QCoreApplication::processEvents();
	if (!menu->isVisible()) { return; }
	QImage image(menu->size(), QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter painter(&image);
	menu->render(&painter);
	painter.end();
	image.save(path, "PNG");
	menu->close();
}

/*! What the floating messages over the main window say - one label's text per line.
 *  They are how the interface tells a person what a command answered, so they are
 *  what the test reads to know the refusal was not swallowed. */
QString messagesShown()
{
	QString text;
	for (TextFloat* message : getGUI()->mainWindow()->findChildren<TextFloat*>())
	{
		for (QLabel* label : message->findChildren<QLabel*>()) { text += label->text() + QLatin1Char('\n'); }
	}
	return text;
}

//! Where the window a floating message floats over sits (the message's own place is its frameGeometry()).
QRect globalRect(const QWidget* widget) { return QRect(widget->mapToGlobal(QPoint(0, 0)), widget->size()); }

//! The first floating message over the main window (they are children of it).
TextFloat* firstMessage() { return getGUI()->mainWindow()->findChild<TextFloat*>(); }

/*! gui-1129: what a Help > Accessibility Check run leaves to read. The report window names itself
 *  "accessibilityReport" (AccessibilityReportWindow), so the test finds it without depending on the class:
 *  what matters is that a window of the main window keeps the answer, not the notice's eight seconds. */
QList<QWidget*> reportsOf(MainWindow* window)
{
	QList<QWidget*> found;
	for (QWidget* child : window->findChildren<QWidget*>(QStringLiteral("accessibilityReport"))) { found.append(child); }
	return found;
}

//! The one report window (null when there is none, or more than one).
QWidget* theReport(MainWindow* window)
{
	const QList<QWidget*> found = reportsOf(window);
	return found.size() == 1 ? found.first() : nullptr;
}

//! Every line the report shows, read the way a person copying it reads it.
QString reportText(QWidget* report)
{
	QString text;
	for (QPlainTextEdit* view : report->findChildren<QPlainTextEdit*>()) { text += view->toPlainText() + QLatin1Char('\n'); }
	return text.trimmed();
}

//! True when @a text names each of the audit's five checks with a count.
bool namesEveryCheck(const QString& text)
{
	for (const QString& counted : {QStringLiteral("Name"), QStringLiteral("Role"), QStringLiteral("Value"),
		QStringLiteral("Focus"), QStringLiteral("Duplicates")})
	{
		if (!text.contains(counted + QLatin1Char(':'))) { return false; }
	}
	return true;
}

//! The floating message a click added (the notices are children of the main window).
TextFloat* messageAddedTo(MainWindow* window, const QList<TextFloat*>& before)
{
	TextFloat* added = nullptr;
	for (TextFloat* message : window->findChildren<TextFloat*>()) { if (!before.contains(message)) { added = message; } }
	return added;
}

//! The person's path to an entry: open its menu, click the entry, let the menu's close settle.
void clickInOpenMenu(QMenu* menu, QAction* entry, QWidget* window)
{
	menu->popup(window->mapToGlobal(QPoint(10, 10)));
	QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(entry).center());
	QCoreApplication::processEvents();
}

//! The report as it renders, for the run's evidence: written only when the run names a PNG. Never an assertion.
void saveReportShot(QWidget* report)
{
	const QString path = qEnvironmentVariable("ZENE_EVIDENCE_PNG");
	if (!path.isEmpty()) { report->grab().save(path, "PNG"); }
}

//! The product's Window menu, installed the way the product installs it (WorkspaceMenus.cpp installWorkspaceMenus,
//! which the shell runs when the main window is first shown). The Channel Load entry's host is then the main window -
//! the same host the person's click resolves to - so triggering the entry is the person's path, not a direct call.
QMenu* windowMenu(MainWindow* window)
{
	installWorkspaceMenus(window->menuBar());
	for (QAction* top : window->menuBar()->actions())
	{
		if (top->menu() != nullptr && top->menu()->objectName() == QStringLiteral("workspaceMenu")) { return top->menu(); }
	}
	return nullptr;
}

} // namespace

class GrooveMenuTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_home;

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		// The offscreen platform IS a display here (the platform plugin answers "offscreen",
		// which is a display a person cannot click on but a message can be shown over), so
		// the registry is told there is somebody to show a refusal to.
		ControlRegistry::instance()->setHeadless(false);
	}

	void cleanupTestCase()
	{
		setGroovePrompts({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void extractApplyAndQuantize()
	{
		// Swung sixteenths: every second one late by 4 ticks.
		MidiClip* swung = clipWith({0, 16, 24, 40, 48, 64, 72, 88});
		setGroovePrompts({[] { return std::optional<QString>(QStringLiteral("Swing")); },
			[](const QString&) { return std::optional<double>(100.0); }});
		const MidiClip* current = swung;
		QMenu* menu = makeGrooveMenu([&current] { return current; }, [] { return 12; }, nullptr);
		named(menu, QMenu::tr("Extract groove from this clip..."))->trigger();
		const QJsonArray pool = ControlRegistry::instance()->invoke(QStringLiteral("groove.list"), QJsonObject{})
			.result.value(QStringLiteral("templates")).toArray();
		QCOMPARE(pool.size(), 1);

		MidiClip* straight = clipWith({0, 12, 24, 36, 48, 60, 72, 84});
		current = straight;
		emit menu->aboutToShow();
		QAction* swing = named(menu, QStringLiteral("Swing"));
		QVERIFY2(swing != nullptr, "the pooled groove is not under Apply groove");
		const auto before = positionsOf(straight);
		swing->trigger();
		QVERIFY2(positionsOf(straight) != before, "applying the groove moved no note");

		MidiClip* late = clipWith({0, 15, 24});
		current = late;
		emit menu->aboutToShow();
		named(menu, QMenu::tr("Quantize with strength..."))->trigger();
		QCOMPARE(positionsOf(late), (std::vector<int>{0, 12, 24}));
		delete menu;
	}

	//! A notice floated over a top-level window (the main window a menu command passes as host) must land
	//! inside that window: beside it (width + 2) it is off the right edge, where nobody sees it.
	void aNoticeOverTheMainWindowLandsInsideIt()
	{
		QWidget* window = getGUI()->mainWindow();
		const QRect hostRect(window->mapToGlobal(QPoint(0, 0)), window->size());
		TextFloat* notice = TextFloat::displayMessage(QStringLiteral("Next Clip"),
			QStringLiteral("no clip is selected"), QPixmap(), 60000, window);
		const QRect noticeRect(notice->pos(), notice->size());
		notice->close();
		QVERIFY2(hostRect.contains(noticeRect),
			qPrintable(QStringLiteral("notice %1,%2 %3x%4 is outside the window %5,%6 %7x%8")
				.arg(noticeRect.x()).arg(noticeRect.y()).arg(noticeRect.width()).arg(noticeRect.height())
				.arg(hostRect.x()).arg(hostRect.y()).arg(hostRect.width()).arg(hostRect.height())));
	}

	//! A plain child widget keeps the old placement: just right of it, at its top.
	void aNoticeBesideAWidgetStaysBesideIt()
	{
		QWidget child(getGUI()->mainWindow());
		child.setGeometry(10, 10, 40, 20);
		TextFloat* notice = TextFloat::displayMessage(QStringLiteral("t"), QStringLiteral("m"), QPixmap(), 60000, &child);
		const QPoint expected = child.mapToGlobal(QPoint(0, 0)) + QPoint(child.width() + 2, 0);
		const QPoint got = notice->pos();
		notice->close();
		QCOMPARE(got, expected);
	}

	void staysUsableAfterAClipBecomesAvailable()
	{
		// new-p15-72: the menu is built while no clip is open. It must stay
		// openable (enabled) with its actions disabled, never self-locked.
		const MidiClip* current = nullptr;
		QWidget* host = getGUI()->mainWindow();
		QMenu* menu = makeGrooveMenu([&current] { return current; }, [] { return 12; }, host);
		QVERIFY2(menu->isEnabled(), "Groove menu is disabled while no clip is open");
		QVERIFY2(menu->menuAction()->isEnabled(), "Groove menuAction is disabled while no clip is open");
		QVERIFY2(!menu->actions().isEmpty(), "Groove menu is empty while no clip is open");
		QVERIFY2(allDisabled(menu), "a Groove action is enabled while no clip is open");
		// Drive the real widget: open it with the mouse, keep the picture for
		// the run, then close it. Opening runs populate() via aboutToShow.
		menu->popup(host->mapToGlobal(QPoint(10, 10)));
		QCoreApplication::processEvents();  // queued open; populate() may run
		if (menu->isVisible())
		{
			saveGrooveEvidence(menu, host);
		}
		if (menu->isVisible()) { menu->close(); }
		// Triggering the open menu already ran populate() on aboutToShow.
		QVERIFY2(menu->isEnabled(), "Groove menu was disabled by opening it with no clip");

		// A clip appears later: the same menu must repopulate.
		MidiClip* real = clipWith({0, 12, 24});
		current = real;
		emit menu->aboutToShow();
		QAction* extract = named(menu, QMenu::tr("Extract groove from this clip..."));
		QVERIFY2(extract != nullptr, "Extract groove is missing after a clip became available");
		QVERIFY2(extract->isEnabled(), "Extract groove is disabled with a clip available");
		QCOMPARE(extract->data().toString(), QStringLiteral("groove.extract"));
		QAction* quantize = named(menu, QMenu::tr("Quantize with strength..."));
		QVERIFY2(quantize != nullptr && quantize->isEnabled(), "Quantize is missing or disabled with a clip");
		QCOMPARE(quantize->data().toString(), QStringLiteral("groove.quantize"));
		delete menu;
	}
	void triggerWithNoClipDoesNothing()
	{
		// new-p15-72: actions built while a clip exists, triggered after the
		// clip goes away, must no-op silently (no prompt, no refusal float).
		MidiClip* real = clipWith({0, 12, 24});
		const MidiClip* current = real;
		setGroovePrompts({[] { return std::optional<QString>(QStringLiteral("Nope")); },
			[](const QString&) { return std::optional<double>(100.0); }});
		QMenu* menu = makeGrooveMenu([&current] { return current; }, [] { return 12; }, getGUI()->mainWindow());
		for (TextFloat* old : getGUI()->mainWindow()->findChildren<TextFloat*>()) { delete old; }
		QAction* extract = named(menu, QMenu::tr("Extract groove from this clip..."));
		QVERIFY(extract != nullptr);
		const QJsonArray poolBefore = ControlRegistry::instance()->invoke(QStringLiteral("groove.list"), QJsonObject{})
			.result.value(QStringLiteral("templates")).toArray();
		// Flush queued start-up work first (it can float a notice on the first
		// event pass), clear it, then the trigger must add nothing.
		QCoreApplication::processEvents();
		for (TextFloat* old : getGUI()->mainWindow()->findChildren<TextFloat*>()) { delete old; }
		QCoreApplication::processEvents();
		QVERIFY2(getGUI()->mainWindow()->findChildren<TextFloat*>().isEmpty(),
			qPrintable(QStringLiteral("floats already exist before the trigger: %1").arg(messagesShown())));
		current = nullptr;
		extract->trigger();
		QCoreApplication::processEvents();
		QVERIFY2(getGUI()->mainWindow()->findChildren<TextFloat*>().isEmpty(),
			qPrintable(QStringLiteral("triggering an action with no clip showed this: %1").arg(messagesShown())));
		const QJsonArray poolAfter = ControlRegistry::instance()->invoke(QStringLiteral("groove.list"), QJsonObject{})
			.result.value(QStringLiteral("templates")).toArray();
		QCOMPARE(poolAfter.size(), poolBefore.size());
		delete menu;
	}

	void aRefusedCommandIsShownToTheUser()
	{
		// An empty clip carries no note a groove can be measured from, so groove.extract
		// refuses. The refusal must be shown: the menu closing on a silence is the bug.
		MidiClip* empty = clipWith({});
		setGroovePrompts({[] { return std::optional<QString>(QStringLiteral("Empty")); },
			[](const QString&) { return std::optional<double>(100.0); }});
		const MidiClip* current = empty;
		QMenu* menu = makeGrooveMenu([&current] { return current; }, [] { return 12; }, nullptr);
		named(menu, QMenu::tr("Extract groove from this clip..."))->trigger();
		const QString shown = messagesShown();
		QVERIFY2(!shown.isEmpty(), "the refused groove.extract was shown to nobody");
		QVERIFY2(shown.contains(QStringLiteral("groove")), qPrintable(shown));
		delete menu;
	}

	void aMessageOverAMaximizedWindowIsOnScreen()
	{
		// gui-1030: Help > Accessibility Check floats its report beside its host - the main
		// window, whose right edge is the screen's own when it fills the screen. The report
		// must still land where it can be read, over the window, not past the screen's edge.
		MainWindow* window = getGUI()->mainWindow();
		QScreen* screen = window->screen();
		QVERIFY(screen != nullptr);
		const QRect area = screen->availableGeometry();
		window->setGeometry(area);
		window->show();
		// The shell adds its menu entries (Help > Accessibility Check among them) once the
		// window's first queued events run; a test that started the GUI runs them here.
		QCoreApplication::processEvents();
		QAction* check = named(window->menuBar()->actions().last()->menu(), QObject::tr("Accessibility Check"));
		QVERIFY2(check != nullptr, "Help has no Accessibility Check entry");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		check->trigger();
		TextFloat* report = nullptr;
		for (TextFloat* shown : window->findChildren<TextFloat*>())
		{
			if (!before.contains(shown)) { report = shown; }
		}
		QVERIFY2(report != nullptr, "Accessibility Check showed no report");
		QVERIFY(report->isVisible());
		QVERIFY2(area.contains(report->frameGeometry()), qPrintable(QStringLiteral("report at %1,%2 %3x%4 is not inside "
			"the screen %5,%6 %7x%8").arg(report->x()).arg(report->y()).arg(report->width()).arg(report->height())
			.arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height())));
		report->close();
	}

	void aMessageOverTheMainWindowLandsInsideIt()
	{
		// gui-1105: a Navigate menu command is announced with the main window as the anchor, and
		// TextFloat put an anchored message at the anchor's right edge plus two pixels - outside the
		// window, so Fit Selection's "nothing selected" refusal was never seen.
		MainWindow* window = getGUI()->mainWindow();
		QMenu* navigate = installNavigateMenu(window->menuBar());  // what Shell.cpp does at start-up
		for (TextFloat* old : window->findChildren<TextFloat*>()) { delete old; }
		QAction* fit = named(navigate, QMenu::tr("Fit Selection"));
		QVERIFY(fit != nullptr);
		fit->trigger();
		const QList<TextFloat*> shown = window->findChildren<TextFloat*>();
		QVERIFY2(shown.size() == 1, "Fit Selection with nothing selected showed no refusal");
		const QRect area(window->mapToGlobal(QPoint(0, 0)), window->size());
		const QRect message = shown.first()->geometry();
		QVERIFY2(area.contains(message.topLeft()), qPrintable(QStringLiteral("message at (%1,%2) is outside the window %3x%4+%5+%6")
			.arg(message.x()).arg(message.y()).arg(area.width()).arg(area.height()).arg(area.x()).arg(area.y())));

		// A small anchor (a knob, a clip) keeps the message beside it, as before.
		QWidget child(window);
		child.setGeometry(10, 10, 40, 20);
		TextFloat* beside = TextFloat::displayMessage(QStringLiteral("t"), QStringLiteral("m"), QPixmap(), 0, &child);
		QCOMPARE(beside->pos(), child.mapToGlobal(QPoint(child.width() + 2, 0)));
		delete beside;
	}

	void aMessageOverTheMainWindowIsOnScreen()
	{
		// A message anchored to a window that fills its screen (the main window, maximised - what every
		// menu refusal is anchored to) used to be placed at the window's right edge + 2, i.e. off the screen.
		MainWindow* window = getGUI()->mainWindow();
		window->setGeometry(window->screen()->availableGeometry());
		const TextFloat* message = TextFloat::displayMessage(QStringLiteral("Title"), QStringLiteral("No clip is selected"),
			QPixmap(), 0, window);
		const QRect screen = window->screen()->availableGeometry();
		const QRect shown(message->mapToGlobal(QPoint(0, 0)), message->size());
		QVERIFY2(screen.contains(shown), qPrintable(QStringLiteral("message %1,%2 %3x%4 is outside the screen %5,%6 %7x%8")
			.arg(shown.x()).arg(shown.y()).arg(shown.width()).arg(shown.height())
			.arg(screen.x()).arg(screen.y()).arg(screen.width()).arg(screen.height())));
	}

	void aMenuRefusalOverAFullScreenWindowStaysOnScreen()
	{
		// gui-1105: Navigate > Nudge Clip Right with no clip selected is refused, and the menu
		// reports it over the main window (CommandRun's parent). With that window covering the
		// screen, the message was placed past the window's right edge - off the screen.
		MainWindow* window = getGUI()->mainWindow();
		const QRect screen = window->screen()->availableGeometry();
		window->setGeometry(screen);
		window->show();
		// The window reaches the screen's right edge, as a maximized one does (its minimum width may
		// even exceed a small screen).
		QVERIFY(window->geometry().right() >= screen.right());
		for (TextFloat* old : window->findChildren<TextFloat*>()) { delete old; }
		QMenu* navigate = installNavigateMenu(window->menuBar()); // the shell installs it in the app
		QVERIFY2(navigate != nullptr, "the main window has no Navigate menu");
		QAction* nudge = named(navigate, QObject::tr("Nudge Clip Right"));
		QVERIFY2(nudge != nullptr, "Navigate has no Nudge Clip Right");
		nudge->trigger();
		const QList<TextFloat*> shown = window->findChildren<TextFloat*>();
		QCOMPARE(shown.size(), 1);
		const QRect placed = shown.first()->frameGeometry();
		QVERIFY2(screen.contains(placed), qPrintable(QStringLiteral("refusal placed at %1,%2 %3x%4, screen %5,%6 %7x%8")
			.arg(placed.x()).arg(placed.y()).arg(placed.width()).arg(placed.height())
			.arg(screen.x()).arg(screen.y()).arg(screen.width()).arg(screen.height())));
	}

	void aMessageOverAWindowFillingTheScreenStaysOnScreen()
	{
		// gui-1105: a menu command's refusal floats "just right of" its parent, and the parent is often
		// the main window; maximised, that is beyond the screen's right edge and nobody sees it.
		MainWindow* window = getGUI()->mainWindow();
		const QRect area = window->screen()->availableVirtualGeometry();
		window->setGeometry(area);
		window->show();
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Next Clip"), QStringLiteral("No clip is selected."),
			QPixmap(), 0, window);
		const QRect placed = message->frameGeometry();
		const auto screens = window->screen()->virtualSiblings();
		const bool fitsOnAScreen = std::any_of(screens.cbegin(), screens.cend(), [&placed](const QScreen* screen) {
			return screen->availableGeometry().contains(placed);
		});
		delete message;
		QVERIFY2(fitsOnAScreen, "message does not fit within any screen's available geometry");
	}

	void aMessageOverAMaximisedWindowStaysOnScreen()
	{
		// CommandRun floats a refusal beside its parent window (just past its right edge). A window
		// that fills the screen has nothing past that edge, so the message was placed off-screen and
		// the menu closing on a silence was the report (gui-1105: Navigate > Previous Clip).
		QWidget* window = getGUI()->mainWindow();
		const QRect screen = window->screen()->availableGeometry();
		window->setGeometry(screen);
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Previous Clip"),
			QStringLiteral("No clip is selected."), QPixmap(), 0, window);
		const QRect shown = message->frameGeometry();
		QVERIFY2(screen.contains(shown),
			qPrintable(QStringLiteral("message %1,%2 %3x%4 is outside the screen %5,%6 %7x%8")
				.arg(shown.x()).arg(shown.y()).arg(shown.width()).arg(shown.height())
				.arg(screen.x()).arg(screen.y()).arg(screen.width()).arg(screen.height())));
		delete message;
	}
	void aRefusalFromTheMainWindowIsShownInsideIt()
	{
		// gui-1105: Navigate > Next Marker with no marker refuses through CommandRun, which hands the
		// main window to TextFloat::displayMessage as the float's parent. Placed just past that window's
		// right edge, the message lands off-screen once the window is maximized - so it must sit inside.
		MainWindow* main = getGUI()->mainWindow();
		main->setGeometry(0, 0, 800, 600);
		for (TextFloat* message : main->findChildren<TextFloat*>()) { delete message; }
		QMenu* navigate = installNavigateMenu(main->menuBar());
		QAction* next = named(navigate, QObject::tr("Next Marker"));
		QVERIFY(next != nullptr);
		QVERIFY2(next->isEnabled(), "marker.jump is not registered in this binary");
		next->trigger();
		const QList<TextFloat*> shown = main->findChildren<TextFloat*>();
		QVERIFY2(!shown.isEmpty(), "the refused marker.jump was shown to nobody");
		const QRect window(main->mapToGlobal(QPoint(0, 0)), main->size());
		for (TextFloat* message : shown)
		{
			QVERIFY2(window.contains(message->geometry()), qPrintable(QStringLiteral("float at %1,%2 %3x%4 is outside "
				"the main window %5x%6").arg(message->x()).arg(message->y()).arg(message->width())
				.arg(message->height()).arg(window.width()).arg(window.height())));
		}
	}

	void aMessageOverTheMainWindowIsShownInsideIt()
	{
		// Navigate > Previous Marker with no marker answers "no marker to jump to" through a float
		// parented on the main window. Placed "right of the parent" it sat 2 px outside the window,
		// where nobody looking at the project could see it.
		MainWindow* window = getGUI()->mainWindow();
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Previous Marker"),
			QStringLiteral("no marker to jump to"), QPixmap(), 0, window);
		const QRect frame = window->frameGeometry();
		QVERIFY2(frame.contains(message->geometry()),
			qPrintable(QStringLiteral("message %1,%2 %3x%4 is outside the window %5,%6 %7x%8")
				.arg(message->x()).arg(message->y()).arg(message->width()).arg(message->height())
				.arg(frame.x()).arg(frame.y()).arg(frame.width()).arg(frame.height())));
		delete message;
	}

	void aMessageOverAChildWidgetStaysBesideIt()
	{
		// Knobs, faders and clips float their value to the right of themselves: unchanged.
		QWidget child(getGUI()->mainWindow());
		child.resize(40, 20);
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Value"), QStringLiteral("1"), QPixmap(), 0, &child);
		QCOMPARE(message->pos(), child.mapToGlobal(QPoint(child.width() + 2, 0)));
		delete message;
	}

	//! gui-1105: a command's result floated over the main window (Window > Channel Load) was put at the window's
	//! right edge + 2 px - outside the app, so nobody saw it. It must lie over the window it floats over.
	void aResultFloatedOverTheMainWindowLiesOverIt()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(900, 600);
		const QRect app = globalRect(window);
		const TextFloat* message = TextFloat::displayMessage(QStringLiteral("Channel Load"), QStringLiteral("CPU 3 %"),
			QPixmap(), 8000, window);
		QVERIFY(message != nullptr);
		QVERIFY2(app.contains(message->frameGeometry()), qPrintable(QStringLiteral("float %1,%2 %3x%4 is not inside the window %5,%6 %7x%8")
			.arg(message->frameGeometry().x()).arg(message->frameGeometry().y()).arg(message->frameGeometry().width()).arg(message->frameGeometry().height())
			.arg(app.x()).arg(app.y()).arg(app.width()).arg(app.height())));
		delete message;
	}

	//! The same for a message beside a widget that is flush with the window's right edge, and the beside-a-widget
	//! placement is kept where it already lies inside the window.
	void aMessageBesideAWidgetStaysOverTheWindow()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(900, 600);
		const QRect app = globalRect(window);
		QWidget flush(window);
		flush.setGeometry(window->width() - 100, 40, 100, 50);
		const TextFloat* edge = TextFloat::displayMessage(QStringLiteral("t"), QStringLiteral("m"), QPixmap(), 8000, &flush);
		QVERIFY2(app.contains(edge->frameGeometry()), "a message beside a widget at the right edge is outside the window");
		delete edge;

		QWidget inner(window);
		inner.setGeometry(50, 40, 100, 50);
		const TextFloat* beside = TextFloat::displayMessage(QStringLiteral("t"), QStringLiteral("m"), QPixmap(), 8000, &inner);
		QCOMPARE(beside->pos(), inner.mapToGlobal(QPoint(inner.width() + 2, 0)));
		delete beside;
	}

	//! The user's path: Main menu > Window > Channel Load. The entry the product builds (WorkspaceMenus.cpp
	//! fillWindowMenu) runs mixer.cpu_load through the menu's host (the main window) with its result to be shown;
	//! triggering that entry - not calling runCommand directly - is what the person does, and the readout it
	//! floats must lie inside the app.
	void channelLoadFromTheWindowMenuShowsInsideTheApp()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(900, 600);
		qDeleteAll(window->findChildren<TextFloat*>());
		QMenu* menu = windowMenu(window);
		QVERIFY2(menu != nullptr, "the Window menu is not installed");
		QAction* action = named(menu, QObject::tr("Channel Load"));
		QVERIFY2(action != nullptr, "the Window menu has no Channel Load entry");
		QVERIFY2(action->isEnabled(), "the Channel Load entry is disabled");
		QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("mixer.cpu_load"));
		action->trigger();
		const TextFloat* message = firstMessage();
		QVERIFY2(message != nullptr, "Channel Load showed no readout");
		QVERIFY2(globalRect(window).contains(message->frameGeometry()), "the Channel Load readout lies outside the app");
	}

	//! gui-1105: Help > Accessibility Check floats its report. The Help menu belongs to the menu bar, so the
	//! message was placed beside the bar's right edge - past the main window, often off-screen. It must sit
	//! over the main window, where the person who asked can read it.
	void aMenuBarCommandsAnswerIsShownOverTheMainWindow()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(1000, 700);
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		// The entry the Help menu has (WorkspaceMenus fillHelpMenu): a show-result run of the command, on a menu
		// of the main window's menu bar.
		const QString id = QStringLiteral("window.accessibility_report");
		QMenu* help = window->menuBar()->addMenu(QStringLiteral("Help (gui-1105)"));
		QAction* check = addCommandAction(help, QStringLiteral("Accessibility Check"), id,
			[id] { return CommandCall{id, {}, {}, QString(), false, true}; });
		QVERIFY2(check->isEnabled(), "window.accessibility_report is not registered");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		check->trigger();
		TextFloat* shown = nullptr;
		for (TextFloat* message : window->findChildren<TextFloat*>())
		{
			if (!before.contains(message)) { shown = message; }
		}
		QVERIFY2(shown != nullptr, "the Accessibility Check answer was shown to nobody");
		const QRect over = window->geometry();
		QVERIFY2(over.contains(shown->geometry()), qPrintable(QStringLiteral("the report at (%1,%2 %3x%4) is not over "
			"the main window (%5,%6 %7x%8)").arg(shown->x()).arg(shown->y()).arg(shown->width()).arg(shown->height())
			.arg(over.x()).arg(over.y()).arg(over.width()).arg(over.height())));
		shown->close();
		delete help;
	}

	/*! The nudge refusal ("no clip is selected") floats over the main window it was run from, so the
	 *  float must be INSIDE that window: placed at the window's width + 2 it lands beyond its right
	 *  edge and no screenshot or person looking at the app ever sees it. */
	void aFloatOverTheMainWindowStaysInsideIt()
	{
		QWidget* window = getGUI()->mainWindow();
		const QRect bounds(window->mapToGlobal(QPoint(0, 0)), window->size());
		QVERIFY2(bounds.width() > 400 && bounds.height() > 200, qPrintable(QString::number(bounds.width())));
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Nudge"), QStringLiteral("no clip is selected"),
			QPixmap(), 0, window);
		const QRect placed(message->pos(), message->size());
		QVERIFY2(bounds.contains(placed), qPrintable(QStringLiteral("float %1,%2 %3x%4 outside window %5,%6 %7x%8")
			.arg(placed.x()).arg(placed.y()).arg(placed.width()).arg(placed.height())
			.arg(bounds.x()).arg(bounds.y()).arg(bounds.width()).arg(bounds.height())));
		delete message;
	}

	//! A small widget well inside the window keeps the float beside it, as before.
	void aFloatBesideASmallWidgetStaysBesideIt()
	{
		QWidget* window = getGUI()->mainWindow();
		auto* anchor = new QWidget(window);
		anchor->setGeometry(20, 40, 50, 30);
		TextFloat* message = TextFloat::displayMessage(QStringLiteral("Hint"), QStringLiteral("beside"), QPixmap(), 0, anchor);
		QCOMPARE(message->pos(), anchor->mapToGlobal(QPoint(anchor->width() + 2, 0)));
		delete message;
		delete anchor;
	}

	void aRefusalFromAMainWindowMenuIsShownInsideTheWindow()
	{
		// gui-1106: Navigate > Nudge Clip Right with no clip selected refuses, and the menu
		// (parented to the main window) hands the main window to the floating message. The
		// float was placed at the window's width + 2, beyond its right edge, where nobody saw it.
		MainWindow* window = getGUI()->mainWindow();
		window->resize(1000, 700);
		ShellSelection::instance()->setClip(nullptr);
		QMenu* navigate = installNavigateMenu(window->menuBar());
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		QAction* nudge = named(navigate, QObject::tr("Nudge Clip Right"));
		QVERIFY2(nudge != nullptr, "Navigate has no Nudge Clip Right");
		nudge->trigger();
		TextFloat* shown = nullptr;
		for (TextFloat* message : window->findChildren<TextFloat*>())
		{
			if (!before.contains(message)) { shown = message; }
		}
		QVERIFY2(shown != nullptr, "the refused arrangement.nudge was shown to nobody");
		const QRect inside(window->mapToGlobal(QPoint(0, 0)), window->size());
		const QRect placed(shown->pos(), shown->size());
		QVERIFY2(inside.contains(placed), qPrintable(QStringLiteral("float at %1,%2 %3x%4 is outside the window %5,%6 %7x%8")
			.arg(placed.x()).arg(placed.y()).arg(placed.width()).arg(placed.height())
			.arg(inside.x()).arg(inside.y()).arg(inside.width()).arg(inside.height())));
	}

	void aRefusalFromAMainMenuIsShownInsideTheWindow()
	{
		// gui-1106: Main menu > Navigate > Previous Clip with no clip selected refuses. The menu passes
		// the main window as the float's parent, and a float placed beside a window (at its width + 2)
		// is outside it, where nobody sees it. A window parent must get its float inside the window.
		MainWindow* window = getGUI()->mainWindow();
		window->resize(900, 600);
		window->show();
		qDeleteAll(window->findChildren<TextFloat*>());
		QMenu* navigate = installNavigateMenu(window->menuBar());
		QAction* previous = named(navigate, QObject::tr("Previous Clip"));
		QVERIFY(previous != nullptr && previous->isEnabled());
		previous->trigger();
		const QList<TextFloat*> floats = window->findChildren<TextFloat*>();
		QCOMPARE(floats.size(), 1);
		const QRect inside(window->mapToGlobal(QPoint(0, 0)), window->size());
		const QRect shown = floats.front()->geometry();
		QVERIFY2(inside.contains(shown), qPrintable(QStringLiteral("float at %1,%2 %3x%4 is outside the window %5,%6 %7x%8")
			.arg(shown.x()).arg(shown.y()).arg(shown.width()).arg(shown.height())
			.arg(inside.x()).arg(inside.y()).arg(inside.width()).arg(inside.height())));
		qDeleteAll(floats);
	}

	void aFloatForAWidgetStillOpensBesideIt()
	{
		// The sibling path keeps its contract: a widget inside a window gets its float to its right.
		MainWindow* window = getGUI()->mainWindow();
		auto* anchor = new QWidget(window);
		anchor->setGeometry(20, 40, 100, 30);
		anchor->show();
		TextFloat* tf = TextFloat::displayMessage(QStringLiteral("Hint"), QStringLiteral("beside"), QPixmap(), 4000, anchor);
		QCOMPARE(tf->pos(), anchor->mapToGlobal(QPoint(0, 0)) + QPoint(anchor->width() + 2, 0));
		delete tf;
		delete anchor;
	}

	void aRefusalOverTheMainWindowLandsInsideIt()
	{
		// Navigate > Next Marker with no marker in the project: marker.jump refuses and the menu hands
		// runCommand the MAIN WINDOW as the host. The notice used to be placed at that window's width + 2
		// (beside a widget), i.e. past its right edge, so nobody saw it.
		MainWindow* window = getGUI()->mainWindow();
		const QJsonObject jump{{QStringLiteral("direction"), QStringLiteral("next")}};
		const ControlResult result = runCommand(window, CommandCall{QStringLiteral("marker.jump"), jump, {}, QString(), false});
		QVERIFY2(!result.ok, "marker.jump found a marker in a fresh project");
		const QList<TextFloat*> floats = window->findChildren<TextFloat*>();
		QVERIFY2(!floats.isEmpty(), "the refused marker.jump was shown to nobody");
		const QRect inside(window->mapToGlobal(QPoint(0, 0)), window->size());
		const TextFloat* shown = floats.last();
		QVERIFY2(inside.contains(shown->geometry()),
			qPrintable(QStringLiteral("notice at %1,%2 %3x%4 is outside the main window %5,%6 %7x%8")
				.arg(shown->x()).arg(shown->y()).arg(shown->width()).arg(shown->height())
				.arg(inside.x()).arg(inside.y()).arg(inside.width()).arg(inside.height())));
	}

	void aRefusalFromTheMainMenuIsPlacedInsideTheMainWindow()
	{
		// gui-1106: Navigate > Previous Marker with no marker refuses; the refusal floats with the main
		// window as its parent. A float beside a small widget sits to its right, but beside a WINDOW that is
		// off its right edge - the person sees no message at all. It must lie within the window it is over.
		MainWindow* window = getGUI()->mainWindow();
		window->resize(900, 600);
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		auto* navigate = window->findChild<QMenu*>(QStringLiteral("navigateMenu"));
		QVERIFY2(navigate != nullptr, "the main window has no Navigate menu");
		QAction* previous = named(navigate, QMenu::tr("Previous Marker"));
		QVERIFY2(previous != nullptr && previous->isEnabled(), "Navigate has no usable Previous Marker");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		previous->trigger();
		TextFloat* shown = nullptr;
		for (TextFloat* message : window->findChildren<TextFloat*>())
		{
			if (!before.contains(message)) { shown = message; }
		}
		QVERIFY2(shown != nullptr && shown->isVisible(), "the refused marker.jump was shown to nobody");
		const QRect inside(window->mapToGlobal(QPoint(0, 0)), window->size());
		QVERIFY2(inside.contains(shown->geometry().topLeft()),
			qPrintable(QStringLiteral("refusal at (%1,%2), window spans %3,%4 %5x%6").arg(shown->x()).arg(shown->y())
				.arg(inside.x()).arg(inside.y()).arg(inside.width()).arg(inside.height())));
	}

	void aMessageForTheMainWindowIsShownOverIt()
	{
		// cluster gui-1106: Help > Accessibility Check floats its report with the main window
		// (the Help menu's parent) as the anchor. Beside a window is past its right edge - off
		// the screen when the window fills it - so the report must land over the window instead.
		MainWindow* window = getGUI()->mainWindow();
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		window->setGeometry(window->screen()->availableGeometry());
		QAction* check = nullptr;
		for (QAction* top : window->menuBar()->actions())
		{
			if (top->menu() != nullptr && check == nullptr) { check = named(top->menu(), QObject::tr("Accessibility Check")); }
		}
		QVERIFY2(check != nullptr, "Help > Accessibility Check is not in the menu bar");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		check->trigger();
		TextFloat* report = nullptr;
		for (TextFloat* message : window->findChildren<TextFloat*>())
		{
			if (!before.contains(message)) { report = message; }
		}
		QVERIFY2(report != nullptr, "the Accessibility Check report was shown to nobody");
		const QRect shownAt = report->frameGeometry();
		const QRect over = window->frameGeometry();
		QVERIFY2(over.contains(shownAt), qPrintable(QStringLiteral("report at %1,%2 %3x%4 is outside the window %5,%6 %7x%8")
			.arg(shownAt.x()).arg(shownAt.y()).arg(shownAt.width()).arg(shownAt.height())
			.arg(over.x()).arg(over.y()).arg(over.width()).arg(over.height())));
		QVERIFY(window->screen()->availableGeometry().contains(shownAt));

		// A message beside a control (not a window) still goes to the control's right, as before.
		auto* control = new QWidget(window);
		control->setGeometry(10, 10, 40, 20);
		control->show();
		TextFloat* beside = TextFloat::displayMessage(QStringLiteral("Beside"), QStringLiteral("a control"), QPixmap(), 0, control);
		QCOMPARE(beside->pos(), control->mapToGlobal(QPoint(0, 0)) + QPoint(control->width() + 2, 0));
		beside->close();
		delete beside;
		delete control;
	}

	//! gui-1115: Help > Accessibility Check, run from the OPEN Help menu, must leave its report readable after the menu
	//! closes. A Qt::ToolTip is an override-redirect transient on X11 (the reactivated main window covers it), so the
	//! notice must be a persistent, stay-on-top float; QAction::trigger() alone never opens a menu and misses that path.
	//! The notice must also carry a count for each of the five checks, so its generic summary cannot stop before the
	//! per-check summary.
	void aReportFromTheOpenHelpMenuSurvivesTheMenuClosing()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(1000, 700);
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		QCoreApplication::processEvents();  // the shell's queued menu install
		QMenu* help = window->menuBar()->actions().last()->menu();
		QVERIFY2(help != nullptr, "the Help menu is not installed");
		QAction* check = named(help, QObject::tr("Accessibility Check"));
		QVERIFY2(check != nullptr && check->isEnabled(), "Help has no usable Accessibility Check entry");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		// Open Help and CLICK its entry: the menu is OPEN while the command runs and closes afterwards, exactly as a
		// person's click does. QAction::trigger() alone never opens a menu.
		help->popup(window->mapToGlobal(QPoint(10, 10)));
		QVERIFY2(help->isVisible(), "the Help menu did not open");
		const QPoint entry = help->actionGeometry(check).center();
		QVERIFY2(help->actionAt(entry) == check, "the Accessibility Check entry has no place in the open menu");
		QTest::mouseClick(help, Qt::LeftButton, Qt::NoModifier, entry);
		QVERIFY2(!help->isVisible(), "the Help menu stayed open");
		QCoreApplication::processEvents();
		TextFloat* report = nullptr;
		for (TextFloat* message : window->findChildren<TextFloat*>())
		{
			if (!before.contains(message)) { report = message; }
		}
		QVERIFY2(report != nullptr, "the Accessibility Check report was not made");
		QVERIFY2(report->isVisible(), "the Accessibility Check report disappeared when Help closed");
		// The platform tear-down this finding hit is a tooltip-only path: a Qt::ToolTip is override-redirect on X11,
		// so the main window reactivated by the menu's close is drawn over it. The report must be a normal stay-on-top
		// float instead, so it is still the window a person sees after Help closes.
		QVERIFY2(report->windowType() != Qt::ToolTip, "the report is still a tooltip transient that the menu dismissal tears down");
		QVERIFY2(report->windowFlags().testFlag(Qt::WindowStaysOnTopHint), "the report can be covered by the main window");
		QString shown;
		for (QLabel* label : report->findChildren<QLabel*>()) { shown += label->text() + QLatin1Char('\n'); }
		for (const QString& checkName : {QStringLiteral("Name"), QStringLiteral("Role"), QStringLiteral("Value"),
			QStringLiteral("Focus"), QStringLiteral("Duplicates")})
		{
			QVERIFY2(shown.contains(checkName + QLatin1Char(':')), qPrintable(checkName + QStringLiteral(" count is not in:\n") + shown));
		}
		report->close();
	}

	//! gui-1129: the notice Help > Accessibility Check floats is closed after eight seconds
	//! (src/gui/CommandRun.cpp:112) and the answer goes with it. The entry must leave a report to read that is
	//! still there after the notice has gone. The notice's timer calls close() on the float, and WA_DeleteOnClose
	//! deletes it; the test calls the same close() instead of waiting eight seconds, so nothing here reads a clock.
	void theAccessibilityReportIsStillThereAfterItsNoticeCloses()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->resize(1000, 700);
		window->show();
		QVERIFY(QTest::qWaitForWindowExposed(window));
		QCoreApplication::processEvents();  // the shell's queued menu install
		for (TextFloat* old : window->findChildren<TextFloat*>()) { delete old; }
		for (QWidget* old : reportsOf(window)) { delete old; }
		QMenu* help = window->menuBar()->actions().last()->menu();
		QVERIFY2(help != nullptr, "the Help menu is not installed");
		QAction* check = named(help, QObject::tr("Accessibility Check"));
		QVERIFY2(check != nullptr && check->isEnabled(), "Help has no usable Accessibility Check entry");
		const QList<TextFloat*> before = window->findChildren<TextFloat*>();
		clickInOpenMenu(help, check, window);
		QPointer<TextFloat> notice = messageAddedTo(window, before);
		QVERIFY2(notice != nullptr, "the Accessibility Check notice was not floated");
		QWidget* report = theReport(window);
		QVERIFY2(report != nullptr, "Help > Accessibility Check left no report to read after its notice");
		QVERIFY2(report->isVisible(), "the Accessibility Check report is not shown");
		const QString text = reportText(report);
		QVERIFY2(namesEveryCheck(text), qPrintable(QStringLiteral("a check's count is not in the report:\n") + text));
		QVERIFY2(text.count(QLatin1Char('\n')) + 1 > 9,
			qPrintable(QStringLiteral("the report is no more than the notice's eight lines:\n") + text));
		saveReportShot(report);
		notice->close();  // what the notice's 8 s timer does
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(notice == nullptr || !notice->isVisible(), "the notice is still shown, so this proves nothing");
		QVERIFY2(report->isVisible(), "the report went with the notice that carried the same answer");
		QCOMPARE(reportText(report), text);
		report->close();
	}
};

QTEST_MAIN(GrooveMenuTest)
#include "GrooveMenuTest.moc"
