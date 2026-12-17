/*
 * ItemListButtonsTest.cpp - the List buttons on the canvases' toolbars, and View > Screen Reader Announcements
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

/*! In the real application (themes 10 and 17, the two gaps KNOWN-LIMITATIONS listed): every canvas that has an
 *  editable item list - the note area, the controller lane, the arranger's clips, the XY pad and the take lanes' comp
 *  strip - carries a List button that runs window.item_list on that canvas, opening its list and closing it again;
 *  and the View menu sets view.announcements, its three levels checkable, the current one checked. */

#include <QtTest>

#include <algorithm>
#include <memory>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMenuBar>
#include <QTableView>
#include <QTemporaryDir>
#include <QToolButton>

#include "AccessibleWidgets.h"
#include "CompSwipeStrip.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "ItemList.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "NoteCanvas.h"
#include "NoteEditor.h"
#include "SongEditor.h"
#include "TakeLanesPanel.h"
#include "XyPad.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult invoke(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The List button for @a surface somewhere under @a root, or nullptr.
QToolButton* listButton(QWidget* root, const QString& surface)
{
	for (QToolButton* button : root->findChildren<QToolButton*>())
	{
		if (button->property("controlCommand").toString() == QLatin1String("window.item_list")
			&& button->property("itemListSurface").toString() == surface)
		{
			return button;
		}
	}
	return nullptr;
}

bool listShown(QWidget* host, const QString& surface)
{
	const ItemListPanel* panel = ItemListPanel::find(host, surface);
	return panel != nullptr && panel->isVisible();
}

//! Click @a surface's List button under @a root twice: the list of @a host opens, then closes.
void clickOpensAndCloses(QWidget* root, QWidget* host, const QString& surface)
{
	QToolButton* button = listButton(root, surface);
	QVERIFY2(button != nullptr, qPrintable(QStringLiteral("no List button for ") + surface));
	QVERIFY2(!button->accessibleName().isEmpty(), qPrintable(surface));
	QVERIFY2(!button->icon().isNull(), qPrintable(surface));
	QVERIFY(!listShown(host, surface));
	button->click();
	QVERIFY2(listShown(host, surface), qPrintable(surface + QStringLiteral(": the list did not open")));
	button->click();  // as Ctrl+Shift+L: a second press closes it
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QVERIFY2(!listShown(host, surface), qPrintable(surface + QStringLiteral(": the list did not close")));
}

QMenu* viewMenu()
{
	for (QAction* top : getGUI()->mainWindow()->menuBar()->actions())
	{
		if (top->menu() != nullptr && top->text().remove(QLatin1Char('&')) == QLatin1String("View")) { return top->menu(); }
	}
	return nullptr;
}

QMenu* announcementsMenu(QMenu* view)
{
	for (QAction* action : view->actions())
	{
		if (action->menu() != nullptr && action->menu()->objectName() == QLatin1String("announcementsMenu")) { return action->menu(); }
	}
	return nullptr;
}

//! The level whose entry is checked, or "" when none or several are.
QString checkedLevel(QMenu* menu)
{
	QStringList checked;
	for (QAction* action : menu->actions())
	{
		if (action->isChecked()) { checked << action->data().toString(); }
	}
	return checked.size() == 1 ? checked.first() : QString();
}

//! A click on the first cell of @a row in @a panel's list, with @a modifiers held: what a user's mouse does.
void clickListRow(ItemListPanel* panel, int row, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
	QTableView* table = panel->table();
	const QModelIndex index = table->model()->index(row, 0);
	QTest::mouseClick(table->viewport(), Qt::LeftButton, modifiers, table->visualRect(index).center());
}

//! The rows @a panel's list shows as selected, in row order.
QList<int> selectedRowNumbers(ItemListPanel* panel)
{
	QList<int> rows;
	for (const QModelIndex& index : panel->table()->selectionModel()->selectedRows()) { rows.append(index.row()); }
	std::sort(rows.begin(), rows.end());
	return rows;
}

} // namespace

class ItemListButtonsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theNoteEditorsToolbarListsTheNotes()
	{
		NoteEditor* editor = getGUI()->noteEditor();
		QVERIFY(editor != nullptr);
		QWidget* toolbar = editor->findChild<QWidget*>(QStringLiteral("noteEditorToolbar"));
		QVERIFY(toolbar != nullptr);
		QVERIFY2(listButton(toolbar, QStringLiteral("notes")) != nullptr, "the List button is not on the toolbar");
		clickOpensAndCloses(editor, editor->canvas(), QStringLiteral("notes"));
	}

	// cluster new-p18-41: the notes list itself picks several notes (ExtendedSelection), not only the canvas, and the
	// registered window.screenshot renders the state that pick leaves - the picture the fix is reviewed with.
	void theNotesListSelectsSeveralNotes()
	{
		const QString track = invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}})
			.result.value(QStringLiteral("track")).toString();
		const QString clip = invoke(QStringLiteral("clip.add"), {{QStringLiteral("track"), track},
			{QStringLiteral("position"), 0}}).result.value(QStringLiteral("clip")).toString();
		QVERIFY2(!track.isEmpty() && !clip.isEmpty(), "no clip to list");
		for (int key = 60; key <= 64; key += 2)
		{
			QVERIFY(invoke(QStringLiteral("note.add"), {{QStringLiteral("clip"), clip}, {QStringLiteral("key"), key},
				{QStringLiteral("position"), 0}, {QStringLiteral("length"), 48}, {QStringLiteral("velocity"), 100}}).ok);
		}
		QVERIFY(invoke(QStringLiteral("window.note_editor_set"), {{QStringLiteral("clip"), clip}}).ok);
		NoteEditor* editor = getGUI()->noteEditor();
		QVERIFY(editor != nullptr);
		QToolButton* button = listButton(editor, QStringLiteral("notes"));
		QVERIFY2(button != nullptr, "no List button for the notes");
		button->click();  // the toolbar's List button, which runs window.item_list and activates the list
		ItemListPanel* panel = ItemListPanel::find(editor->canvas(), QStringLiteral("notes"));
		QVERIFY2(panel != nullptr && panel->isVisible(), "the notes list did not open");
		QCOMPARE(panel->table()->model()->rowCount(), 3);
		clickListRow(panel, 0);
		clickListRow(panel, 1, Qt::ControlModifier);
		QCOMPARE(selectedRowNumbers(panel), (QList<int>{0, 1}));
		// What that pick looks like: the list's own window, captured through the control socket's screenshot command.
		// window.screenshot renders the active window, and the press that opened the list activated it last.
		panel->raise();
		panel->activateWindow();
		QTRY_VERIFY2(QApplication::activeWindow() == panel, "the notes list is not the active window");
		const QString path = QDir(QCoreApplication::applicationDirPath())
			.absoluteFilePath(QStringLiteral("zene-notes-list-multi-select.png"));
		QFile::remove(path);
		const ControlResult shot = invoke(QStringLiteral("window.screenshot"), {{QStringLiteral("path"), path},
			{QStringLiteral("window"), QStringLiteral("active")}});
		QVERIFY2(shot.ok, qPrintable(shot.errorMessage));
		QCOMPARE(shot.result.value(QStringLiteral("width")).toInt(), panel->width());
		QCOMPARE(shot.result.value(QStringLiteral("height")).toInt(), panel->height());
		QVERIFY2(QFileInfo::exists(path), qPrintable(path));
		button->click();  // and a second press closes it, as Ctrl+Shift+L does
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	}

	void theControllerLaneHasItsOwnListButton()
	{
		NoteEditor* editor = getGUI()->noteEditor();
		QToolButton* button = listButton(editor, QStringLiteral("controller"));
		QVERIFY2(button != nullptr, "no List button for the controller lane");
		QVERIFY2(button->isHidden(), "shown while the lane shows a note expression, not a controller");
		editor->setControllerLane(QStringLiteral("cc:7"));
		QVERIFY(!button->isHidden());
		QWidget* lane = editor->findChild<QWidget*>(QStringLiteral("noteControllerLane"));
		QVERIFY(lane != nullptr);
		clickOpensAndCloses(editor, lane, QStringLiteral("controller"));
		editor->setControllerLane(QString());
		QVERIFY(button->isHidden());
	}

	void theArrangersToolbarListsTheClips()
	{
		SongEditorWindow* window = getGUI()->songEditor();
		QVERIFY(window != nullptr);
		clickOpensAndCloses(window, window->m_editor, QStringLiteral("clips"));
	}

	void theXyPadListsItsAxes()
	{
		while (Engine::mixer()->numChannels() <= 1) { Engine::mixer()->createChannel(); }
		XyPadDialog pad(control::channelIdOf(Engine::mixer()->mixerChannel(1)));
		pad.show();
		QVERIFY(QTest::qWaitForWindowExposed(&pad));
		clickOpensAndCloses(&pad, &pad, QStringLiteral("xy"));
	}

	void theTakeLanesListTheirComp()
	{
		const QString id = invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
			.result.value(QStringLiteral("track")).toString();
		QVERIFY(!id.isEmpty());
		TakeLanesPanel panel(id);
		panel.show();
		QVERIFY(QTest::qWaitForWindowExposed(&panel));
		auto* strip = panel.findChild<CompSwipeStrip*>();
		QVERIFY(strip != nullptr);
		// listButton() matches on the BUTTON's controlCommand: TakeLanesPanelTest's rule that every button on the panel
		// declares the command it runs holds for this one too.
		clickOpensAndCloses(&panel, strip, QStringLiteral("comp"));
	}

	void eachTakeLanesPanelListsItsOwnComp()
	{
		// Two panels open: a press lists the strip of the panel it was pressed on, whichever panel was active before.
		// (The strip is no ancestor of the panel's other widgets, so the button must hand it the focus first.)
		std::vector<std::unique_ptr<TakeLanesPanel>> panels;
		for (int i = 0; i < 2; ++i)
		{
			const QString id = invoke(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("sample")}})
				.result.value(QStringLiteral("track")).toString();
			panels.push_back(std::make_unique<TakeLanesPanel>(id));
			panels.back()->show();
			QVERIFY(QTest::qWaitForWindowExposed(panels.back().get()));
		}
		for (std::size_t pressed = 0; pressed < panels.size(); ++pressed)
		{
			TakeLanesPanel* panel = panels[pressed].get();
			panel->activateWindow();  // what the press itself does to its window
			if (!QTest::qWaitForWindowActive(panel)) { QSKIP("this platform does not activate windows"); }
			listButton(panel, QStringLiteral("comp"))->click();
			for (std::size_t other = 0; other < panels.size(); ++other)
			{
				auto* strip = panels[other]->findChild<CompSwipeStrip*>();
				QCOMPARE(listShown(strip, QStringLiteral("comp")), other == pressed);
			}
			listButton(panel, QStringLiteral("comp"))->click();
			QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		}
	}

	//! new-p15-88 through the real entry points: the List button opens the list, a second press
	//! closes it (WA_DeleteOnClose queues the deferred delete) and an immediate third press -
	//! before any event is processed - must open a fresh panel that survives the queued delete.
	//! When ZENE_ITEMLIST_SHOT names a path, the reopened panel is captured with window.screenshot.
	void reopeningTheNoteListAtOnceKeepsItOpen()
	{
		NoteEditor* editor = getGUI()->noteEditor();
		QVERIFY(editor != nullptr);
		QWidget* toolbar = editor->findChild<QWidget*>(QStringLiteral("noteEditorToolbar"));
		QVERIFY(toolbar != nullptr);
		QToolButton* button = listButton(toolbar, QStringLiteral("notes"));
		QVERIFY2(button != nullptr, "the List button is not on the toolbar");
		const QString pointerKey = QStringLiteral("notes");
		auto panelNow = [this, editor, pointerKey] { return ItemListPanel::find(editor->canvas(), pointerKey); };
		QVERIFY2(!listShown(editor->canvas(), pointerKey), "the note list is already open");

		button->click();  // opens, through the button itself
		QCoreApplication::processEvents();
		QVERIFY2(listShown(editor->canvas(), pointerKey), "the List button did not open the note list");
		ItemListPanel* first = panelNow();
		QVERIFY(first != nullptr);

		button->click();  // closes it: WA_DeleteOnClose queues the deferred deletion, none processed yet
		button->click();  // reopens at once: must not reuse the closing panel
		ItemListPanel* reopened = panelNow();
		QVERIFY(reopened != nullptr);
		QVERIFY2(reopened != first, "the reopened list is the panel already scheduled for deletion");
		QVERIFY2(reopened->isVisible(), "the reopened list is not shown");

		// The queued deferred delete lands now: it must remove only the closing panel.
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(panelNow() == reopened && reopened->isVisible(), "the reopened list was deleted with the closing one");

		const QString shotPath = qEnvironmentVariable("ZENE_ITEMLIST_SHOT");
		if (!shotPath.isEmpty())
		{
			reopened->raise();
			reopened->activateWindow();
			QCoreApplication::processEvents();
			const ControlResult taken = invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), shotPath}, {QStringLiteral("window"), QStringLiteral("active")}});
			const bool viaCommand = taken.ok && QApplication::activeWindow() == reopened
				&& taken.result.value(QStringLiteral("width")).toInt() == reopened->width()
				&& taken.result.value(QStringLiteral("height")).toInt() == reopened->height();
			if (viaCommand)
			{
				qInfo().noquote() << "captured the reopened note list with window.screenshot window=active:" << shotPath;
			}
			else
			{
				qInfo().noquote() << "window.screenshot did not render the reopened list ("
					<< (taken.ok ? QStringLiteral("no active window") : taken.errorMessage)
					<< "); grabbing it instead:" << shotPath;
				QVERIFY2(reopened->grab().save(shotPath, "PNG"), qPrintable(shotPath));
			}
		}

		button->click();  // closes the fresh panel again, as a person would leave it
		QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
		QVERIFY2(!listShown(editor->canvas(), pointerKey), "the note list did not close again");
	}

	void theViewMenuSetsTheAnnouncementLevel()
	{
		QMenu* view = viewMenu();
		QVERIFY(view != nullptr);
		emit view->aboutToShow();  // MainWindow rebuilds the View menu as it opens
		QMenu* menu = announcementsMenu(view);
		QVERIFY2(menu != nullptr, "no Screen Reader Announcements entry in the View menu");
		QCOMPARE(menu->actions().size(), a11y::announceLevelNames().size());
		for (QAction* action : menu->actions())
		{
			QVERIFY(action->isCheckable());
			QVERIFY(action->isEnabled());
			QCOMPARE(action->property("controlCommand").toString(), QStringLiteral("view.announcements"));
		}
		QCOMPARE(checkedLevel(menu), QStringLiteral("all"));  // the default

		QAction* errors = nullptr;
		for (QAction* action : menu->actions())
		{
			if (action->data().toString() == QLatin1String("errors")) { errors = action; }
		}
		QVERIFY(errors != nullptr);
		errors->trigger();
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::Errors);
		QCOMPARE(checkedLevel(menu), QStringLiteral("errors"));

		// Set elsewhere (the socket, undo), the entry follows when the menu opens again - rebuilt or not.
		QVERIFY(invoke(QStringLiteral("view.announcements"), {{QStringLiteral("level"), QStringLiteral("off")}}).ok);
		emit view->aboutToShow();
		menu = announcementsMenu(view);
		QVERIFY(menu != nullptr);
		emit menu->aboutToShow();
		QCOMPARE(checkedLevel(menu), QStringLiteral("off"));
		QCOMPARE(view->findChildren<QMenu*>(QStringLiteral("announcementsMenu")).size(), 1);  // one menu, not one per opening
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);
		QVERIFY(invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(a11y::announceLevel(), a11y::AnnounceLevel::All);
		emit menu->aboutToShow();
		QCOMPARE(checkedLevel(menu), QStringLiteral("all"));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ItemListButtonsTest)
#include "ItemListButtonsTest.moc"
