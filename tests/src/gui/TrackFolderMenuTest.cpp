/*
 * TrackFolderMenuTest.cpp - folders from the interface: make one, fill it, collapse it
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

/*! The M3 folder surface, in the real application: the song editor's "Add folder track" makes a
 *  folder (track.add), a track's Folder menu moves it in (track.set_folder), the folder's own menu
 *  collapses it (track.folder_set_collapsed) - and a collapsed folder's children leave the track
 *  list while the folder's row stays - pins it and switches its routing. A collapse sent over the
 *  socket redraws the list too, through TrackFolder::stateChanged. And (0.5.0 E21) a pinned folder's
 *  row stays on screen while the list scrolls: it sits in the strip above the scroll area, leaving a
 *  zero-height placeholder at its index in the scrolling list, and an unpin puts it back there. */

#include <QtTest>

#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QLayout>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolBar>
#include <QToolButton>

#include "ControlRegistry.h"
#include "ControlStructuralSupport.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "PatternStore.h"
#include "Song.h"
#include "SongEditor.h"
#include "TrackContainer.h"
#include "TrackFolder.h"
#include "TrackFolderMenu.h"
#include "TrackGrip.h"
#include "TrackLabelButton.h"
#include "TrackPinStrip.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The action in @a menu (searched through its submenus) whose text is @a text.
QAction* actionIn(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
		if (action->menu() != nullptr)
		{
			if (QAction* inner = actionIn(action->menu(), text)) { return inner; }
		}
	}
	return nullptr;
}

TrackView* viewOf(const Track* track)
{
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		if (view->getTrack() == track) { return view; }
	}
	return nullptr;
}

/*! new-p12-288: the height the scrolling list gives to the rows it shows - a pinned row sits in the strip
 *  above it and a hidden row takes no room, so a zero-height placeholder is all that is left of the pinned
 *  row's slot. It must equal the content widget's own height. */
int scrollingRowsHeight(TrackContainerView* editor)
{
	QWidget* content = editor->contentWidget()->widget();
	int sum = 0;
	for (TrackView* view : editor->trackViews())
	{
		if (view->parentWidget() == content && view->isVisible()) { sum += view->height(); }
	}
	return sum;
}

//! The collapse arrow in @a view's header column, or nullptr.
QToolButton* collapseArrowOf(TrackView* view)
{
	return view->getTrackSettingsWidget()->findChild<QToolButton*>(
		QStringLiteral("folderCollapseArrow"), Qt::FindDirectChildrenOnly);
}

//! A track row's position in the arranger's list.
int rowOf(const Track* track)
{
	return getGUI()->songEditor()->m_editor->trackViews().indexOf(viewOf(track));
}

//! gui-1129: the real drag - the pointer presses @a view's grip, moves to @a fraction of the way down
//! @a target's row, and lets go. The events are the ones Qt delivers; only their positions are chosen.
void dragGripOnto(TrackView* view, const TrackView* target, double fraction)
{
	TrackGrip* grip = view->getTrackOperationsWidget()->getTrackGrip();
	const QPoint gripPoint(1, 1);
	QMouseEvent press(QEvent::MouseButtonPress, gripPoint, grip->mapToGlobal(gripPoint),
		Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(grip, &press);

	const QPoint global = target->mapToGlobal(QPoint(40, static_cast<int>(target->height() * fraction)));
	QMouseEvent move(QEvent::MouseMove, view->mapFromGlobal(global), global,
		Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
	QApplication::sendEvent(view, &move);

	QMouseEvent release(QEvent::MouseButtonRelease, gripPoint, grip->mapToGlobal(gripPoint),
		Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
	QApplication::sendEvent(grip, &release);
}

//! A sample track and a folder, both with rows: the track below the folder, or above it.
struct DragRows
{
	Track* track = nullptr;
	TrackFolder* folder = nullptr;
};

DragRows makeDragRows(bool trackAbove)
{
	DragRows rows;
	if (trackAbove) { rows.track = Track::create(Track::Type::Sample, Engine::getSong()); }
	rows.folder = dynamic_cast<TrackFolder*>(Track::create(Track::Type::Folder, Engine::getSong()));
	if (!trackAbove) { rows.track = Track::create(Track::Type::Sample, Engine::getSong()); }
	QCoreApplication::processEvents();
	return rows;
}

//! When ZENE_GUI1129_SHOT_DIR is set, the window as it looks now is written there as @a name (evidence only).
void saveShot(const char* name)
{
	const QString dir = qEnvironmentVariable("ZENE_GUI1129_SHOT_DIR");
	if (dir.isEmpty()) { return; }
	QCoreApplication::processEvents(); // the row moves' queued re-layout, so the picture shows the rows where they are
	getGUI()->mainWindow()->grab().save(dir + QLatin1Char('/') + QLatin1String(name));
}

//! new-p17-195: the product's own window.screenshot of the visible Move-to popup, when
//! ZENE_MOVE_TO_FOLDER_SHOT names a path; falls back to the popup's own grab() offscreen.
QMenu* moveToSubmenuOf(QMenu* menu)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == QObject::tr("Move to folder") && action->menu() != nullptr)
		{
			return action->menu();
		}
		if (action->menu() != nullptr)
		{
			if (QMenu* inner = moveToSubmenuOf(action->menu())) { return inner; }
		}
	}
	return nullptr;
}

void saveMoveToShot(QMenu* moveTo, const QString& path)
{
	if (path.isEmpty() || moveTo == nullptr) { return; }
	QCoreApplication::processEvents();
	moveTo->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == moveTo)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok && QFileInfo::exists(path)) { return; }
		qWarning() << "window.screenshot refused:" << taken.errorMessage << "- falling back to grab()";
	}
	else
	{
		qInfo() << "offscreen: popup is not the active window, capturing its own grab()";
	}
	moveTo->grab().save(path, "PNG");
}

} // namespace

class TrackFolderMenuTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! gui-1129: a folder's row has a collapse arrow; clicking it hides the children and clicking again
	//! shows them, and a collapse made from the socket turns the arrow too.
	void aFolderRowHasACollapseArrowThatFoldsItsChildren()
	{
		auto* folder = dynamic_cast<TrackFolder*>(Track::create(Track::Type::Folder, Engine::getSong()));
		Track* child = Track::create(Track::Type::Sample, Engine::getSong());
		Track* plain = Track::create(Track::Type::Sample, Engine::getSong());
		QCoreApplication::processEvents();
		QVERIFY(folder != nullptr && viewOf(child) != nullptr && viewOf(plain) != nullptr);
		child->setParentFolder(folder);

		QToolButton* arrow = collapseArrowOf(viewOf(folder));
		QVERIFY2(arrow != nullptr, "the folder's row has no collapse arrow");
		QVERIFY2(collapseArrowOf(viewOf(plain)) == nullptr, "an ordinary track's row has a collapse arrow");
		QCOMPARE(arrow->arrowType(), Qt::DownArrow);

		arrow->click();
		QVERIFY(folder->isCollapsed());
		QTRY_VERIFY(!viewOf(child)->isVisible());
		QVERIFY(viewOf(folder)->isVisible());
		QTRY_COMPARE(arrow->arrowType(), Qt::RightArrow);

		arrow->click();
		QVERIFY(!folder->isCollapsed());
		QTRY_VERIFY(viewOf(child)->isVisible());
		QTRY_COMPARE(arrow->arrowType(), Qt::DownArrow);

		// A collapse from the socket turns the arrow as well.
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.folder_set_collapsed"),
			{{QStringLiteral("track"), control::trackIdOf(folder)}, {QStringLiteral("collapsed"), true}}).ok);
		QTRY_COMPARE(arrow->arrowType(), Qt::RightArrow);
	}

	//! gui-1129: dropping a dragged track on a folder's row makes it a child, under the folder's row; the arrow
	//! then hides it and shows it again.
	void draggingATrackOntoAFolderMakesItAChildThatTheArrowCollapses()
	{
		const DragRows rows = makeDragRows(false);
		QVERIFY(rows.folder != nullptr && viewOf(rows.track) != nullptr && viewOf(rows.folder) != nullptr);
		QVERIFY(rowOf(rows.track) > rowOf(rows.folder));

		dragGripOnto(viewOf(rows.track), viewOf(rows.folder), 0.5);
		QCOMPARE(rows.track->parentFolder(), rows.folder);
		QVERIFY2(rowOf(rows.track) > rowOf(rows.folder), "the child's row is not under the folder's row");
		saveShot("drag-folder-child.png");

		QToolButton* arrow = collapseArrowOf(viewOf(rows.folder));
		QVERIFY(arrow != nullptr);
		arrow->click();
		QTRY_VERIFY(!viewOf(rows.track)->isVisible());
		saveShot("drag-folder-collapsed.png");
		arrow->click();
		QTRY_VERIFY(viewOf(rows.track)->isVisible());
	}

	//! gui-1129: a track dragged down onto a folder joins it too, and the drop is one undo step - the folder
	//! move's own - that takes it back out and puts its row back where it was; redo moves it in again.
	void aDragIntoAFolderIsOneUndoStep()
	{
		const DragRows rows = makeDragRows(true);
		QVERIFY(rows.folder != nullptr && viewOf(rows.track) != nullptr && viewOf(rows.folder) != nullptr);
		QVERIFY(rowOf(rows.track) < rowOf(rows.folder));
		const int before = rowOf(rows.track);
		dragGripOnto(viewOf(rows.track), viewOf(rows.folder), 0.5);
		QCOMPARE(rows.track->parentFolder(), rows.folder);
		QCOMPARE(rowOf(rows.track), rowOf(rows.folder) + 1);
		QCOMPARE(control::trackIndexIn(Engine::getSong(), rows.track), rowOf(rows.track));

		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo")).ok);
		QVERIFY(rows.track->parentFolder() == nullptr);
		QCOMPARE(rowOf(rows.track), before);
		QCOMPARE(control::trackIndexIn(Engine::getSong(), rows.track), rowOf(rows.track));

		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.redo")).ok);
		QCOMPARE(rows.track->parentFolder(), rows.folder);
		QCOMPARE(rowOf(rows.track), rowOf(rows.folder) + 1);
	}

	//! gui-1129: a track dropped on a folder that already has a child lands under that child, the folder's
	//! last descendant, and the arrow still hides and shows both.
	void aDroppedTrackLandsUnderTheFoldersLastChild()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		auto* folder = dynamic_cast<TrackFolder*>(Track::create(Track::Type::Folder, Engine::getSong()));
		Track* child = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(folder != nullptr);
		child->setParentFolder(folder);
		QCoreApplication::processEvents();
		QVERIFY(viewOf(track) != nullptr && viewOf(folder) != nullptr && viewOf(child) != nullptr);
		QVERIFY(rowOf(track) < rowOf(folder) && rowOf(folder) < rowOf(child));

		dragGripOnto(viewOf(track), viewOf(folder), 0.5);
		QCOMPARE(track->parentFolder(), folder);
		QCOMPARE(rowOf(track), rowOf(child) + 1);
		QCOMPARE(child->parentFolder(), folder);
		saveShot("drag-down-under-last-child.png");

		QToolButton* arrow = collapseArrowOf(viewOf(folder));
		QVERIFY(arrow != nullptr);
		arrow->click();
		QTRY_VERIFY(!viewOf(track)->isVisible() && !viewOf(child)->isVisible());
		saveShot("drag-down-under-last-child-collapsed.png");
		arrow->click();
		QTRY_VERIFY(viewOf(track)->isVisible() && viewOf(child)->isVisible());
	}

	//! gui-1129: a drag that reaches the far side of the folder's row still only reorders, so a track can pass a folder.
	void draggingPastAFolderOnlyReorders()
	{
		const DragRows rows = makeDragRows(false);
		QVERIFY(rows.folder != nullptr && viewOf(rows.track) != nullptr && viewOf(rows.folder) != nullptr);
		QVERIFY(rowOf(rows.track) > rowOf(rows.folder));

		dragGripOnto(viewOf(rows.track), viewOf(rows.folder), 0.1);
		QVERIFY(rows.track->parentFolder() == nullptr);
		QVERIFY(rowOf(rows.track) < rowOf(rows.folder));
	}

	//! new-p17-195: "Move to folder" lists only the folders of the track's own container.
	//! A pattern-store track must see the pattern-store folder and not the song folder;
	//! a song track must see the song folder and not the pattern-store folder. The refused
	//! cross-container join (TrackFolder::canHold) is what the menu must not offer.
	//! The pattern folder is made last, by direct construction: Track::create's post-step
	//! creates clips for existing patterns, and a folder's clip is null (a separate defect),
	//! so the factory path would crash before the menu is even built.
	void moveToFolderListsOnlyTheTracksOwnContainerFolders()
	{
		TrackContainer* song = Engine::getSong();
		TrackContainer* store = Engine::patternStore();
		QVERIFY(song != nullptr && store != nullptr);
		Track* patternTrack = Track::create(Track::Type::Instrument, store);
		auto* songFolder = dynamic_cast<TrackFolder*>(Track::create(Track::Type::Folder, song));
		Track* songTrack = Track::create(Track::Type::Sample, song);
		TrackFolder* storeFolder = new TrackFolder(store);
		QVERIFY(songFolder != nullptr && patternTrack != nullptr && songTrack != nullptr);
		songFolder->setName(QStringLiteral("SongFolderHere"));
		storeFolder->setName(QStringLiteral("PatternFolderHere"));
		QCoreApplication::processEvents();

		QMenu patternMenu;
		addTrackFolderMenu(&patternMenu, patternTrack);
		QVERIFY2(actionIn(&patternMenu, QStringLiteral("PatternFolderHere")) != nullptr,
			"the pattern track's Move to folder omits the pattern-store folder");
		QVERIFY2(actionIn(&patternMenu, QStringLiteral("SongFolderHere")) == nullptr,
			"the pattern track's Move to folder lists a song folder it cannot join");

		QMenu songMenu;
		addTrackFolderMenu(&songMenu, songTrack);
		QVERIFY2(actionIn(&songMenu, QStringLiteral("SongFolderHere")) != nullptr,
			"the song track's Move to folder omits the song folder");
		QVERIFY2(actionIn(&songMenu, QStringLiteral("PatternFolderHere")) == nullptr,
			"the song track's Move to folder lists a pattern-store folder it cannot join");

		// Drive the song track's real menu item: it joins its own container's folder.
		QAction* into = actionIn(&songMenu, QStringLiteral("SongFolderHere"));
		into->trigger();
		QCOMPARE(songTrack->parentFolder(), songFolder);

		// new-p17-195 round 2: the pattern track's listed folder must be joinable through
		// the same command path (child AND destination resolution), as one undo step.
		QAction* patternInto = actionIn(&patternMenu, QStringLiteral("PatternFolderHere"));
		QVERIFY(patternInto != nullptr);
		patternInto->trigger();
		QCOMPARE(patternTrack->parentFolder(), storeFolder);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.undo"), QJsonObject{}).ok);
		QVERIFY(patternTrack->parentFolder() == nullptr);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("control.redo"), QJsonObject{}).ok);
		QCOMPARE(patternTrack->parentFolder(), storeFolder);

		// "No folder" takes the pattern track back out through the same path.
		QMenu patternOut;
		addTrackFolderMenu(&patternOut, patternTrack);
		actionIn(&patternOut, QObject::tr("No folder"))->trigger();
		QVERIFY(patternTrack->parentFolder() == nullptr);

		QMenu* moveTo = moveToSubmenuOf(&patternMenu);
		QVERIFY(moveTo != nullptr);
		moveTo->popup(QPoint(10, 10));
		QCoreApplication::processEvents();
		saveMoveToShot(moveTo, qEnvironmentVariable("ZENE_MOVE_TO_FOLDER_SHOT"));
		moveTo->close();
	}

	void aFolderIsMadeFilledAndCollapsedFromTheInterface()
	{
		// "Add folder track" on the song editor's own toolbar.
		QAction* addFolder = nullptr;
		for (QToolBar* bar : getGUI()->songEditor()->findChildren<QToolBar*>())
		{
			for (QAction* action : bar->actions())
			{
				if (action->text() == SongEditorWindow::tr("Add folder track")) { addFolder = action; }
			}
		}
		QVERIFY2(addFolder != nullptr, "no Add folder track action on the song editor");
		addFolder->trigger();
		TrackFolder* folder = nullptr;
		for (Track* track : Engine::getSong()->tracks())
		{
			if (auto* candidate = dynamic_cast<TrackFolder*>(track)) { folder = candidate; }
		}
		QVERIFY2(folder != nullptr, "the action made no folder");

		Track* child = Track::create(Track::Type::Sample, Engine::getSong());
		QCoreApplication::processEvents();
		QVERIFY(viewOf(child) != nullptr);

		// The folder's row carries a header label showing the folder's own name, like every other row.
		TrackView* folderView = viewOf(folder);
		QVERIFY2(folderView != nullptr, "the folder has no row");
		auto* folderLabel = folderView->getTrackSettingsWidget()->findChild<TrackLabelButton*>(
			QString(), Qt::FindDirectChildrenOnly);
		QVERIFY2(folderLabel != nullptr, "the folder's row has no track label");
		QTRY_COMPARE(folderLabel->text(), folder->displayName());

		// The child's Folder menu moves it in.
		QMenu childMenu;
		addTrackFolderMenu(&childMenu, child);
		QAction* into = actionIn(&childMenu, folder->name());
		QVERIFY2(into != nullptr, "the Move to folder menu does not list the folder");
		into->trigger();
		QCOMPARE(child->parentFolder(), folder);
		// The child's row is indented, its settings column keeping its width.
		const int width = viewOf(child)->getTrackSettingsWidget()->width();
		QTRY_VERIFY(viewOf(child)->getTrackSettingsWidget()->contentsMargins().left() > 0);
		QCOMPARE(viewOf(child)->getTrackSettingsWidget()->width(), width);
		QCOMPARE(viewOf(folder)->getTrackSettingsWidget()->contentsMargins().left(), 0);

		// The folder's own menu collapses it: the child's row leaves the list, the folder's stays.
		QMenu folderMenu;
		addTrackFolderMenu(&folderMenu, folder);
		actionIn(&folderMenu, QObject::tr("Collapsed"))->trigger();
		QVERIFY(folder->isCollapsed());
		QTRY_VERIFY(!viewOf(child)->isVisible());
		QVERIFY(viewOf(folder)->isVisible());

		// Expanded over the socket: the list follows (stateChanged -> realignTracks).
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.folder_set_collapsed"),
			{{QStringLiteral("track"), control::trackIdOf(folder)}, {QStringLiteral("collapsed"), false}}).ok);
		QTRY_VERIFY(viewOf(child)->isVisible());

		QMenu again;
		addTrackFolderMenu(&again, folder);
		actionIn(&again, QObject::tr("Pinned"))->trigger();
		QVERIFY(folder->isPinned());

		// "No folder" takes the child back out.
		QMenu out;
		addTrackFolderMenu(&out, child);
		actionIn(&out, QObject::tr("No folder"))->trigger();
		QVERIFY(child->parentFolder() == nullptr);
		QTRY_COMPARE(viewOf(child)->getTrackSettingsWidget()->contentsMargins().left(), 0);
	}

	void aPinnedFolderStaysInViewWhileTheListScrolls()
	{
		SongEditor* editor = getGUI()->songEditor()->m_editor;
		Track* folder = Track::create(Track::Type::Folder, Engine::getSong());
		for (int i = 0; i < 40; ++i) { Track::create(Track::Type::Sample, Engine::getSong()); }
		QCoreApplication::processEvents();
		TrackView* view = viewOf(folder);
		QVERIFY(view != nullptr);
		const int index = editor->trackViews().indexOf(view);
		QWidget* content = editor->contentWidget()->widget();
		QLayout* rows = content->layout();

		const auto pin = [folder](bool on) {
			return ControlRegistry::instance()->invoke(QStringLiteral("track.set_pinned"),
				{{QStringLiteral("track"), control::trackIdOf(folder)}, {QStringLiteral("pinned"), on}}).ok;
		};
		QVERIFY(pin(true));
		TrackPinStrip* strip = editor->pinStrip();
		QTRY_VERIFY(strip->pinnedViews().contains(view));
		QCOMPARE(view->parentWidget(), strip);
		// Its index in the scrolling list holds a placeholder that takes no room, so every row below keeps its index.
		QVERIFY(rows->itemAt(index)->widget() != view);
		QCOMPARE(rows->itemAt(index)->widget()->height(), 0);

		// Scroll to the end of the list: the folder's own row would be far above the viewport, and it is in view.
		QScrollBar* scroll = editor->contentWidget()->verticalScrollBar();
		QTRY_VERIFY(scroll->maximum() > 0);
		scroll->setValue(scroll->maximum());
		QTRY_VERIFY(strip->isVisible());
		QVERIFY(view->isVisible());
		const int viewBottom = view->mapTo(editor, QPoint(0, view->height())).y();
		QVERIFY2(viewBottom <= editor->contentWidget()->geometry().top(), "the pinned row is not above the scrolling tracks");
		QVERIFY(view->mapTo(editor, QPoint(0, 0)).y() >= 0);

		// Unpinned, the row goes back into the scrolling list at its own index.
		QVERIFY(pin(false));
		QTRY_COMPARE(view->parentWidget(), content);
		QCOMPARE(rows->itemAt(index)->widget(), view);
		QVERIFY(!strip->pinnedViews().contains(view));
		QVERIFY(view->isVisible());
	}

	//! gui-1030-main: the song editor's proportional-snap toolbar action turns proportional snap on
	//! (SongEditor::toggleProportionalSnap), checks itself and shows the "Snap: ..." readout; a second
	//! click undoes all three.
	void proportionalSnapActionTogglesSnapAndReadout()
	{
		SongEditorWindow* window = getGUI()->songEditor();
		QAction* snap = nullptr;
		for (QToolBar* bar : window->findChildren<QToolBar*>())
		{
			for (QAction* action : bar->actions())
			{
				if (action->text() == SongEditorWindow::tr("Toggle proportional snap on/off")) { snap = action; }
			}
		}
		QVERIFY2(snap != nullptr, "no proportional snap action on the song editor");
		QVERIFY(snap->isCheckable());
		QVERIFY(!snap->isChecked());

		// The readout is the pixmap-less label in the same toolbar as the snap action (pixmap(Qt::ReturnByValue) builds on Qt 5.15 and Qt 6).
		QLabel* readout = nullptr;
		for (QToolBar* bar : window->findChildren<QToolBar*>())
		{
			if (!bar->actions().contains(snap)) { continue; }
			for (QLabel* label : bar->findChildren<QLabel*>())
			{
				if (label->pixmap(Qt::ReturnByValue).isNull()) { readout = label; }
			}
		}
		QVERIFY2(readout != nullptr, "no Snap readout label in the snap toolbar");

		QSignalSpy changed(window->m_editor, &SongEditor::proportionalSnapChanged);
		snap->trigger();
		QCOMPARE(changed.count(), 1);
		QVERIFY(snap->isChecked());
		QVERIFY2(readout->text().startsWith(QStringLiteral("Snap: ")), qPrintable(readout->text()));
		QCOMPARE(readout->text(), QStringLiteral("Snap: ") + window->m_editor->getSnapSizeString());

		snap->trigger();
		QCOMPARE(changed.count(), 2);
		QVERIFY(!snap->isChecked());
		QVERIFY(readout->text().isEmpty());
	}

	void autoRepeatSpaceDoesNotRetogglePlayback()
	{
		ControlRegistry::instance()->invoke(QStringLiteral("transport.stop"), QJsonObject{});
		SongEditorWindow* editor = getGUI()->songEditor();
		QVERIFY(editor != nullptr);
		editor->togglePlayStop();
		QVERIFY(Engine::getSong()->isPlaying());
		QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(getGUI()->mainWindow(), &repeat);
		QVERIFY2(Engine::getSong()->isPlaying(), "an auto-repeat Space press toggled playback off");
		QKeyEvent editorRepeat(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QString(), true, 1);
		QApplication::sendEvent(editor, &editorRepeat);
		QVERIFY2(Engine::getSong()->isPlaying(), "an auto-repeat Space press sent to the song editor toggled playback off");
		ControlRegistry::instance()->invoke(QStringLiteral("transport.stop"), QJsonObject{});
	}

	/*! new-p12-288: a pinned folder's row leaves a ZERO-height placeholder at its own index in the scrolling
	 *  list (include/TrackPinStrip.h), so it takes no room and every row below it stays where it was drawn -
	 *  which is exactly where trackViewAt() puts it, because it skips the pinned row without advancing y_cnt.
	 *  If the placeholder ever measured anything, or the hit test counted the pinned row, the rows below would
	 *  be off by that height and a click would land on the wrong track. */
	void aPinnedRowsPlaceholderDoesNotShiftHitTesting()
	{
		SongEditor* editor = getGUI()->songEditor()->m_editor;
		Track* folder = Track::create(Track::Type::Folder, Engine::getSong());
		for (int i = 0; i < 4; ++i) { Track::create(Track::Type::Sample, Engine::getSong()); }
		QCoreApplication::processEvents();
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.set_pinned"),
			{{QStringLiteral("track"), control::trackIdOf(folder)}, {QStringLiteral("pinned"), true}}).ok);
		QTRY_VERIFY(editor->pinStrip()->pinnedViews().contains(viewOf(folder)));
		QWidget* content = editor->contentWidget()->widget();
		QLayout* rows = content->layout();
		const int index = editor->trackViews().indexOf(viewOf(folder));
		QVERIFY(index >= 0);
		// The pinned row's slot in the scrolling list holds a placeholder, and it measures nothing.
		QCOMPARE(rows->count(), editor->trackViews().count());
		QVERIFY(rows->itemAt(index)->widget() != viewOf(folder));
		QCOMPARE(rows->itemAt(index)->widget()->height(), 0);
		// The layout has settled: the drawn rows add up to the list's height, with no room for the placeholder.
		QTRY_COMPARE(scrollingRowsHeight(editor), content->height());
		// A row's y() is a position in the scrolling list; with the list unscrolled that is also what
		// trackViewAt() takes (a mouse position in the viewport, plus the scrollbar's value - which is what
		// SongEditor::mousePressEvent passes it).
		QScrollBar* scroll = editor->contentWidget()->verticalScrollBar();
		scroll->setValue(0);
		QCOMPARE(scroll->value(), 0);
		// Every drawn row sits exactly where the hit test looks for it, the rows below the folder included.
		int checked = 0;
		int belowTheFolder = 0;
		for (TrackView* view : editor->trackViews())
		{
			if (view->parentWidget() != content || !view->isVisible()) { continue; }
			const int row = editor->trackViews().indexOf(view);
			const QString where = QStringLiteral("the hit test misses row %1 (y %2, h %3)")
				.arg(row).arg(view->y()).arg(view->height());
			QVERIFY2(editor->trackViewAt(view->y()) == view, qPrintable(where + QStringLiteral(" at its first pixel")));
			QVERIFY2(editor->trackViewAt(view->y() + view->height() - 1) == view,
				qPrintable(where + QStringLiteral(" at its last pixel")));
			++checked;
			belowTheFolder += row > index ? 1 : 0;
		}
		QVERIFY2(checked >= 4, "too few rows were drawn to check");
		QVERIFY2(belowTheFolder >= 1, "no row below the pinned folder's placeholder was checked");
	}

	/*! new-p15-230: TrackContainerView::clearAllTracks() (the Song::clearProject path,
	 *  src/core/Song.cpp:2018) deletes every TrackView and its track but used to leave the
	 *  pin strip holding the deleted pinned row: the strip stayed shown, its zero-height
	 *  placeholder stayed in the scrolling list, and the placeholder map kept the dead
	 *  view pointer as its key until the next realignTracks() sync. removeAllTrackViews()
	 *  already synced after deleting; clearAllTracks() must too. Asserted synchronously,
	 *  before any event processing could trigger that next sync. This slot runs last:
	 *  it deletes the tracks the earlier slots accumulated. */
	void clearingAllTracksDropsThePinnedStripState()
	{
		SongEditor* editor = getGUI()->songEditor()->m_editor;
		TrackPinStrip* strip = editor->pinStrip();
		Track* folder = Track::create(Track::Type::Folder, Engine::getSong());
		Track::create(Track::Type::Sample, Engine::getSong());
		QCoreApplication::processEvents();
		TrackView* view = viewOf(folder);
		QVERIFY(view != nullptr);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.set_pinned"),
			{{QStringLiteral("track"), control::trackIdOf(folder)}, {QStringLiteral("pinned"), true}}).ok);
		QTRY_VERIFY(strip->pinnedViews().contains(view));
		QTRY_VERIFY(strip->isVisible());
		saveShot("clear-pinned-before.png");

		QWidget* content = editor->contentWidget()->widget();
		QLayout* rows = content->layout();
		const int index = editor->trackViews().indexOf(view);
		QVERIFY(index >= 0);
		QCOMPARE(rows->count(), editor->trackViews().count());
		QPointer<QWidget> placeholder(rows->itemAt(index)->widget());
		QVERIFY(placeholder != nullptr);
		QCOMPARE(placeholder->height(), 0);

		editor->clearAllTracks();

		QCOMPARE(editor->trackViews().count(), 0);
		QVERIFY2(placeholder.isNull(), "clearAllTracks left the pinned row's placeholder in the scrolling list");
		QCOMPARE(rows->count(), 0);
		QVERIFY2(!strip->isVisible(), "clearAllTracks left the empty pin strip shown");
		QVERIFY2(strip->pinnedViews().isEmpty(), "clearAllTracks left a deleted view registered in the pin strip");
		saveShot("clear-pinned-after.png");

		// A second cycle on the emptied container: a fresh pinned folder still pins,
		// and clearing again still drops it (a new view may reuse a deleted one's address).
		Track* again = Track::create(Track::Type::Folder, Engine::getSong());
		QCoreApplication::processEvents();
		TrackView* againView = viewOf(again);
		QVERIFY(againView != nullptr);
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("track.set_pinned"),
			{{QStringLiteral("track"), control::trackIdOf(again)}, {QStringLiteral("pinned"), true}}).ok);
		QTRY_VERIFY(strip->pinnedViews().contains(againView));
		editor->clearAllTracks();
		QCOMPARE(editor->trackViews().count(), 0);
		QVERIFY2(strip->pinnedViews().isEmpty(), "the second clearAllTracks left a deleted view in the pin strip");
		QVERIFY(!strip->isVisible());
		QCOMPARE(rows->count(), 0);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(TrackFolderMenuTest)
#include "TrackFolderMenuTest.moc"
