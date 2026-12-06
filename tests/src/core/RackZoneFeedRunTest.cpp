/*
 * RackZoneFeedRunTest.cpp - RackZoneFeed::run routes the notes a rack's zones claim to their chains
 *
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

/*! RackZoneRoutingTest covers the claim rules and the rack's own zone inputs. This drives the feed over real
 *  note play handles, the way AudioBusHandle::doProcessing does: what a handle looks like to the zones (noteOf),
 *  that the notes a zone claims are summed into ONE block per chain and delivered to that chain only, that a
 *  claimed note's own buffer is released so the handle's common pass skips it, that a note no zone claims keeps
 *  its buffer, and that a zone with a loaded sample plays the sample for a sounding note instead. */

#include <QtTest>

#include <algorithm>
#include <vector>

#include <QDomDocument>
#include <QDomElement>

#include "BufferManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiEvent.h"
#include "NotePlayHandle.h"
#include "Rack.h"
#include "RackTestSupport.h"
#include "RackZoneFeed.h"
#include "RackZoneInputs.h"
#include "RackZones.h"
#include "SampleBuffer.h"
#include "Song.h"
#include "Track.h"

using namespace racktest;

namespace
{

//! The note play handle the track started for @a key (a note-on through the track's own input path).
NotePlayHandle* startNote(InstrumentTrack* track, int key)
{
	track->processInEvent(MidiEvent(MidiNoteOn, 0, key, 100));
	return track->playingNote(key);
}

//! Fills the handle's own buffer with @a value on both channels; false when the handle has none.
bool fillOwnBuffer(PlayHandle* handle, float value)
{
	const std::span<SampleFrame> own = handle->buffer();
	for (SampleFrame& frame : own) { frame = SampleFrame{value, value}; }
	return own.size() == static_cast<std::size_t>(Engine::audioEngine()->framesPerPeriod());
}

//! One period rendered the way the engine does (its buffer is then in use, and the note has played), so the zones
//! see it as sounding.
void playOnePeriod(NotePlayHandle* handle) { handle->doProcessing(); }

RackZone zoneOver(int lowKey, int highKey, int chain)
{
	RackZone zone;
	zone.lowKey = lowKey;
	zone.highKey = highKey;
	zone.chain = chain;
	return zone;
}

//! The key the new-p8-190 slots start their held notes on; note i plays kHeldFirstKey + i.
constexpr int kHeldFirstKey = 40;
//! The key range of the slot that keeps every voice sounding - its own range, so no earlier test's held
//! note of the same key can answer a new note-on.
constexpr int kSoundingFirstKey = 80;
//! The key the handle-reuse slot constructs its note on.
constexpr int kReuseKey = 120;
//! The key of the held note that is moved between two racks.
constexpr int kMovedKey = 126;

//! A zone sample of @a frames at the engine's output rate, every value @a value on both channels.
SampleBuffer flatZoneSample(f_cnt_t frames, float value)
{
	return SampleBuffer(std::vector<SampleFrame>(static_cast<std::size_t>(frames), SampleFrame{value, value}),
		Engine::audioEngine()->outputSampleRate());
}

} // namespace

class RackZoneFeedRunTest : public QObject
{
	Q_OBJECT

	InstrumentTrack* m_track = nullptr;

private slots:
	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
		BufferManager::init(Engine::audioEngine()->framesPerPeriod());
		NotePlayHandleManager::init();
		m_track = qobject_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(m_track != nullptr);
	}

	void cleanupTestCase() { teardownRackFixture(); }

	void init()
	{
		while (rackUnderTest().zones().zoneCount() > 0) { rackUnderTest().zones().removeZone(0); }
	}

	void aHandleIsSeenAsItsKeyVelocityPitchAndState()
	{
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		// Not a note play handle: an empty note the zones ignore.
		QVERIFY(RackZoneFeed::noteOf(nullptr, fpp).id == nullptr);

		NotePlayHandle* nph = startNote(m_track, 69);
		QVERIFY(nph != nullptr);
		RackZoneNote note = RackZoneFeed::noteOf(nph, fpp);
		QVERIFY(note.id == nph);
		QCOMPARE(note.key, 69);
		QCOMPARE(note.velocity, static_cast<int>(nph->getVolume()));
		QVERIFY(!note.released);
		QVERIFY2(!note.sounding, "a note that has not played a period yet sounds nothing");
		QCOMPARE(note.framesPlayed, f_cnt_t{0});
		// A4 is the base frequency: pitch ratio 1.
		QVERIFY(std::abs(note.pitch - 1.0) < 1e-3);
		QCOMPARE(note.gain, static_cast<float>(nph->getVolume()) / static_cast<float>(DefaultVolume));

		playOnePeriod(nph);
		note = RackZoneFeed::noteOf(nph, fpp);
		QVERIFY(note.framesPlayed > 0);
		QVERIFY(note.sounding);

		nph->noteOff(0);
		QVERIFY(RackZoneFeed::noteOf(nph, fpp).released);
		nph->mute();
		QVERIFY2(!RackZoneFeed::noteOf(nph, fpp).sounding, "a muted note sounds nothing");
		m_track->silenceAllNotes();
	}

	//! Luna new-p14-236: a re-wire of the rack (here a parallel chain added, then removed) keeps a sounding zone
	//! voice: the note's next period continues its sample where it left off instead of restarting it.
	void aRewireKeepsASoundingZoneVoice()
	{
		Rack& rack = rackUnderTest();
		QVERIFY(rack.zones().addZone(zoneOver(100, RackZoneMaxKey, kDrivenChain)) >= 0);
		QVERIFY(rack.zoneInputs().active());
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		// A ramp at the output rate (step 1 at pitch 1): source frame i holds the value i, exactly.
		std::vector<SampleFrame> ramp(static_cast<std::size_t>(3 * fpp));
		for (std::size_t i = 0; i < ramp.size(); ++i) { ramp[i] = SampleFrame{static_cast<float>(i), static_cast<float>(i)}; }
		const SampleBuffer sample(std::move(ramp), Engine::audioEngine()->outputSampleRate());
		const int marker = 0;
		RackZoneNote note;
		note.id = &marker;
		note.key = 110;
		note.velocity = 100;
		note.generation = 7;
		note.framesPlayed = fpp;
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		QVERIFY(rack.zoneInputs().playVoice(note, sample, out.data()));
		QCOMPARE(out[0][0], 0.0f);
		rack.zoneInputs().endPeriod();  // its note played this period: kept

		const int added = rack.addChain();  // re-wires the graph
		const int busyAfterRewire = rack.zoneInputs().busyVoices();
		std::fill(out.begin(), out.end(), SampleFrame{});
		note.framesPlayed = 2 * fpp;
		const bool played = rack.zoneInputs().playVoice(note, sample, out.data());
		const float resumedAt = out[0][0];
		const bool removed = rack.removeChain(added);
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();  // a period without its note: freed
		rack.zones().removeZone(rack.zones().zoneCount() - 1);

		QVERIFY(removed);
		QVERIFY(played);
		QCOMPARE(busyAfterRewire, 1);
		QVERIFY2(resumedAt == static_cast<float>(fpp),
			qPrintable(QStringLiteral("after the re-wire the voice played source frame %1, expected %2 (a restart plays 0)")
				.arg(resumedAt).arg(fpp)));
	}

	void claimedNotesAreSummedPerChainDeliveredToItAndTheirBuffersReleased()
	{
		Rack& rack = rackUnderTest();
		rack.zones().addZone(zoneOver(50, 70, kDrivenChain));
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();

		NotePlayHandle* a = startNote(m_track, 60);
		NotePlayHandle* b = startNote(m_track, 64);
		NotePlayHandle* outside = startNote(m_track, 90);  // no zone claims it
		QVERIFY(a && b && outside);
		for (NotePlayHandle* handle : {a, b, outside}) { playOnePeriod(handle); }
		QVERIFY(fillOwnBuffer(a, 0.125f));
		QVERIFY(fillOwnBuffer(b, 0.25f));
		QVERIFY(fillOwnBuffer(outside, 0.5f));

		PlayHandleList handles{a, b, outside};
		std::vector<SampleFrame> scratch(static_cast<std::size_t>(fpp), SampleFrame{});
		int gains = 0;
		RackZoneFeed feed(&rack);
		QVERIFY(feed.active());
		QVERIFY(feed.run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 1);  // one chain, one block

		// The block the chain received is the two claimed notes' sum; the rack plays it once.
		auto bus = currentBus();
		rack.processAudioBuffer(bus);
		QCOMPARE(bus.trackChannelPair(0)[0][0], 0.375f);
		QCOMPARE(bus.trackChannelPair(0)[fpp - 1][1], 0.375f);

		// The claimed notes' buffers are gone (their handles' own pass skips them); the unclaimed one keeps its.
		QVERIFY(a->buffer().empty());
		QVERIFY(b->buffer().empty());
		QVERIFY(!outside->buffer().empty());
		QCOMPARE(outside->buffer()[0][0], 0.5f);
		m_track->silenceAllNotes();
	}

	void nothingClaimedLeavesEverythingToTheCommonPath()
	{
		Rack& rack = rackUnderTest();
		rack.zones().addZone(zoneOver(100, 110, kDrivenChain));
		NotePlayHandle* low = startNote(m_track, 40);
		QVERIFY(low != nullptr);
		playOnePeriod(low);
		QVERIFY(fillOwnBuffer(low, 0.5f));
		PlayHandleList handles{low};
		std::vector<SampleFrame> scratch(static_cast<std::size_t>(Engine::audioEngine()->framesPerPeriod()), SampleFrame{});
		int gains = 0;
		QVERIFY(!RackZoneFeed(&rack).run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 0);
		QVERIFY(!low->buffer().empty());

		// A feed that is not active (no rack) does nothing at all.
		QVERIFY(!RackZoneFeed(static_cast<Rack*>(nullptr)).active());
		QVERIFY(!RackZoneFeed(static_cast<Rack*>(nullptr)).run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 0);
		m_track->silenceAllNotes();
	}

	void aBufferOfTheWrongSizeIsNotAddedButStillReleased()
	{
		Rack& rack = rackUnderTest();
		rack.zones().addZone(zoneOver(50, 70, kDrivenChain));
		NotePlayHandle* a = startNote(m_track, 60);
		QVERIFY(a != nullptr);
		playOnePeriod(a);
		QVERIFY(fillOwnBuffer(a, 0.5f));
		PlayHandleList handles{a};
		// A scratch block of another length than the handle's buffer: nothing can be added from it, so the
		// chain gets no block at all (the zone claimed the note, but there was nothing to render).
		std::vector<SampleFrame> scratch(8, SampleFrame{});
		int gains = 0;
		QVERIFY(RackZoneFeed(&rack).run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 0);
		QVERIFY(a->buffer().empty());
		m_track->silenceAllNotes();
	}

	void aNoteThatIsNotSoundingAddsNoInstrumentBufferToItsChain()
	{
		Rack& rack = rackUnderTest();
		rack.zones().addZone(zoneOver(50, 70, kDrivenChain));
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();

		NotePlayHandle* sounding = startNote(m_track, 60);
		NotePlayHandle* muted = startNote(m_track, 62);
		NotePlayHandle* notYet = startNote(m_track, 64);
		QVERIFY(sounding && muted && notYet);
		playOnePeriod(sounding);
		playOnePeriod(muted);
		notYet->setOffset(fpp * 2);  // starts in a later period: it has played nothing yet
		playOnePeriod(notYet);
		QVERIFY(RackZoneFeed::noteOf(sounding, fpp).sounding);
		QVERIFY(!RackZoneFeed::noteOf(notYet, fpp).sounding);
		// Muted after its render (a stale, nonzero buffer): the zones must not hear it.
		muted->mute();
		QVERIFY(!RackZoneFeed::noteOf(muted, fpp).sounding);
		QVERIFY(fillOwnBuffer(sounding, 0.125f));
		QVERIFY(fillOwnBuffer(muted, 0.5f));
		QVERIFY(fillOwnBuffer(notYet, 0.5f));

		std::vector<SampleFrame> scratch(static_cast<std::size_t>(fpp), SampleFrame{});
		int gains = 0;
		PlayHandleList handles{sounding, muted, notYet};
		QVERIFY(RackZoneFeed(&rack).run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 1);
		auto bus = currentBus();
		rack.processAudioBuffer(bus);
		QCOMPARE(bus.trackChannelPair(0)[0][0], 0.125f);  // only the sounding note's buffer
		QCOMPARE(bus.trackChannelPair(0)[fpp - 1][1], 0.125f);
		// All three are claimed, so all three buffers are released either way.
		QVERIFY(sounding->buffer().empty() && muted->buffer().empty() && notYet->buffer().empty());
		m_track->silenceAllNotes();
	}

	void aZonesSamplePlaysForASoundingNoteInsteadOfTheInstrument()
	{
		Rack& rack = rackUnderTest();
		RackZone zone = zoneOver(50, 70, kDrivenChain);
		zone.loaded = std::make_shared<const SampleBuffer>(std::vector<SampleFrame>(4096, SampleFrame{0.25f, 0.25f}),
			Engine::audioEngine()->outputSampleRate());
		rack.zones().addZone(zone);

		NotePlayHandle* sounding = startNote(m_track, 69);
		NotePlayHandle* notYet = startNote(m_track, 65);
		QVERIFY(sounding && notYet);
		playOnePeriod(sounding);
		// notYet starts in a later period: it renders one (its buffer is in use) but has played nothing.
		notYet->setOffset(Engine::audioEngine()->framesPerPeriod() * 2);
		playOnePeriod(notYet);
		QVERIFY(RackZoneFeed::noteOf(notYet, Engine::audioEngine()->framesPerPeriod()).framesPlayed == 0);
		QVERIFY(fillOwnBuffer(sounding, 0.9f));
		QVERIFY(fillOwnBuffer(notYet, 0.9f));
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		std::vector<SampleFrame> scratch(static_cast<std::size_t>(fpp), SampleFrame{});
		int gains = 0;
		PlayHandleList handles{sounding, notYet};
		QVERIFY(RackZoneFeed(&rack).run(handles, scratch, [&] { ++gains; }));
		QCOMPARE(gains, 1);
		auto bus = currentBus();
		rack.processAudioBuffer(bus);
		// The sample at the note's gain (a velocity of 100 is a volume above the default 100), not the instrument's 0.9.
		const float expected = 0.25f * RackZoneFeed::noteOf(sounding, fpp).gain;
		QVERIFY2(std::abs(bus.trackChannelPair(0)[1][0] - expected) < 5e-3f,
			qPrintable(QStringLiteral("%1 expected %2").arg(bus.trackChannelPair(0)[1][0]).arg(expected)));
		m_track->silenceAllNotes();
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();
	}

	//! MX-112: the newest note sounds at the per-key route limit, and the stolen route's off stays paired.
	void liveSameKeyRouteCapacityStillForwardsTheNextZone()
	{
		auto& layers = m_track->layers();
		QDomDocument ownerDoc;
		QDomElement parent = ownerDoc.createElement(QStringLiteral("trackcontainer"));
		ownerDoc.appendChild(parent);
		const QDomElement state = m_track->saveState(ownerDoc, parent);
		QDomDocument layerDoc;
		layerDoc.appendChild(layerDoc.importNode(state, true));
		const QString layerXml = layerDoc.toString(-1);
		QCOMPARE(layers.insertLayer(1, layerXml), 1);
		QCOMPARE(layers.insertLayer(2, layerXml), 2);
		constexpr int key = 117;
		const MidiEvent softOn(MidiNoteOn, 0, key, 40, nullptr, MidiEvent::Source::Internal);
		const MidiEvent hardOn(MidiNoteOn, 0, key, 100, nullptr, MidiEvent::Source::Internal);
		const MidiEvent noteOff(MidiNoteOff, 0, key, 0, nullptr, MidiEvent::Source::Internal);
		RackZone softZone = zoneOver(key, key, 1);
		softZone.lowVelocity = softZone.highVelocity = softOn.volume(m_track->midiPort()->baseVelocity());
		RackZone hardZone = softZone;
		hardZone.lowVelocity = hardZone.highVelocity = hardOn.volume(m_track->midiPort()->baseVelocity());
		hardZone.chain = 2;
		QVERIFY(layers.zones().addZone(softZone) >= 0);
		QVERIFY(layers.zones().addZone(hardZone) >= 0);
		InstrumentTrack* softLayer = layers.layer(1);
		InstrumentTrack* hardLayer = layers.layer(2);
		QVERIFY(softLayer != nullptr);
		QVERIFY(hardLayer != nullptr);

		constexpr int capacity = 128;
		for (int i = 0; i < capacity; ++i) { m_track->processInEvent(softOn); }
		m_track->processInEvent(hardOn);
		const bool hardStartedAtCapacity = hardLayer->playingNote(key) != nullptr;
		for (int i = 0; i < capacity; ++i) { m_track->processInEvent(noteOff); }
		const bool hardSurvivedStolenRouteOffs = hardLayer->playingNote(key) != nullptr;
		m_track->processInEvent(noteOff);
		const bool hardReleasedOnItsOff = hardLayer->playingNote(key) == nullptr;
		m_track->processInEvent(softOn);
		const bool routeRecoveredAfterOverflow = softLayer->playingNote(key) != nullptr;
		m_track->processInEvent(noteOff);
		const bool recoveredRouteReleased = softLayer->playingNote(key) == nullptr;
		if (softLayer->playingNote(key) != nullptr) { softLayer->processInEvent(noteOff); }
		if (hardLayer->playingNote(key) != nullptr) { hardLayer->processInEvent(noteOff); }
		const bool removedHardLayer = layers.removeLayer(2);
		const bool removedSoftLayer = layers.removeLayer(1);
		QVERIFY(hardStartedAtCapacity);
		QVERIFY(hardSurvivedStolenRouteOffs);
		QVERIFY(hardReleasedOnItsOff);
		QVERIFY(routeRecoveredAfterOverflow);
		QVERIFY(recoveredRouteReleased);
		QVERIFY(removedHardLayer);
		QVERIFY(removedSoftLayer);
	}

	//! Luna new-p8-190: a zone sample that has played to its end gives its voice back. A held note whose
	//! sample ran out must not keep one of the pool's 32 voices, and must not restart that sample when it asks
	//! for a voice again. The mark belongs to the note and names the pool that played it out, so the same held
	//! note still plays another rack's sample (@see aMovedHeldNotePlaysTheNewRacksSample), and the pool keeps
	//! no table whose entries another note's finish could overwrite.
	void aSpentSampleReleasesItsVoiceForTheNextNote()
	{
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		RackZoneInputs inputs;
		inputs.prepare({0}, 1, fpp, Engine::audioEngine()->outputSampleRate());
		// One source frame: the voice reaches the end of the sample in the period it starts in.
		const SampleBuffer one = flatZoneSample(1, 0.5f);
		const SampleBuffer longSample = flatZoneSample(64 * fpp, 0.5f);
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});

		// 32 held notes whose samples all run out in their first period.
		std::vector<RackZoneNote> notes;
		for (int i = 0; i < RackZoneInputs::VoiceCount; ++i)
		{
			NotePlayHandle* handle = startNote(m_track, kHeldFirstKey + i);
			QVERIFY(handle != nullptr);
			notes.push_back(RackZoneFeed::noteOf(handle, fpp));
			QVERIFY(inputs.playVoice(notes.back(), one, out.data()));
		}
		QVERIFY2(inputs.busyVoices() == 0,
			qPrintable(QStringLiteral("every sample ran out, yet %1 of %2 voices are still reserved")
				.arg(inputs.busyVoices()).arg(RackZoneInputs::VoiceCount)));

		// The pool is really free: a 33rd one-shot is voiced and plays out in the same period, and that does
		// not bring the first note back to life - its mark names THIS pool for its own generation, so the
		// first note stays silent and takes no voice (a per-voice record table would have lost its record).
		NotePlayHandle* thirtyThird = startNote(m_track, kHeldFirstKey + RackZoneInputs::VoiceCount);
		QVERIFY(thirtyThird != nullptr);
		std::fill(out.begin(), out.end(), SampleFrame{});
		QVERIFY2(inputs.playVoice(RackZoneFeed::noteOf(thirtyThird, fpp), one, out.data()),
			"the pool serves a 33rd one-shot once the spent samples released their voices");
		QVERIFY(out.front()[0] > 0.0f);
		QCOMPARE(inputs.busyVoices(), 0);
		inputs.endPeriod();
		std::fill(out.begin(), out.end(), SampleFrame{});
		RackZoneNote firstSpent = notes.front();
		firstSpent.framesPlayed += fpp;
		QVERIFY2(!inputs.playVoice(firstSpent, one, out.data()),
			"the first note stays silent after another note took its voice and finished too");
		for (const SampleFrame& frame : out)
		{
			QCOMPARE(frame[0], 0.0f);
			QCOMPARE(frame[1], 0.0f);
		}
		QCOMPARE(inputs.busyVoices(), 0);

		// The next note is voiced, and keeps its voice: the spent samples released theirs.
		NotePlayHandle* next = startNote(m_track, kHeldFirstKey + RackZoneInputs::VoiceCount + 1);
		QVERIFY(next != nullptr);
		QVERIFY2(inputs.playVoice(RackZoneFeed::noteOf(next, fpp), longSample, out.data()),
			"a note finds a voice once the samples that ran out released theirs");
		QCOMPARE(inputs.busyVoices(), 1);

		// A note whose sample ran out stays silent even though a voice is free: it neither takes the voice
		// nor starts its sample again.
		RackZoneNote spent = notes.front();
		spent.framesPlayed += fpp;
		std::fill(out.begin(), out.end(), SampleFrame{});
		QVERIFY2(!inputs.playVoice(spent, one, out.data()), "a note whose sample ran out is not voiced again");
		for (const SampleFrame& frame : out) { QCOMPARE(frame[0], 0.0f); }
		QCOMPARE(inputs.busyVoices(), 1);
		m_track->silenceAllNotes();
	}

	//! Luna new-p8-190 (round 3): the mark of a finished sample is the NOTE's, and it names the POOL that played
	//! it out. Moving a
	//! held note to another mixer channel (InstrumentTrack::updateMixerChannel -> AudioBusHandle::
	//! setNextMixerChannel, then RackZoneFeed over the new channel's rack) makes it a new playback there: the
	//! destination rack plays its OWN sample to its end, and coming back to the first rack leaves the note
	//! silent instead of starting the sample it already finished.
	void aMovedHeldNotePlaysTheNewRacksSample()
	{
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const sample_rate_t rate = Engine::audioEngine()->outputSampleRate();
		RackZoneInputs firstRack;
		RackZoneInputs secondRack;
		firstRack.prepare({0}, 1, fpp, rate);
		secondRack.prepare({0}, 1, fpp, rate);
		// One source frame each: a voice reaches the end of its sample in the period it starts in.
		const SampleBuffer firstSample = flatZoneSample(1, 0.25f);
		const SampleBuffer secondSample = flatZoneSample(1, 0.75f);
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		NotePlayHandle* handle = startNote(m_track, kMovedKey);
		QVERIFY(handle != nullptr);
		const RackZoneNote note = RackZoneFeed::noteOf(handle, fpp);
		const float gain = note.gain;

		// In its own rack the note plays the sample out, and does not start it again there.
		QVERIFY(firstRack.playVoice(note, firstSample, out.data()));
		QCOMPARE(firstRack.busyVoices(), 0);
		QVERIFY2(!firstRack.playVoice(note, firstSample, out.data()), "the finished sample does not start again");

		// Moved to another mixer channel: that rack has played nothing for this note yet.
		std::fill(out.begin(), out.end(), SampleFrame{});
		QVERIFY2(secondRack.playVoice(note, secondSample, out.data()),
			"the destination rack plays its own sample for the held note");
		QVERIFY2(out[0][0] > 0.5f * gain,
			qPrintable(QStringLiteral("the destination rack played %1, expected its own sample (%2)")
				.arg(out[0][0]).arg(0.75f * gain)));
		QCOMPARE(secondRack.busyVoices(), 0);

		// Back in the first rack: its sample stays silent, and the second rack keeps its own record too.
		std::fill(out.begin(), out.end(), SampleFrame{});
		QVERIFY2(!firstRack.playVoice(note, firstSample, out.data()),
			"returning to the rack whose sample ran out does not start it again");
		QCOMPARE(out[0][0], 0.0f);
		QVERIFY(!secondRack.playVoice(note, secondSample, out.data()));
		QCOMPARE(out[0][0], 0.0f);

		// A later note instance on the same handle is a new playback in both racks.
		RackZoneNote later = note;
		later.generation += 1;
		std::fill(out.begin(), out.end(), SampleFrame{});
		QVERIFY(firstRack.playVoice(later, firstSample, out.data()));
		QVERIFY(out[0][0] > 0.0f);
		m_track->silenceAllNotes();
	}

	//! The pool still refuses a note when every voice is still playing a sample: the fix hands spent voices
	//! back, it does not steal a sound.
	void aSoundingVoiceIsNotTakenForANewNote()
	{
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		RackZoneInputs inputs;
		inputs.prepare({0}, 1, fpp, Engine::audioEngine()->outputSampleRate());
		const SampleBuffer flat = flatZoneSample(64 * fpp, 0.5f);
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		for (int i = 0; i < RackZoneInputs::VoiceCount; ++i)
		{
			NotePlayHandle* handle = startNote(m_track, kSoundingFirstKey + i);
			QVERIFY(handle != nullptr);
			QVERIFY(inputs.playVoice(RackZoneFeed::noteOf(handle, fpp), flat, out.data()));
		}
		QCOMPARE(inputs.busyVoices(), RackZoneInputs::VoiceCount);
		NotePlayHandle* next = startNote(m_track, kSoundingFirstKey + RackZoneInputs::VoiceCount);
		QVERIFY(next != nullptr);
		QVERIFY2(!inputs.playVoice(RackZoneFeed::noteOf(next, fpp), flat, out.data()),
			"a full pool of sounding voices still refuses the next note");
		QCOMPARE(inputs.busyVoices(), RackZoneInputs::VoiceCount);
		m_track->silenceAllNotes();
	}

	//! A handle the pool reuses for a new note is a new note: the sample its previous note spent must not
	//! silence it (a NotePlayHandle's spent mark is reset with every construction and pool reuse).
	void aReusedHandlePlaysItsSampleAgain()
	{
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		RackZoneInputs inputs;
		inputs.prepare({0}, 1, fpp, Engine::audioEngine()->outputSampleRate());
		const SampleBuffer one = flatZoneSample(1, 0.5f);
		const Note note(TimePos(384), TimePos(0), kReuseKey);
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		NotePlayHandle* first = NotePlayHandleManager::acquire(m_track, 0, fpp, note);
		QVERIFY(first != nullptr);
		QVERIFY(inputs.playVoice(RackZoneFeed::noteOf(first, fpp), one, out.data()));  // its sample runs out
		NotePlayHandleManager::release(first);

		// The pool is a stack: the next handle is the same storage, constructed for a new note.
		NotePlayHandle* again = NotePlayHandleManager::acquire(m_track, 0, fpp, note);
		const bool reused = again == first;
		std::fill(out.begin(), out.end(), SampleFrame{});
		const bool voiced = again != nullptr && inputs.playVoice(RackZoneFeed::noteOf(again, fpp), one, out.data());
		if (again != nullptr) { NotePlayHandleManager::release(again); }
		QVERIFY2(reused, "the handle pool hands the same storage back, so the mark has to be reset by the constructor");
		QVERIFY2(voiced, "a reused handle is a new note, so its own sample plays");
		QVERIFY(out[0][0] > 0.0f);
	}
};

QTEST_GUILESS_MAIN(RackZoneFeedRunTest)
#include "RackZoneFeedRunTest.moc"
