/*
 * MidiClipLinkedTransposeTest.cpp - the arranger's Transpose of a linked clip
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QSpinBox>
#include <QStringList>
#include <QTimer>

#include "Clip.h"
#include "ClipLinks.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiClipView.h"
#include "NoteEditor.h"
#include "PianoRoll.h"
#include "Note.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

constexpr tick_t Bar = 192;

MidiClip* midiClipAt(Track* track, tick_t start, tick_t length)
{
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(start)));
	clip->changeLength(TimePos(length));
	clip->setAutoResize(false);
	return clip;
}

MidiClipView* viewOf(const Clip* clip)
{
	for (MidiClipView* view : getGUI()->songEditor()->m_editor->findChildren<MidiClipView*>())
	{
		if (view->getClip() == clip) { return view; }
	}
	return nullptr;
}

/*! Every note key of \a track's clips, clip by clip, as "60,64".
 *
 *  Read afresh from the track rather than kept as a MidiClip pointer: an undo that restores a
 *  track re-creates its clips (ProjectJournal::restoreStep), so a pointer held across the undo
 *  would dangle. */
QString keysOf(Track* track)
{
	QStringList keys;
	for (Clip* clip : track->getClips())
	{
		for (const Note* note : static_cast<const MidiClip*>(clip)->notes())
		{
			keys.append(note == nullptr ? QStringLiteral("?") : QString::number(note->key()));
		}
	}
	return keys.join(QLatin1Char(','));
}

//! The visible popup menu (the clip's QMenu::exec shows it top-level), or nullptr.
QMenu* visibleMenu()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* menu = qobject_cast<QMenu*>(widget);
		if (menu != nullptr && menu->isVisible()) { return menu; }
	}
	return nullptr;
}

//! What the person's right-click -> Transpose -> type-the-interval path did.
struct MenuTranspose
{
	bool menuOpened = false;    //!< the right-click opened the clip's context menu
	bool itemFound = false;     //!< the menu carries the Transpose item
	bool dialogAnswered = false;  //!< the Transpose dialog was filled and accepted
};

//! The person's path (cluster new-p16-113): right-click \a view, trigger the menu's Transpose
//! item, and type @a semitones into the QInputDialog it opens, then accept. Both the menu and
//! the dialog run modal event loops, so the driving timers fire inside those loops (the
//! ClipMuteRepaintTest seam, 0-delay timers, no sleeps). The result is shared because every
//! timer outlives the stack frames that queued it.
std::shared_ptr<MenuTranspose> transposeFromTheContextMenu(ClipView* view, int semitones)
{
	auto result = std::make_shared<MenuTranspose>();
	QTimer::singleShot(0, view, [view, semitones, result] {
		QMenu* menu = visibleMenu();
		if (menu == nullptr) { return; }
		result->menuOpened = true;
		for (QAction* action : menu->actions())
		{
			if (action->text() == QStringLiteral("Transpose"))
			{
				result->itemFound = true;
				// The dialog opens inside the item's handler, nested inside this timer
				// slot: queue its answer so it fires in the dialog's own event loop.
				QTimer::singleShot(0, view, [view, semitones, result] {
					auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
					if (dialog == nullptr) { return; }
					if (auto* spin = dialog->findChild<QSpinBox*>())
					{
						spin->setValue(semitones);
					}
					else if (auto* field = dialog->findChild<QLineEdit*>())
					{
						field->setText(QString::number(semitones));
					}
					dialog->accept();
					result->dialogAnswered = true;
				});
				action->trigger();
				break;
			}
		}
		menu->close();
	});
	const QPoint at = view->rect().center();
	QContextMenuEvent event(QContextMenuEvent::Mouse, at, view->mapToGlobal(at));
	QCoreApplication::sendEvent(view, &event);
	return result;
}

//! window.screenshot of the main window into the caller's directory (or the temp one); true
//! when the command wrote a non-empty PNG (the SessionGridEnterHoldTest seam, cluster new-p15-201).
bool captureShot(const QString& name, QString* path)
{
	const QString dir = qEnvironmentVariable("ZENE_CLUSTER_SHOT_DIR", QDir::tempPath());
	*path = QDir(dir).filePath(QStringLiteral("cluster-new-p16-113-%1.png").arg(name));
	const ControlResult shot = ControlRegistry::instance()->invoke(
		QStringLiteral("window.screenshot"), {{QStringLiteral("path"), *path}});
	const QFileInfo file(*path);
	qInfo("capture %s: ok=%s bytes=%s", qPrintable(*path), shot.ok ? "true" : "false",
		qPrintable(QString::number(file.size())));
	return shot.ok && file.exists() && file.size() > 0;
}

} // namespace

//! The arranger's Transpose (MidiClipView::transposeSelection -> transposeClips) is driven here
//! through the real song editor and the real ProjectJournal. It is a file of its own because
//! Gate 7 (file-length) counts code lines and MidiClipLinkedEditTest is at the limit; the split is
//! the same one SampleClipWindowRemainderTest makes (cluster new-p12-222).
class MidiClipLinkedTransposeTest : public QObject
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
		m_editor = getGUI()->songEditor()->m_editor;
		QCoreApplication::processEvents();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
	}

	//! The arranger's Transpose of a linked clip is ONE undo step over the whole group. A peer on
	//! a track that is not selected is written by the mirror (MidiClip::notesChanged ->
	//! ClipLinks::mirrorContent), and its prior state has to be in the SAME step: two steps leave
	//! the group divergent after one Ctrl+Z (docs/LINKED-CLIPS.md §6.4, "one edit is one undo
	//! step").
	void transposingALinkedClipUndoesTheWholeGroupInOneStep()
	{
		auto* peerTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
		QVERIFY(peerTrack != nullptr && peerTrack != m_track);
		MidiClip* a = midiClipAt(m_track, 0, Bar);
		MidiClip* b = midiClipAt(peerTrack, 0, Bar);
		const int group = ClipLinks::allocateGroupId();
		a->setLinkId(group);
		b->setLinkId(group);
		a->addNote(Note(TimePos(24), TimePos(0), 60), false);
		a->addNote(Note(TimePos(24), TimePos(24), 64), false);
		QCOMPARE(static_cast<int>(b->notes().size()), 2);  // linked first, so the mirror filled the peer

		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(a);
		QVERIFY2(view != nullptr, "the song editor built no view for the linked clip");
		QCOMPARE(keysOf(m_track), QStringLiteral("60,64"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("60,64"));

		// Only the clip on m_track is selected; the peer is on a track the selection never names.
		const int undoBefore = Engine::projectJournal()->undoDepth();
		MidiClipView::transposeClips(QVector<ClipView*>{view}, 2);
		QCoreApplication::processEvents();
		QCOMPARE(keysOf(m_track), QStringLiteral("62,66"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("62,66"));

		// ONE Ctrl+Z returns the whole group: the unselected peer's prior state is in the same
		// step as the selected clip's, so the group is never left with one end transposed.
		Engine::projectJournal()->undo();
		QCOMPARE(keysOf(m_track), QStringLiteral("60,64"));   // the selected clip is back
		QCOMPARE(keysOf(peerTrack), QStringLiteral("60,64"));  // and so is the peer
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoBefore);  // one edit, one step

		Engine::projectJournal()->redo();
		QCOMPARE(keysOf(m_track), QStringLiteral("62,66"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("62,66"));
	}

	//! A zero interval (the dialog's cancel, or 0 typed) records no step and changes no key: the
	//! early return happens before any checkpoint is taken.
	void transposingByZeroRecordsNothing()
	{
		MidiClip* a = midiClipAt(m_track, 0, Bar);
		a->addNote(Note(TimePos(24), TimePos(0), 60), false);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(a);
		QVERIFY(view != nullptr);
		const int undoBefore = Engine::projectJournal()->undoDepth();
		MidiClipView::transposeClips(QVector<ClipView*>{view}, 0);
		QCoreApplication::processEvents();
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoBefore);
		QCOMPARE(keysOf(m_track), QStringLiteral("60"));
	}

	//! An unlinked clip's transpose is still one step and still undoes: the group rule must not
	//! cost an extra step for a clip that has no peers.
	void transposingAnUnlinkedClipIsOneStep()
	{
		MidiClip* a = midiClipAt(m_track, 0, Bar);
		a->addNote(Note(TimePos(24), TimePos(0), 60), false);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* view = viewOf(a);
		QVERIFY(view != nullptr);
		const int undoBefore = Engine::projectJournal()->undoDepth();
		MidiClipView::transposeClips(QVector<ClipView*>{view}, 3);
		QCoreApplication::processEvents();
		QCOMPARE(keysOf(m_track), QStringLiteral("63"));
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoBefore + 1);
		Engine::projectJournal()->undo();
		QCOMPARE(keysOf(m_track), QStringLiteral("60"));
	}

	//! Selecting BOTH linked peers and transposing them through the arranger's context-menu
	//! Transpose must move the group ONCE per link group, not once per selected view:
	//! transposeClips transposes the first peer, notesChanged() mirrors +1 onto the second,
	//! then the loop would transpose the second again and mirror +2 back. Dedup to one
	//! representative per linkId>0 group before the apply loop (cluster new-p16-113).
	void transposingBothSelectedLinkedPeersTransposesOncePerGroup()
	{
		auto* peerTrack = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
		QVERIFY(peerTrack != nullptr && peerTrack != m_track);
		MidiClip* a = midiClipAt(m_track, 0, Bar);
		MidiClip* b = midiClipAt(peerTrack, 0, Bar);
		const int group = ClipLinks::allocateGroupId();
		a->setLinkId(group);
		b->setLinkId(group);
		a->addNote(Note(TimePos(24), TimePos(0), 60), false);
		QCOMPARE(static_cast<int>(b->notes().size()), 1);  // linked first, so the mirror filled the peer

		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* viewA = viewOf(a);
		MidiClipView* viewB = viewOf(b);
		QVERIFY(viewA != nullptr && viewB != nullptr);
		QCOMPARE(keysOf(m_track), QStringLiteral("60"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("60"));

		// The person's path: select BOTH peers in the arranger, right-click the first one,
		// choose Transpose from its context menu and type one semitone into the dialog
		// (transposeSelection -> getClickedClips -> transposeClips).
		m_editor->selectAllClips(false);
		viewA->setSelected(true);
		viewB->setSelected(true);
		QCoreApplication::processEvents();
		QVERIFY2(viewA->isSelected() && viewB->isSelected(), "both linked peers must be selected");
		QCOMPARE(viewA->getClickedClips().size(), 2);

		const int undoBefore = Engine::projectJournal()->undoDepth();
		const std::shared_ptr<MenuTranspose> gesture = transposeFromTheContextMenu(viewA, 1);
		QVERIFY2(gesture->menuOpened, "the right-click opened no context menu");
		QVERIFY2(gesture->itemFound, "the clip's context menu has no Transpose item");
		QVERIFY2(gesture->dialogAnswered, "the Transpose dialog was not answered");
		QCoreApplication::processEvents();
		QCOMPARE(keysOf(m_track), QStringLiteral("61"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("61"));

		// The GUI proof (cluster new-p16-113): reveal the note editor on the first peer the
		// way double-clicking the clip does (revealPanel + setClip) and capture it with the
		// product's window.screenshot: the note must sit on C#5 (key 61), not D5 (62).
		QVERIFY(getGUI()->noteEditor() != nullptr);
		getGUI()->mainWindow()->revealPanel(QStringLiteral("detail"));
		getGUI()->noteEditor()->setClip(a);
		getGUI()->noteEditor()->update();
		QCoreApplication::processEvents();
		QString shot;
		QVERIFY2(captureShot(QStringLiteral("both-selected-linked-transposed"), &shot),
			"window.screenshot of the transposed note editor failed");

		Engine::projectJournal()->undo();
		QCOMPARE(keysOf(m_track), QStringLiteral("60"));
		QCOMPARE(keysOf(peerTrack), QStringLiteral("60"));
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoBefore);
	}

	//! Two selected clips on two tracks are one step, not one per track: one gesture, one Ctrl+Z
	//! (docs/LINKED-CLIPS.md §6.4), which is the same merge the group case needs.
	void transposingTwoSelectedClipsIsOneStep()
	{
		auto* second = Track::create(Track::Type::Instrument, Engine::getSong());
		QCoreApplication::processEvents();
		QVERIFY(second != nullptr && second != m_track);
		MidiClip* a = midiClipAt(m_track, 0, Bar);
		MidiClip* b = midiClipAt(second, 0, Bar);
		a->addNote(Note(TimePos(24), TimePos(0), 60), false);
		b->addNote(Note(TimePos(24), TimePos(0), 67), false);
		m_editor->realignTracks();
		QCoreApplication::processEvents();
		MidiClipView* viewA = viewOf(a);
		MidiClipView* viewB = viewOf(b);
		QVERIFY(viewA != nullptr && viewB != nullptr);

		const int undoBefore = Engine::projectJournal()->undoDepth();
		MidiClipView::transposeClips(QVector<ClipView*>{viewA, viewB}, 1);
		QCoreApplication::processEvents();
		QCOMPARE(keysOf(m_track), QStringLiteral("61"));
		QCOMPARE(keysOf(second), QStringLiteral("68"));

		Engine::projectJournal()->undo();
		QCOMPARE(keysOf(m_track), QStringLiteral("60"));
		QCOMPARE(keysOf(second), QStringLiteral("67"));
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoBefore);
	}

private:
	QTemporaryDir m_home;
	SongEditor* m_editor = nullptr;
	Track* m_track = nullptr;
};

QTEST_MAIN(MidiClipLinkedTransposeTest)
#include "MidiClipLinkedTransposeTest.moc"
