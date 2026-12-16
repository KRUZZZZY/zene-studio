/*
 * InstrumentLayerLiveKeyRangeTest.cpp - a live note reaches the track's layer rack only where the
 *                                      track itself plays it (cluster new-p10-183)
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

/*! InstrumentLayers::forwardInEvent passed a live note-on to every layer its zones claimed, and
 *  InstrumentTrack::processInEvent's own First/Last note gate (`firstKey()`/`lastKey()`) ran only
 *  afterwards and only against the track's own instrument. A layer is an InstrumentTrack in a private
 *  container and is never given those bounds, so with the track set to keys 60..72 a whole-keyboard
 *  layer still sounded key 40 - a note the track itself refuses.
 *
 *  Everything here is measured where the layer hears it: the track's live note handles
 *  (InstrumentTrack::playingNote), which is the same MIDI input path the instrument window's keyboard
 *  and a MIDI device feed. The layer is loaded from a track element rather than a plug-in module, so the
 *  case needs no plug-in on the build box.
 *
 *  Its own target because InstrumentLayersCommandsTest.cpp is at the file-length ratchet and
 *  InstrumentLayerZonePublishTest.cpp is about zone publication and the MIDI-part limit.
 */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "InstrumentLayers.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "NotePlayHandle.h"
#include "RackZones.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

MidiEvent noteOn(int key, int velocity)
{
	MidiEvent event(MidiNoteOn, 0, static_cast<int16_t>(key), static_cast<int16_t>(velocity));
	event.setSource(MidiEvent::Source::External);
	return event;
}

MidiEvent noteOff(int key)
{
	MidiEvent event(MidiNoteOff, 0, static_cast<int16_t>(key), 0);
	event.setSource(MidiEvent::Source::External);
	return event;
}

//! A fresh project with one instrument track and one layer its own whole-keyboard zone claims every key
//! for; nullptr when the rack did not come up. The layer carries no instrument: the note path is the
//! track's, and a plug-in module would only add the box's plug-in scan to the case.
InstrumentTrack* trackWithWholeKeyboardLayer()
{
	Song* song = Engine::getSong();
	song->clearProject();
	auto* owner = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, song));
	if (owner == nullptr) { return nullptr; }
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	QDomElement layers = doc.createElement(QStringLiteral("layers"));
	QDomElement layerEntry = doc.createElement(QStringLiteral("layer"));
	QDomElement layerTrackState = doc.createElement(QStringLiteral("track"));
	layerTrackState.setAttribute(QStringLiteral("type"), static_cast<int>(Track::Type::Instrument));
	layerTrackState.appendChild(doc.createElement(QStringLiteral("instrumenttrack")));
	layerEntry.appendChild(layerTrackState);
	layers.appendChild(layerEntry);
	root.appendChild(layers);
	owner->layers().loadSettings(root);
	RackZone wholeKeyboard;
	wholeKeyboard.chain = 1;
	if (!owner->layers().active() || owner->layers().layer(1) == nullptr
		|| owner->layers().zones().addZone(wholeKeyboard) < 0)
	{
		return nullptr;
	}
	return owner;
}

//! The track's First/Last note, written the way the instrument window's spin boxes write them.
bool setRange(InstrumentTrack* track, int first, int last)
{
	track->firstKeyModel()->setValue(first);
	track->lastKeyModel()->setValue(last);
	return track->firstKey() == first && track->lastKey() == last;
}

//! Whether a live note of @a key is sounding on the track's own instrument.
bool ownerSounding(InstrumentTrack* owner, int key) { return owner->playingNote(key) != nullptr; }

//! Whether a live note of @a key is sounding on the track's layer.
bool layerSounding(InstrumentTrack* owner, int key)
{
	InstrumentTrack* layer = owner->layers().layer(1);
	return layer != nullptr && layer->playingNote(key) != nullptr;
}

void play(InstrumentTrack* track, const MidiEvent& event) { track->processInEvent(event, TimePos(0), 0); }

} // namespace

class InstrumentLayerLiveKeyRangeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
	}

	void cleanupTestCase()
	{
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! The reported case: the track plays keys 60..72, so a note below or above is not the track's - and the
	//! whole-keyboard layer must not sound it either.
	void aLiveNoteOutsideTheTrackRangeReachesNoLayer()
	{
		InstrumentTrack* owner = trackWithWholeKeyboardLayer();
		QVERIFY(owner != nullptr);
		QVERIFY2(setRange(owner, 60, 72), "the track's First/Last note is 60..72");
		play(owner, noteOn(40, 100));
		QVERIFY2(!ownerSounding(owner, 40), "the track's own instrument refuses key 40");
		QVERIFY2(!layerSounding(owner, 40), "the layer sounded a key below the track's range");
		play(owner, noteOn(80, 100));
		QVERIFY2(!ownerSounding(owner, 80), "the track's own instrument refuses key 80");
		QVERIFY2(!layerSounding(owner, 80), "the layer sounded a key above the track's range");
	}

	//! The normal path this fix must leave alone: inside the range, the layer plays the note and its release
	//! ends it with the track's own.
	void aLiveNoteInsideTheTrackRangeStillReachesTheLayer()
	{
		InstrumentTrack* owner = trackWithWholeKeyboardLayer();
		QVERIFY(owner != nullptr);
		QVERIFY2(setRange(owner, 60, 72), "the track's First/Last note is 60..72");
		play(owner, noteOn(60, 100));
		QVERIFY2(ownerSounding(owner, 60), "the track plays key 60");
		QVERIFY2(layerSounding(owner, 60), "the layer plays a key inside the track's range");
		play(owner, noteOn(72, 100));
		QVERIFY2(layerSounding(owner, 72), "the last key of the range reaches the layer too");
		play(owner, noteOff(60));
		QVERIFY2(!layerSounding(owner, 60), "the layer released the key the track released");
		play(owner, noteOff(72));
		QVERIFY2(!layerSounding(owner, 72), "the layer released the last key of the range");
	}

	//! A note that started while the track played it keeps its release after the range narrows - both
	//! spellings of a release (a note-off, and a note-on of velocity 0).
	void aNoteStartedBeforeTheRangeNarrowedStillGetsItsRelease()
	{
		InstrumentTrack* owner = trackWithWholeKeyboardLayer();
		QVERIFY(owner != nullptr);
		QVERIFY2(setRange(owner, 0, 127), "the track starts with the whole keyboard");
		play(owner, noteOn(40, 100));
		play(owner, noteOn(41, 100));
		QVERIFY2(layerSounding(owner, 40) && layerSounding(owner, 41), "both live notes started on the layer");
		QVERIFY2(setRange(owner, 60, 72), "the range narrowed while both keys are held");
		play(owner, noteOff(40));
		QVERIFY2(!layerSounding(owner, 40), "the release of a held note still reached the layer");
		play(owner, noteOn(41, 0));
		QVERIFY2(!layerSounding(owner, 41), "a note-on of velocity 0 still released the layer's held note");
	}

	//! The range is read at each note-on: a refused key starts nothing, a key inside the range still plays and
	//! releases, and a release of the refused key leaves a note that is sounding alone.
	void aRefusedKeyPlaysAndReleasesOnceTheTrackPlaysIt()
	{
		InstrumentTrack* owner = trackWithWholeKeyboardLayer();
		QVERIFY(owner != nullptr);
		QVERIFY2(setRange(owner, 60, 72), "the track's First/Last note is 60..72");
		play(owner, noteOn(40, 100));
		play(owner, noteOff(40));
		QVERIFY2(!layerSounding(owner, 40), "the refused key did not start on the layer");
		play(owner, noteOn(72, 100));
		QVERIFY2(layerSounding(owner, 72), "a key inside the range still starts on the layer");
		play(owner, noteOff(40));
		QVERIFY2(layerSounding(owner, 72), "a stray release of the refused key left the sounding note alone");
		play(owner, noteOff(72));
		QVERIFY2(!layerSounding(owner, 72), "the sounding note's own release ended it");
		QVERIFY2(setRange(owner, 0, 127), "the range widened back to the whole keyboard");
		play(owner, noteOn(40, 100));
		QVERIFY2(layerSounding(owner, 40), "key 40 reaches the layer once the track plays it");
		play(owner, noteOff(40));
		QVERIFY2(!layerSounding(owner, 40), "and its release ends it");
	}

	//! The per-key route FIFO pairs every note-off with the oldest note-on of its key, "even an empty route"
	//! (InstrumentLayers::liveLayersFor). A refused note-on therefore still records an empty route: its own
	//! release takes that route and stops nothing, and a note accepted later at the same key keeps sounding
	//! until its own release. Dropping the refused note's route instead made its release take the accepted
	//! note's route and stop the layer note early (round-1 review of cluster new-p10-183).
	void aRefusedNoteKeepsItsReleaseOffALaterAcceptedNote()
	{
		InstrumentTrack* owner = trackWithWholeKeyboardLayer();
		QVERIFY(owner != nullptr);
		QVERIFY2(setRange(owner, 60, 72), "the track starts at keys 60..72");
		play(owner, noteOn(40, 100));
		QVERIFY2(!layerSounding(owner, 40), "the refused key did not start on the layer");
		QVERIFY2(setRange(owner, 0, 127), "the range widened while the refused key's note is still down");
		play(owner, noteOn(40, 100));
		QVERIFY2(layerSounding(owner, 40), "the same key plays once the track plays it");
		play(owner, noteOff(40));  // the refused note's own release: it must take the empty route
		QVERIFY2(layerSounding(owner, 40), "the refused note's release stopped the accepted layer note");
		play(owner, noteOff(40));  // the accepted note's own release
		QVERIFY2(!layerSounding(owner, 40), "the accepted note's own release did not end it");
	}
};

QTEST_GUILESS_MAIN(InstrumentLayerLiveKeyRangeTest)
#include "InstrumentLayerLiveKeyRangeTest.moc"
