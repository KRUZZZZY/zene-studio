/*
 * AutomationLaneUndoOrderGuiTest.cpp - an undone removal puts the rows back where they were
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

/*! gui-1202 (cluster gui-1202-session-c-automation-lanes-track-childre, UX B18), in the real
 *  application: the first row of the arranger is a track that owns an automation lane, and two
 *  peers follow it. Removing it through its own Actions menu ("Remove this track") and pressing
 *  Ctrl+Z must draw the restored owner and lane back at the TOP, before the peers. The model puts
 *  the group back at its saved indexes; the VIEW for a restored track is built on the next
 *  event-loop turn, and appending that view there moved the whole group to the bottom of the
 *  arranger after the undo. This test reads the rows the window lays out, top to bottom, and
 *  compares them with the model and with the rows drawn before the removal.
 */

#include <QtTest>

#include <QAction>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include "AutomationTrack.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "InstrumentTrack.h"
#include "MainWindow.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackOperationsWidget.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

TrackView* viewOf(const Track* track)
{
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		if (view->getTrack() == track) { return view; }
	}
	return nullptr;
}

QString firstParameter(const QString& track)
{
	const QJsonArray parameters = run(QStringLiteral("automation.get_state"), {{QStringLiteral("track"), track}})
		.result.value(QStringLiteral("tracks")).toArray().first().toObject()
		.value(QStringLiteral("parameters")).toArray();
	return parameters.isEmpty() ? QString() : parameters.first().toObject().value(QStringLiteral("id")).toString();
}

int undoDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

//! The rows the arranger DRAWS, top to bottom, as track ids: the order the window shows.
QStringList drawnRows()
{
	QStringList rows;
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		rows.append(control::trackIdOf(view->getTrack()));
	}
	return rows;
}

//! Every track of the song in model order, as ids: where the rows belong.
QStringList modelRows()
{
	QStringList rows;
	for (const Track* track : Engine::getSong()->tracks()) { rows.append(control::trackIdOf(track)); }
	return rows;
}

bool trackExists(int id) { return Engine::getSong()->findTrackById(id) != nullptr; }

//! The action in @a menu whose text is @a text, nullptr when it is not offered.
QAction* actionNamed(QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! The menu action that declares the registry command @a command - Edit > Undo here.
QAction* actionForCommand(const QString& command)
{
	for (QAction* action : getGUI()->mainWindow()->findChildren<QAction*>(QString(), Qt::FindChildrenRecursively))
	{
		if (action->data().toString() == command) { return action; }
	}
	return nullptr;
}

//! Opens the menu that holds @a action, the way the product refreshes Undo's enablement.
bool openMenuOf(QAction* action)
{
	auto* menu = qobject_cast<QMenu*>(action->parent());
	if (menu == nullptr) { return false; }
	QMetaObject::invokeMethod(menu, "aboutToShow");
	return true;
}

//! Presses the key combination @a action is bound to on this platform, so the test follows the
//! user's own shortcut (Ctrl+Z on the offscreen theme) instead of naming a key.
void pressShortcut(QAction* action, QWidget* target)
{
	QVERIFY2(!action->shortcut().isEmpty(), "the Undo action carries no shortcut");
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
	const QKeyCombination combination = action->shortcut()[0];
	const Qt::Key key = combination.key();
	const Qt::KeyboardModifiers modifiers = combination.keyboardModifiers();
#else
	const int combined = action->shortcut()[0];
	const Qt::Key key = static_cast<Qt::Key>(combined & ~Qt::KeyboardModifierMask);
	const Qt::KeyboardModifiers modifiers = static_cast<Qt::KeyboardModifiers>(combined & Qt::KeyboardModifierMask);
#endif
	QTest::keyClick(target, key, modifiers);
}

//! Triggers "Remove this track" on @a ownerView's Actions menu, the way the user picks it. While the
//! modal "remove anyway?" box is up, @a answer is clicked on it; *asked says whether the box appeared.
void removeThroughMenu(TrackView* ownerView, QMessageBox::StandardButton answer, bool* asked)
{
	auto* operations = ownerView->findChild<TrackOperationsWidget*>();
	QVERIFY(operations != nullptr);
	QMenu* menu = nullptr;
	for (QPushButton* candidate : operations->findChildren<QPushButton*>())
	{
		if (candidate->menu() != nullptr) { menu = candidate->menu(); }
	}
	QVERIFY(menu != nullptr);
	emit menu->aboutToShow();  // the product builds the menu on aboutToShow
	QAction* remove = actionNamed(menu, QStringLiteral("Remove this track"));
	QVERIFY2(remove != nullptr, "the Actions menu offers no Remove this track");

	QTimer answerTimer;  // fires from inside the modal box's own event loop: no wall-clock wait
	answerTimer.setSingleShot(true);
	QObject::connect(&answerTimer, &QTimer::timeout, [answer, asked] {
		auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
		if (box == nullptr || box->button(answer) == nullptr) { return; }
		*asked = true;
		box->button(answer)->click();
	});
	answerTimer.start(0);
	remove->trigger();
	answerTimer.stop();
	QCoreApplication::processEvents();  // the deletion is queued
}

} // namespace

class AutomationLaneUndoOrderGuiTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // a real instrument, whose parameters a lane can take
		#endif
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

	//! The reported arrangement: the lane's owner first, its lane right under it, then two peers.
	void init()
	{
		Engine::projectJournal()->setJournalling(true);  // a failed test must not leave the journal off
		Engine::getSong()->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		m_track->loadInstrument(QStringLiteral("tripleoscillator"));
		QCoreApplication::processEvents();  // the owner's row is built on the next event-loop turn
		const ControlResult added = run(QStringLiteral("automation.lane_add"),
			{{QStringLiteral("track"), control::trackIdOf(m_track)},
				{QStringLiteral("parameter"), firstParameter(control::trackIdOf(m_track))}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		Track::create(Track::Type::Instrument, Engine::getSong());
		Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
		m_ownerView = viewOf(m_track);
		m_lane = dynamic_cast<AutomationTrack*>(Engine::getSong()->findTrackById(
			added.result.value(QStringLiteral("lane")).toString().mid(4).toInt()));
		QVERIFY2(m_ownerView != nullptr && m_lane != nullptr, "the owner's row or its lane is missing");
	}

	//! gui-1202 (UX B18): removing the FIRST track - the one that owns an automation lane - and
	//! pressing Ctrl+Z draws the rows back where they were, at the top, not at the bottom of the
	//! arranger. The removal is one undo step and Ctrl+Z takes exactly that one back.
	void undoingARemovalDrawsTheRowsBackAtTheirOwnPosition()
	{
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("trackdeletionwarning"), QStringLiteral("0"));
		const QStringList drawnBefore = drawnRows();
		QVERIFY2(drawnBefore.size() == 4,
			qPrintable(QStringLiteral("rows before the removal: %1").arg(drawnBefore.join(QLatin1Char(',')))));
		QCOMPARE(modelRows(), drawnBefore);  // the arrangement starts with model and rows in step
		const int ownerId = m_track->id();
		const int laneId = m_lane->id();
		const int depthBefore = undoDepth();

		bool asked = false;
		removeThroughMenu(m_ownerView, QMessageBox::Ok, &asked);
		QCoreApplication::processEvents();
		QVERIFY2(!asked, "a removal that recorded its undo asked a second question");
		QVERIFY2(!trackExists(ownerId) && !trackExists(laneId), "the owner and its lane were not removed");

		QAction* undo = actionForCommand(QStringLiteral("control.undo"));
		QVERIFY2(undo != nullptr, "the Edit menu offers no Undo");
		QVERIFY2(openMenuOf(undo), "Undo is not in a menu");
		QVERIFY2(undo->isEnabled(), "Undo is greyed out after a real removal");
		pressShortcut(undo, getGUI()->mainWindow());
		QCoreApplication::processEvents();
		QCOMPARE(undoDepth(), depthBefore);  // the removal went in as one step, and Ctrl+Z took exactly that one back
		QVERIFY2(trackExists(ownerId) && trackExists(laneId), "Ctrl+Z did not restore the owner and its lane");
		QCOMPARE(modelRows(), drawnBefore);  // the model puts them back at their saved indexes
		QCOMPARE(drawnRows(), drawnBefore);  // and the arranger draws them there, not at the end
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("trackdeletionwarning"), QStringLiteral("1"));
	}

private:
	QTemporaryDir m_home;
	InstrumentTrack* m_track = nullptr;
	AutomationTrack* m_lane = nullptr;
	TrackView* m_ownerView = nullptr;
};

QTEST_MAIN(AutomationLaneUndoOrderGuiTest)
#include "AutomationLaneUndoOrderGuiTest.moc"
