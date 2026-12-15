/*
 * CrosshairGuidesTest.cpp - the cross-hair guides follow the pointer in the note
 *                           and automation editors (Q050-476, WF-109)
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

/*! Q050-476 (WF-109): the cross-hair guide was the arranger's alone. With
 *  view.crosshair on (Window > Cross-Hair Cursor), the guide now renders in
 *  both note canvases - the default Note Editor (NoteCanvas) and the classic
 *  piano roll - and the automation editor too, follows the pointer, and
 *  toggles off again. The tests walk the real user paths - the Window menu's
 *  Cross-Hair Cursor submenu and, for the Note Editor, setClip + revealPanel
 *  as MidiClipView::openInPianoRoll does - and check the rendered guides,
 *  through the same view.crosshair command the GUI runs (one undo step). */

#include <QtTest>

#include <QAction>
#include <QCursor>
#include <QImage>
#include <QMenu>
#include <QMenuBar>
#include <QTemporaryDir>

#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "AutomationTrack.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "PianoRoll.h"
#include "Song.h"
#include "SubWindow.h"
#include "UiConfigStore.h"
#include "WorkspaceMenus.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The product's Window menu, installed the way the shell installs it at start.
QMenu* windowMenu(MainWindow* window)
{
	installWorkspaceMenus(window->menuBar());
	for (QAction* top : window->menuBar()->actions())
	{
		if (top->menu() != nullptr && top->menu()->objectName() == QStringLiteral("workspaceMenu")) { return top->menu(); }
	}
	return nullptr;
}

//! The Cross-Hair Cursor submenu's "On"/"Off" entry choosing @a on.
QAction* crosshairChoice(QWidget* canvas, bool on)
{
	QMenu* menu = nullptr;
	if (MainWindow* window = getGUI()->mainWindow())
	{
		if (QMenu* built = windowMenu(window)) { menu = built; }
	}
	if (menu == nullptr) { return nullptr; }
	const QString wanted = on ? QStringLiteral("On") : QStringLiteral("Off");
	for (QAction* sub : menu->actions())
	{
		if (sub->text() != QObject::tr("Cross-Hair Cursor")) { continue; }
		for (QAction* entry : sub->menu()->actions())
		{
			if (entry->text() == wanted) { return entry; }
		}
	}
	(void)canvas;
	return nullptr;
}

//! Pixels on the guide line x == @a x that differ from their neighbours: ink.
int lineInk(const QImage& image, int x, int yFrom, int yTo)
{
	int ink = 0;
	for (int y = yFrom; y <= yTo && y < image.height(); ++y)
	{
		const QColor here = image.pixelColor(x, y);
		const QColor left = image.pixelColor(std::max(0, x - 2), y);
		const QColor right = image.pixelColor(std::min(image.width() - 1, x + 2), y);
		if (here != left || here != right) { ++ink; }
	}
	return ink;
}

//! Pixels on the guide line y == @a y that differ from their neighbours: ink.
int rowInk(const QImage& image, int y, int xFrom, int xTo)
{
	int ink = 0;
	for (int x = xFrom; x <= xTo && x < image.width(); ++x)
	{
		const QColor here = image.pixelColor(x, y);
		const QColor above = image.pixelColor(x, std::max(0, y - 2));
		const QColor below = image.pixelColor(x, std::min(image.height() - 1, y + 2));
		if (here != above || here != below) { ++ink; }
	}
	return ink;
}

//! Shows both editors on real clips, the way a double-click in the arranger does.
void showBothEditors()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* notes = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	notes->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
	auto* atrack = dynamic_cast<AutomationTrack*>(Track::create(Track::Type::Automation, Engine::getSong()));
	auto* curve = dynamic_cast<AutomationClip*>(atrack->createClip(TimePos(0)));
	curve->addObject(track->volumeModel(), false);

	PianoRoll* roll = nullptr;
	if (PianoRollWindow* window = getGUI()->pianoRoll())
	{
		if (auto* frame = qobject_cast<SubWindow*>(window->parentWidget())) { frame->setDetached(true); }
		window->setCurrentMidiClip(notes);
		window->resize(900, 500);
		window->show();
		roll = window->findChild<PianoRoll*>();
	}
	if (roll != nullptr) { roll->resize(860, 440); }

	getGUI()->mainWindow()->show();
	getGUI()->mainWindow()->revealPanel(QStringLiteral("automation"));
	if (AutomationEditorWindow* window = getGUI()->automationEditor())
	{
		window->open(curve);
		window->show();
		if (AutomationEditor* editor = window->m_editor) { editor->resize(800, 400); }
	}
	QCoreApplication::processEvents();
}

void hideBothEditors()
{
	if (AutomationEditorWindow* window = getGUI()->automationEditor()) { window->hide(); }
	if (PianoRollWindow* window = getGUI()->pianoRoll()) { window->hide(); }
}

} // namespace

class CrosshairGuidesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		showBothEditors();
	}

	void cleanupTestCase()
	{
		hideBothEditors();
		run(QStringLiteral("view.crosshair"), {{QStringLiteral("enabled"), false}});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! view.crosshair's state, read back from the preference it writes: the store,
	//! so no second write hides an undo step.
	bool guidesOn()
	{
		return gui::uistore::read(QStringLiteral("crosshair")).value(QStringLiteral("enabled")).toBool();
	}

	//! @a canvas's guide overlay, by the name its editor installed.
	QWidget* guideOn(QWidget* canvas, const QString& name)
	{
		return canvas->findChild<QWidget*>(name);
	}

	//! Enable the crosshair through the Window menu and verify both canvases
	//! render a guide through the pointer, that it follows, and that it toggles off.
	void guidesFollowThePointerInNoteAndAutomation()
	{
		PianoRollWindow* rollWindow = getGUI()->pianoRoll();
		QVERIFY(rollWindow != nullptr);
		PianoRoll* roll = rollWindow->findChild<PianoRoll*>();
		QVERIFY(roll != nullptr);
		AutomationEditorWindow* autoWindow = getGUI()->automationEditor();
		QVERIFY(autoWindow != nullptr);
		AutomationEditor* automation = autoWindow->m_editor;
		QVERIFY(automation != nullptr);
		QVERIFY(roll->width() > 200 && roll->height() > 150);
		QVERIFY(automation->width() > 200 && automation->height() > 150);
		QVERIFY2(guideOn(roll, QStringLiteral("noteCrosshair")) != nullptr, "the note editor has no crosshair guide");
		QVERIFY2(guideOn(automation, QStringLiteral("automationCrosshair")) != nullptr, "the automation editor has no crosshair guide");

		const QPoint atRoll(roll->width() / 2, roll->height() / 2);
		const QPoint atAuto(automation->width() / 2, automation->height() / 2);
		QCursor::setPos(roll->mapToGlobal(atRoll));
		QCoreApplication::processEvents();
		QTest::qWait(120);  // the guide polls the pointer about 30 times a second

		// The GUI path: Window > Cross-Hair Cursor > On, nothing else.
		QAction* on = crosshairChoice(roll, true);
		QVERIFY2(on != nullptr, "Window > Cross-Hair Cursor has no On entry");
		on->trigger();
		QVERIFY2(guidesOn(), "the menu entry did not turn the guides on (view.crosshair)");
		QVERIFY(run(QStringLiteral("control.undo_depth")).ok);

		QWidget* noteGuide = guideOn(roll, QStringLiteral("noteCrosshair"));
		QWidget* autoGuide = guideOn(automation, QStringLiteral("automationCrosshair"));
		QCOMPARE(noteGuide->geometry(), roll->rect());
		QCOMPARE(autoGuide->geometry(), automation->rect());
		QVERIFY(noteGuide->isVisible());
		QVERIFY(autoGuide->isVisible());

		// The pointer is over the roll: its guide line through the pointer is ink,
		// and the frame moves with the pointer.
		QTest::qWait(120);  // the pointer settled before the menu opened; let the poll pick it up again
		const QImage rollFrame = roll->grab().toImage();
		QVERIFY2(lineInk(rollFrame, atRoll.x(), 0, rollFrame.height() - 1) > 20,
			qPrintable(QStringLiteral("no vertical guide through x=%1 in the note editor").arg(atRoll.x())));
		QVERIFY2(rowInk(rollFrame, atRoll.y(), 0, rollFrame.width() - 1) > 20,
			qPrintable(QStringLiteral("no horizontal guide through y=%1 in the note editor").arg(atRoll.y())));

		const QPoint moved(atRoll.x() + 90, atRoll.y() + 60);
		QCursor::setPos(roll->mapToGlobal(moved));
		QCoreApplication::processEvents();
		QTest::qWait(120);  // the guide polls the pointer about 30 times a second
		const QImage movedFrame = roll->grab().toImage();
		QVERIFY2(lineInk(movedFrame, moved.x(), 0, movedFrame.height() - 1) > 20,
			qPrintable(QStringLiteral("the guide did not follow to x=%1 in the note editor").arg(moved.x())));
		QVERIFY2(rowInk(movedFrame, moved.y(), 0, movedFrame.width() - 1) > 20,
			qPrintable(QStringLiteral("the guide did not follow to y=%1 in the note editor").arg(moved.y())));

		if (const char* shot = qgetenv("ZENE_CROSSHAIR_SHOT_DIR"); shot != nullptr && shot[0] != '\0')
		{
			// The detached roll's own frame: the guide through the moved pointer.
			QVERIFY(movedFrame.save(QString::fromLocal8Bit(shot) + QStringLiteral("/crosshair-on-roll.png"), "PNG"));
		}

		// And in the automation canvas, the same pointer over it.
		QCursor::setPos(automation->mapToGlobal(atAuto));
		QCoreApplication::processEvents();
		QTest::qWait(120);
		const QImage autoFrame = automation->grab().toImage();
		QVERIFY2(lineInk(autoFrame, atAuto.x(), 0, autoFrame.height() - 1) > 20,
			qPrintable(QStringLiteral("no vertical guide through x=%1 in the automation editor").arg(atAuto.x())));
		QVERIFY2(rowInk(autoFrame, atAuto.y(), 0, autoFrame.height() - 1) > 20,
			qPrintable(QStringLiteral("no horizontal guide through y=%1 in the automation editor").arg(atAuto.y())));

		if (const char* shot = qgetenv("ZENE_CROSSHAIR_SHOT_DIR"); shot != nullptr && shot[0] != '\0')
		{
			const QString dir = QString::fromLocal8Bit(shot);
			// The automation canvas's own frame, and the shell's as window.screenshot renders it.
			QVERIFY(autoFrame.save(dir + QStringLiteral("/crosshair-on-automation.png"), "PNG"));
			QVERIFY(run(QStringLiteral("window.screenshot"), {{QStringLiteral("path"),
				dir + QStringLiteral("/crosshair-on-note.png")}, {QStringLiteral("window"), QStringLiteral("main")}}).ok);
		}

		// Off again, through the same command (one undo step back on, one to redo off).
		QVERIFY2(run(QStringLiteral("view.crosshair"), {{QStringLiteral("enabled"), false}}).ok, "turning the guides off");
		QVERIFY(!guidesOn());
		QVERIFY(!noteGuide->isVisible());
		QVERIFY(!autoGuide->isVisible());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(guidesOn());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!guidesOn());
	}

	//! The default Note Editor path: open a clip the way MidiClipView does, turn the
	//! crosshair on through the Window menu, and check the NoteCanvas guide renders
	//! through the pointer, follows it, and toggles off.
	void guidesFollowThePointerInTheNoteEditor()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		QVERIFY(clip != nullptr);
		clip->addNote(Note(TimePos(48), TimePos(0), 60, 100), false);
		clip->addNote(Note(TimePos(48), TimePos(96), 64, 100), false);

		getGUI()->noteEditor()->setClip(clip);  // MidiClipView::openInPianoRoll's call
		QVERIFY2(run(QStringLiteral("window.set_view"), {{QStringLiteral("view"), QStringLiteral("edit")}}).ok,
			"switching to the Edit view");
		getGUI()->mainWindow()->revealPanel(QStringLiteral("detail"));
		getGUI()->mainWindow()->resize(std::max(getGUI()->mainWindow()->width(), 1400),
			std::max(getGUI()->mainWindow()->height(), 900));
		QCoreApplication::processEvents();
		QTest::qWait(60);  // the shell's reflow after the reveal

		NoteCanvas* canvas = getGUI()->noteEditor()->canvas();
		QVERIFY(canvas != nullptr);
		QVERIFY2(canvas->width() > 200 && canvas->height() > 150,
			qPrintable(QStringLiteral("the note editor canvas is %1x%2 after revealPanel(detail)")
				.arg(canvas->width()).arg(canvas->height())));
		QWidget* guide = guideOn(canvas, QStringLiteral("noteEditorCrosshair"));
		QVERIFY2(guide != nullptr, "the note editor canvas has no crosshair guide");
		QCOMPARE(guide->geometry(), canvas->rect());

		const QPoint first(canvas->width() / 2, canvas->height() / 2);
		QCursor::setPos(canvas->mapToGlobal(first));
		QCoreApplication::processEvents();
		QTest::qWait(120);  // the guide polls the pointer about 30 times a second

		QAction* on = crosshairChoice(canvas, true);
		QVERIFY2(on != nullptr, "Window > Cross-Hair Cursor has no On entry");
		on->trigger();
		QVERIFY2(guidesOn(), "the menu entry did not turn the guides on (view.crosshair)");
		QVERIFY(guide->isVisible());
		QCOMPARE(guide->geometry(), canvas->rect());

		QTest::qWait(120);
		const QImage frameOne = canvas->grab().toImage();
		QVERIFY2(lineInk(frameOne, first.x(), 0, frameOne.height() - 1) > 20,
			qPrintable(QStringLiteral("no vertical guide through x=%1 in the note editor canvas").arg(first.x())));
		QVERIFY2(rowInk(frameOne, first.y(), 0, frameOne.width() - 1) > 20,
			qPrintable(QStringLiteral("no horizontal guide through y=%1 in the note editor canvas").arg(first.y())));

		const QPoint second(first.x() + 90, first.y() + 60);
		QCursor::setPos(canvas->mapToGlobal(second));
		QCoreApplication::processEvents();
		QTest::qWait(120);
		const QImage frameTwo = canvas->grab().toImage();
		QVERIFY2(lineInk(frameTwo, second.x(), 0, frameTwo.height() - 1) > 20,
			qPrintable(QStringLiteral("the guide did not follow to x=%1 in the note editor canvas").arg(second.x())));
		QVERIFY2(rowInk(frameTwo, second.y(), 0, frameTwo.width() - 1) > 20,
			qPrintable(QStringLiteral("the guide did not follow to y=%1 in the note editor canvas").arg(second.y())));

		if (const char* shot = qgetenv("ZENE_CROSSHAIR_SHOT_DIR"); shot != nullptr && shot[0] != '\0')
		{
			QVERIFY(frameTwo.save(QString::fromLocal8Bit(shot) + QStringLiteral("/crosshair-on-notecanvas.png"), "PNG"));
		}

		QVERIFY2(run(QStringLiteral("view.crosshair"), {{QStringLiteral("enabled"), false}}).ok, "turning the guides off");
		QVERIFY(!guidesOn());
		QVERIFY(!guide->isVisible());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(guidesOn());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!guidesOn());
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(CrosshairGuidesTest)
#include "CrosshairGuidesTest.moc"
