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

#include <QCoreApplication>
#include <QStringList>

#include "Clip.h"
#include "ClipLinks.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "MidiClipView.h"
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
