/*
 * InstrumentLayersBaseNoteOffTest.cpp - cluster new-p18-38: direct (no clip
 * handle) base-instrument note-offs pair with their note-ons in order.
 *
 * Split out of InstrumentLayersCommandsTest.cpp, which is at the file-length
 * ratchet (the ArrangingSpacerReferenceTest / BrowserPreviewWindowTest
 * pattern). The cases here need no loadable instrument device: a layer-0 zone
 * gates the base instrument on a fresh track, and a counting probe instrument
 * stands in for the track's own.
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
 */

#include <QtTest>

#include "Engine.h"
#include "InstrumentNoteOffProbe.h"
#include "NotePlayHandle.h"
#include "RackTestSupport.h"
#include "Song.h"

using namespace racktest;

namespace
{

const Plugin::Descriptor s_directBaseProbeDescriptor{
	"directbaseprobe", "Direct base probe", "Test probe", "Zene Studio test suite", 0x0100, Plugin::Type::Instrument, nullptr, nullptr, nullptr};

//! Installs a note-off counting instrument on a fresh track whose own instrument was never loaded,
//! restoring the original at destruction (the InstrumentRoutingTest probe pattern).
class DirectBaseProbeInstall
{
public:
	explicit DirectBaseProbeInstall(InstrumentTrack* track) :
		m_track(track), m_original(track->m_instrument), m_recorder(new NoteOffRecordingInstrument(track, &s_directBaseProbeDescriptor))
	{
		m_track->m_instrument = m_recorder;
	}
	~DirectBaseProbeInstall()
	{
		m_track->m_instrument = m_original;
		delete m_recorder;
	}
	int noteOffCount() const { return m_recorder->noteOffCount(); }

private:
	InstrumentTrack* m_track;
	Instrument* m_original;
	NoteOffRecordingInstrument* m_recorder;
};

//! Adds a layer-0 zone taking @a key at note volumes up to 120 (MIDI velocity 64 accepted, 127
//! skipped); a layer-0 zone gates the base instrument whether or not a layer exists
//! (InstrumentLayerZonePublishTest::layerZeroZoneGatesTheInstrumentWithoutAnyLayer).
bool setupDirectBaseZone(InstrumentTrack* track, int key, int& zoneIndex)
{
	if (track == nullptr) { return false; }
	RackZone zone;
	zone.lowKey = key;
	zone.highKey = key;
	zone.highVelocity = 120;
	zoneIndex = track->layers().zones().addZone(zone);
	return zoneIndex >= 0;
}

bool teardownDirectBaseZone(InstrumentTrack* track, int zoneIndex)
{
	return track != nullptr && track->layers().zones().removeZone(zoneIndex);
}

//! Drives one skipped (channel 0, velocity 127) then one accepted (channel 1, velocity 64) direct
//! note-on for @a key through processOutEvent, then note-offs with @a firstChannel's off first.
//! Records the base instrument's note-off deliveries after the first and after the second off.
void driveDirectBasePair(InstrumentTrack* track, DirectBaseProbeInstall& probe, int key, int firstChannel,
	int& afterFirstOff, int& afterSecondOff)
{
	const int before = probe.noteOffCount();
	track->processOutEvent(MidiEvent(MidiNoteOn, 0, static_cast<int16_t>(key), 127));
	track->processOutEvent(MidiEvent(MidiNoteOn, 1, static_cast<int16_t>(key), 64));
	const int secondChannel = firstChannel == 0 ? 1 : 0;
	track->processOutEvent(MidiEvent(MidiNoteOff, static_cast<int8_t>(firstChannel), static_cast<int16_t>(key), 0));
	afterFirstOff = probe.noteOffCount() - before;
	track->processOutEvent(MidiEvent(MidiNoteOff, static_cast<int8_t>(secondChannel), static_cast<int16_t>(key), 0));
	afterSecondOff = probe.noteOffCount() - before;
}

} // namespace

class InstrumentLayersBaseNoteOffTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
		NotePlayHandleManager::init();
	}

	void cleanupTestCase() { teardownRackFixture(); }

	//! cluster new-p18-38: a skipped note-on sent before an accepted same-key note-on (different
	//! channels) has its note-off first - that off must be swallowed, not release the accepted note.
	void directSkippedFirstBaseOffIsSwallowedBeforeAcceptedOff()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		int zoneIndex = -1;
		int afterFirstOff = -1, afterSecondOff = -1;
		{
			DirectBaseProbeInstall baseDelivery(track);
			const bool setup = setupDirectBaseZone(track, 116, zoneIndex);
			if (setup) { driveDirectBasePair(track, baseDelivery, 116, 0, afterFirstOff, afterSecondOff); }
			const bool teardown = setup ? teardownDirectBaseZone(track, zoneIndex) : false;
			QVERIFY(setup);
			QVERIFY(teardown);
		}
		QCOMPARE(afterFirstOff, 0);  // the skipped note's off must not reach the base instrument
		QCOMPARE(afterSecondOff, 1);  // the accepted note's off must reach it
	}

	//! cluster new-p18-38: same pair, but the accepted note's channel off arrives first - the channel,
	//! not just the on-order, decides which pending outcome an off consumes.
	void directAcceptedChannelBaseOffReleasesAcceptedNoteFirst()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		int zoneIndex = -1;
		int afterFirstOff = -1, afterSecondOff = -1;
		{
			DirectBaseProbeInstall baseDelivery(track);
			const bool setup = setupDirectBaseZone(track, 116, zoneIndex);
			if (setup) { driveDirectBasePair(track, baseDelivery, 116, 1, afterFirstOff, afterSecondOff); }
			const bool teardown = setup ? teardownDirectBaseZone(track, zoneIndex) : false;
			QVERIFY(setup);
			QVERIFY(teardown);
		}
		QCOMPARE(afterFirstOff, 1);  // channel 1's accepted off releases the base note at once
		QCOMPARE(afterSecondOff, 1);  // channel 0's skipped off adds nothing
	}

	//! cluster new-p18-38: beyond the per-key pending cap, alternating skipped/accepted direct
	//! note-ons still pair their note-offs in on-order; an unmatched off is forwarded as before.
	void directBaseOffsKeepOrderBeyondPendingCap()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(track != nullptr);
		int zoneIndex = -1;
		const bool setup = setupDirectBaseZone(track, 115, zoneIndex);
		bool unmatchedForwarded = false;
		bool orderKept = false;
		if (setup)
		{
			auto& layers = track->layers();
			unmatchedForwarded = layers.baseTakesNoteOff(115);
			for (int i = 0; i < 130; ++i) { layers.baseTakesNoteOn(115, i % 2 == 0 ? 127 : 64); }
			orderKept = true;
			for (int i = 0; i < 130; ++i) { orderKept &= layers.baseTakesNoteOff(115) == (i % 2 == 1); }
		}
		const bool teardown = setup ? teardownDirectBaseZone(track, zoneIndex) : false;
		QVERIFY(setup);
		QVERIFY(unmatchedForwarded);
		QVERIFY(orderKept);
		QVERIFY(teardown);
	}

};

QTEST_GUILESS_MAIN(InstrumentLayersBaseNoteOffTest)
#include "InstrumentLayersBaseNoteOffTest.moc"
