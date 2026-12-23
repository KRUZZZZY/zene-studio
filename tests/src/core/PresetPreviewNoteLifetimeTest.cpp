/*
 * PresetPreviewNoteLifetimeTest.cpp - cluster new-p9-367: a preset preview never keeps a note the
 *                                       engine has released
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio, derived from LMMS - https://lmms.io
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

#include <QtTest>

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <memory>

#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "DataFile.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PlayHandle.h"
#include "PresetPreviewPlayHandle.h"
#include "Song.h"

using namespace lmms;

namespace
{

/*! A track-preset document with one instrument track and no instrument. The preview only needs a
 *  track to own its note, so no module is loaded and this regression needs no plugin directory. */
const char* const presetXml = R"xml(<?xml version="1.0"?>
<!DOCTYPE multimedia-project>
<multimediaproject version="1.0" creator="Zene Studio" creatorversion="1.0" type="instrumenttracksettings">
  <head/>
  <instrumenttracksettings>
    <instrumenttrack name="preview-fixture" vol="25" pan="0" mixch="0" tab="0">
      <midiport inputchannel="0" outputchannel="1" send="0" receive="0"/>
    </instrumenttrack>
  </instrumenttracksettings>
</multimediaproject>)xml";

//! The preview track's note as the engine holds it, or nullptr when the engine holds none.
NotePlayHandle* previewNoteInEngine()
{
	for (PlayHandle* const handle : Engine::audioEngine()->playHandles())
	{
		if (handle->type() == PlayHandle::Type::NotePlayHandle) { return static_cast<NotePlayHandle*>(handle); }
	}
	return nullptr;
}

std::unique_ptr<PresetPreviewPlayHandle> startPreview(DataFile* preset)
{
	return std::make_unique<PresetPreviewPlayHandle>(QStringLiteral("preview-fixture.xpf"), false, preset);
}

//! What a preview reports, read from the outside: does the container still name @a note, and does
//! the handle call itself finished. Recorded before/after each step of the lifetime sequence.
QString previewState(InstrumentTrack* track, const NotePlayHandle* note, PresetPreviewPlayHandle* preview)
{
	const bool names = PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == note;
	return QStringLiteral("container=") + (names ? QStringLiteral("names-the-note") : QStringLiteral("empty"))
		+ QStringLiteral(", finished=") + (preview->isFinished() ? QStringLiteral("true") : QStringLiteral("false"));
}

} // namespace

/*! Cluster new-p9-367: PresetPreviewPlayHandle keeps a raw NotePlayHandle it does not own. The note
 *  belongs to the audio engine, and NotePlayHandleManager::release() destroys it (it calls the
 *  destructor explicitly) and puts the storage back in the pool the next note is built in. Nothing
 *  dropped the preview container's reference when the engine disposed of the note, so
 *  PresetPreviewPlayHandle::isFinished() (once per period, on the render thread) and the handle's
 *  destructor could read - and noteOff() - a slot that already belonged to someone else. These
 *  cases drive that state through the engine's own disposal path and through a second preview.
 */
class PresetPreviewNoteLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! The normal path: a playing preview is named by the container, unfinished and unreleased.
	void livePreviewNamesItsNote()
	{
		DataFile preset{QByteArray(presetXml)};
		std::unique_ptr<PresetPreviewPlayHandle> preview = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const note = previewNoteInEngine();
		QVERIFY2(note != nullptr, "the preview installed its note in the engine");
		InstrumentTrack* const track = note->instrumentTrack();
		QVERIFY2(PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == note,
			"the container hands back the note the preview plays");
		QVERIFY2(!preview->isFinished(), "a preview whose note still plays is not finished");
		QVERIFY2(!note->isReleased(), "the preview note is held until the preview ends");
	}

	/*! The failure path: the engine disposes of the note (a stop, a track clear, a refused
	 *  addPlayHandle) while the preview handle is still alive. The container must stop naming that
	 *  note, so isFinished() reads no released slot and reports the preview as over. */
	void engineReleaseDropsThePreviewReference()
	{
		DataFile preset{QByteArray(presetXml)};
		std::unique_ptr<PresetPreviewPlayHandle> preview = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const note = previewNoteInEngine();
		QVERIFY2(note != nullptr, "the preview installed its note in the engine");
		InstrumentTrack* const track = note->instrumentTrack();

		Engine::audioEngine()->removePlayHandlesOfTypes(track, PlayHandle::Type::NotePlayHandle);
		QVERIFY2(previewNoteInEngine() == nullptr, "the engine released the note");

		QVERIFY2(PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == nullptr,
			"the preview container still names a note the engine has released");
		QVERIFY2(preview->isFinished(), "a preview whose note is gone is finished");
	}

	/*! The states of the note's life, in the order the engine drives them, recorded from what the
	 *  preview itself reports at each point: playing -> the engine released the note -> the pool
	 *  rebuilt a note in that storage. The last state is the one the address alone cannot tell from
	 *  the first, and the generation identity is what keeps them apart. */
	void previewLifetimeStateSequence()
	{
		DataFile preset{QByteArray(presetXml)};
		std::unique_ptr<PresetPreviewPlayHandle> preview = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const note = previewNoteInEngine();
		QVERIFY2(note != nullptr, "the preview installed its note in the engine");
		InstrumentTrack* const track = note->instrumentTrack();

		QStringList states;
		states << previewState(track, note, preview.get());

		Engine::audioEngine()->removePlayHandlesOfTypes(track, PlayHandle::Type::NotePlayHandle);
		QVERIFY2(previewNoteInEngine() == nullptr, "the engine released the note");
		states << previewState(track, note, preview.get());

		// The pool rebuilds the next note in the released storage; the stale handle must still
		// report the same thing, not that note's state.
		NotePlayHandle* const recycled = NotePlayHandleManager::acquire(track, 0, 4096, Note(0, 0, DefaultKey, 100));
		QVERIFY2(recycled == note, "the released storage is what the pool hands out next");
		states << previewState(track, note, preview.get());
		NotePlayHandleManager::release(recycled);

		const QStringList expected{QStringLiteral("container=names-the-note, finished=false"),
			QStringLiteral("container=empty, finished=true"),
			QStringLiteral("container=empty, finished=true")};
		QCOMPARE(states, expected);
	}

	/*! Exhaustion/recycling path: the released note's storage goes back to NotePlayHandleManager's
	 *  pool and the very next note is built in it. Destroying the stale preview handle afterwards
	 *  must not noteOff() that note - before the fix the container still held the released pointer,
	 *  so the destructor's compare-and-swap succeeded and released whoever's note was there now. */
	void destroyingAStalePreviewSparesThePool()
	{
		DataFile preset{QByteArray(presetXml)};
		std::unique_ptr<PresetPreviewPlayHandle> preview = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const released = previewNoteInEngine();
		QVERIFY2(released != nullptr, "the preview installed its note in the engine");
		InstrumentTrack* const track = released->instrumentTrack();

		Engine::audioEngine()->removePlayHandlesOfTypes(track, PlayHandle::Type::NotePlayHandle);
		QVERIFY2(previewNoteInEngine() == nullptr, "the engine released the note");

		// The manager's free list is last-in-first-out: this acquire hands back that same storage.
		NotePlayHandle* const recycled = NotePlayHandleManager::acquire(track, 0, 4096, Note(0, 0, DefaultKey, 100));
		QVERIFY2(recycled == released, "the released storage is what the pool hands out next");
		QVERIFY2(!recycled->isReleased(), "a note built in a pooled slot starts unreleased");

		preview.reset();
		QVERIFY2(!recycled->isReleased(), "destroying the preview released a pooled note that was not its own");
		NotePlayHandleManager::release(recycled);
	}

	/*! Reconfiguration path: a second preview replaces the first. The obsolete handle's destructor
	 *  must leave the note the new preview plays alone, and the new preview stays unfinished. */
	void replacingAPreviewSparesTheNewNote()
	{
		DataFile preset{QByteArray(presetXml)};
		std::unique_ptr<PresetPreviewPlayHandle> first = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const firstNote = previewNoteInEngine();
		QVERIFY2(firstNote != nullptr, "the first preview installed its note");
		InstrumentTrack* const track = firstNote->instrumentTrack();

		std::unique_ptr<PresetPreviewPlayHandle> second = startPreview(&preset);
		Engine::audioEngine()->renderNextPeriod();

		NotePlayHandle* const secondNote = previewNoteInEngine();
		QVERIFY2(secondNote != nullptr, "the second preview installed its note");
		QVERIFY2(PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == secondNote,
			"the container names the note of the preview that is playing");
		QVERIFY2(!second->isFinished(), "the new preview is not finished");

		first.reset();
		QVERIFY2(!secondNote->isReleased(), "the obsolete preview released the note the new preview plays");
		QVERIFY2(PresetPreviewPlayHandle::previewNoteOfInstrumentTrack(track) == secondNote,
			"the obsolete preview left the new preview's note in the container");
	}
};

QTEST_GUILESS_MAIN(PresetPreviewNoteLifetimeTest)
#include "PresetPreviewNoteLifetimeTest.moc"
