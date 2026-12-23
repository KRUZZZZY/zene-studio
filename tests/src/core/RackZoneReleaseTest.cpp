/*
 * RackZoneReleaseTest.cpp - a rack zone sample's release fade: from the note-off's own frame, and past its note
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

/*! Luna new-p20-104: a rack zone's sample fades out over RackZoneVoice::FadeFrames after its note's release.
 *  Two cases RackZoneFeedRunTest does not reach: a note that starts and is released inside ONE period (its
 *  note-off frame is period-relative, past the handle's shorter first-period frame count) must fade from that
 *  frame and keep fading from the next period's first frame; and a note whose own release is shorter than the
 *  fade (its handle is finished, and removed, a period before the fade is) must still have its sample finish
 *  the fade instead of being cut off. */

#include <QtTest>

#include <algorithm>
#include <memory>
#include <vector>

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

constexpr float kSampleLevel = 0.25f;
constexpr float kFrameTolerance = 1e-4f;
constexpr float kContinuity = 1e-6f;

//! The note play handle the track started for @a key (a note-on through the track's own input path).
NotePlayHandle* startNote(InstrumentTrack* track, int key)
{
	track->processInEvent(MidiEvent(MidiNoteOn, 0, key, 100));
	return track->playingNote(key);
}

RackZone zoneOver(int lowKey, int highKey, int chain)
{
	RackZone zone;
	zone.lowKey = lowKey;
	zone.highKey = highKey;
	zone.chain = chain;
	return zone;
}

//! A constant sample, eight periods long, at the output rate.
std::shared_ptr<const SampleBuffer> constantSample(f_cnt_t fpp)
{
	return std::make_shared<const SampleBuffer>(
		std::vector<SampleFrame>(static_cast<std::size_t>(8 * fpp), SampleFrame{kSampleLevel, kSampleLevel}),
		Engine::audioEngine()->outputSampleRate());
}

//! Empty when frames [from, to) of @a out all equal @a expected, else which frame is off and its value.
QString flatReport(const std::vector<SampleFrame>& out, std::size_t from, std::size_t to, float expected)
{
	for (std::size_t f = from; f < to && f < out.size(); ++f)
	{
		if (std::abs(out[f][0] - expected) >= kFrameTolerance)
		{
			return QStringLiteral("frame %1 is %2, expected %3").arg(f).arg(out[f][0]).arg(expected);
		}
	}
	return QString();
}

//! True when the frame @a after the release start (clamped to the block) has faded below 0.9 of @a full.
bool hasFadedBy(const std::vector<SampleFrame>& out, std::size_t releaseAt, std::size_t after, float full)
{
	const std::size_t frame = std::min(out.size() - 1, releaseAt + after);
	return out[frame][0] < 0.9f * full;
}

//! One more period of @a nph, then the note as the zones see it and its sample rendered by the zone voice into a
//! cleared @a out; true when the note reads released and the voice played.
bool zonePeriod(Rack& rack, NotePlayHandle* nph, const SampleBuffer& sample, std::vector<SampleFrame>& out,
	RackZoneNote& note)
{
	nph->doProcessing();
	note = RackZoneFeed::noteOf(nph, Engine::audioEngine()->framesPerPeriod());
	std::fill(out.begin(), out.end(), SampleFrame{});
	return note.released && rack.zoneInputs().playVoice(note, sample, out.data());
}

//! What a chain's delivered block held after a period of the feed.
struct BlockReport
{
	bool delivered = false;  //!< the chain had a live block
	float first = 0.0f;      //!< its first frame (left channel)
	float last = 0.0f;       //!< its last frame
	int zeroAt = -1;         //!< the first frame that is silent, -1 when none
	int busy = -1;           //!< the voices held after the period ended
};

BlockReport reportBlock(const Rack& rack, f_cnt_t frames)
{
	BlockReport report;
	const SampleFrame* block = rack.zoneInputs().liveBlock(kDrivenChain);
	if (block == nullptr) { return report; }
	report.delivered = true;
	report.first = block[0][0];
	report.last = block[frames - 1][0];
	for (f_cnt_t f = 0; f < frames && report.zeroAt < 0; ++f)
	{
		if (block[f][0] == 0.0f) { report.zeroAt = static_cast<int>(f); }
	}
	return report;
}

//! One period of the feed over @a handles the way the bus does it (the list and the scratch stay the same from
//! period to period), the delivered block read, and the period ended.
BlockReport feedPeriod(Rack& rack, const PlayHandleList& handles, std::vector<SampleFrame>& scratch)
{
	RackZoneFeed(&rack).run(handles, scratch, [] {});
	BlockReport report = reportBlock(rack, static_cast<f_cnt_t>(scratch.size()));
	rack.zoneInputs().endPeriod();
	report.busy = rack.zoneInputs().busyVoices();
	return report;
}

//! Whether the faded second block carries on from the first: not louder than where the first ended, and fading.
bool fadeContinues(float firstEnd, float secondStart, float full)
{
	return secondStart < firstEnd + kContinuity && secondStart < full;
}

//! What the first period of a note released in the period it started in rendered.
struct FirstPeriod
{
	bool played = false;
	float full = 0.0f;
	QString beforeStart;  //!< empty when the frames before the note's offset are silent
	QString unfaded;      //!< empty when the frames from the offset to the note-off are unfaded
	float atFade = 0.0f;  //!< the value 32 frames after the note-off
	float lastValue = 0.0f;
};

FirstPeriod readFirstPeriod(bool played, const std::vector<SampleFrame>& out, const RackZoneNote& note,
	std::size_t offset, std::size_t offFrame)
{
	FirstPeriod first;
	first.played = played;
	first.full = kSampleLevel * note.gain;
	first.beforeStart = flatReport(out, 0, offset, 0.0f);
	first.unfaded = flatReport(out, offset, offFrame, first.full);
	first.atFade = out[std::min(out.size() - 1, offFrame + 32)][0];
	first.lastValue = out.back()[0];
	return first;
}

} // namespace

class RackZoneReleaseTest : public QObject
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

	//! Luna new-p20-104: a note-off that lands mid-period fades the zone's sample from the note-off, not from the
	//! period's first frame.
	void aMidPeriodReleaseFadesTheZoneSampleFromTheNoteOff()
	{
		Rack& rack = rackUnderTest();
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const auto sample = constantSample(fpp);
		QVERIFY(rack.zones().addZone(zoneOver(69, 69, kDrivenChain)) >= 0);
		QVERIFY(rack.zoneInputs().active());

		NotePlayHandle* nph = startNote(m_track, 69);
		QVERIFY(nph != nullptr);
		nph->doProcessing();
		const f_cnt_t releaseAt = fpp / 4;  // a quarter into the next period, like a live MIDI note-off
		nph->noteOff(releaseAt);
		RackZoneNote note;
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		const bool rendered = zonePeriod(rack, nph, *sample, out, note);
		const float full = kSampleLevel * note.gain;
		const QString before = flatReport(out, 0, static_cast<std::size_t>(releaseAt), full);
		const bool faded = hasFadedBy(out, static_cast<std::size_t>(releaseAt), 128, full);
		m_track->silenceAllNotes();
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();

		QVERIFY2(rendered, "the released note must read released and the zone voice must play");
		QVERIFY2(before.isEmpty(), qPrintable(QStringLiteral("before the note-off at frame %1 (fpp %2): %3").arg(releaseAt).arg(fpp).arg(before)));
		QVERIFY2(faded, "the sample must have faded after the note-off");
	}

	//! Luna new-p20-104: a note-off whose release begins in a later period leaves the zone's sample unfaded until then.
	void aReleaseInALaterPeriodDoesNotFadeTheZoneSampleYet()
	{
		Rack& rack = rackUnderTest();
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const auto sample = constantSample(fpp);
		QVERIFY(rack.zones().addZone(zoneOver(69, 69, kDrivenChain)) >= 0);
		QVERIFY(rack.zoneInputs().active());

		NotePlayHandle* nph = startNote(m_track, 69);
		QVERIFY(nph != nullptr);
		nph->doProcessing();
		nph->noteOff(fpp + fpp / 4);  // the release begins in the period after next
		RackZoneNote note;
		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		const bool rendered = zonePeriod(rack, nph, *sample, out, note);
		const float full = kSampleLevel * note.gain;
		const QString early = flatReport(out, 0, out.size(), full);
		rack.zoneInputs().endPeriod();  // its note played this period: kept

		const bool renderedLater = zonePeriod(rack, nph, *sample, out, note);  // release begins a quarter of the way
		const std::size_t releaseAt = static_cast<std::size_t>(fpp / 4);
		const QString before = flatReport(out, 0, releaseAt, full);
		const bool faded = hasFadedBy(out, releaseAt, 128, full);
		m_track->silenceAllNotes();
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();

		QVERIFY2(rendered, "the note must read released and the zone voice must play");
		QVERIFY2(early.isEmpty(), qPrintable(QStringLiteral("the release has not begun yet, but %1").arg(early)));
		QVERIFY2(renderedLater, "the note must read released and the zone voice must play in the next period");
		QVERIFY2(before.isEmpty(), qPrintable(QStringLiteral("before the release at frame %1: %2").arg(releaseAt).arg(before)));
		QVERIFY2(faded, "the sample must have faded after the release began");
	}

	//! A note that starts at 3/8 of a period and lasts 3/8 of one is released at frame 3/4 of that period: its note-off
	//! frame is period-relative, past the 5/8 the handle plays in its first period. The sample fades from that frame
	//! and carries on fading from the next period's first frame.
	void aSamePeriodNoteOffFadesFromItsFrame()
	{
		Rack& rack = rackUnderTest();
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		const auto sample = constantSample(fpp);
		QVERIFY(rack.zones().addZone(zoneOver(69, 69, kDrivenChain)) >= 0);
		QVERIFY(rack.zoneInputs().active());
		const f_cnt_t offset = fpp * 3 / 8;
		const f_cnt_t offFrame = fpp * 3 / 4;
		NotePlayHandle* nph = NotePlayHandleManager::acquire(m_track, offset, fpp * 3 / 8,
			Note(TimePos(0), TimePos(0), 69, DefaultVolume), nullptr, -1, NotePlayHandle::Origin::MidiClip);
		QVERIFY(nph != nullptr);

		std::vector<SampleFrame> out(static_cast<std::size_t>(fpp), SampleFrame{});
		RackZoneNote note;
		const bool played = zonePeriod(rack, nph, *sample, out, note);
		const FirstPeriod first = readFirstPeriod(played, out, note, static_cast<std::size_t>(offset),
			static_cast<std::size_t>(offFrame));
		rack.zoneInputs().endPeriod();  // its note played this period: kept

		const bool playedNext = zonePeriod(rack, nph, *sample, out, note);
		const float nextStart = out[0][0];
		NotePlayHandleManager::release(nph);  // acquired here, not the engine's: released here
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();

		QVERIFY2(first.played, "the released note must read released and the zone voice must play");
		QVERIFY2(first.beforeStart.isEmpty(), qPrintable(QStringLiteral("before the note starts at frame %1: %2").arg(offset).arg(first.beforeStart)));
		QVERIFY2(first.unfaded.isEmpty(), qPrintable(QStringLiteral("before the note-off at frame %1 (fpp %2): %3").arg(offFrame).arg(fpp).arg(first.unfaded)));
		QVERIFY2(first.atFade < first.full, qPrintable(QStringLiteral("frame %1 is %2: the sample must be fading, it is still at %3")
			.arg(std::min(fpp - 1, offFrame + 32)).arg(first.atFade).arg(first.full)));
		QVERIFY2(playedNext, "the note must still read released and the zone voice must play in the next period");
		QVERIFY2(fadeContinues(first.lastValue, nextStart, first.full),
			qPrintable(QStringLiteral("the next period starts at %1 after the first ended at %2 (unfaded %3): the fade must carry on, not pause")
				.arg(nextStart).arg(first.lastValue).arg(first.full)));
	}

	//! A note released late in a period whose own release is shorter than the zone's 256-frame fade: its handle is
	//! finished (the engine removes it) before the fade is, and the sample must still finish fading.
	void aZoneFadeOutlivesAShortRelease()
	{
		Rack& rack = rackUnderTest();
		const f_cnt_t fpp = Engine::audioEngine()->framesPerPeriod();
		RackZone zone = zoneOver(69, 69, kDrivenChain);
		zone.loaded = constantSample(fpp);
		QVERIFY(rack.zones().addZone(zone) >= 0);
		QVERIFY(rack.zoneInputs().active());

		NotePlayHandle* nph = startNote(m_track, 69);
		QVERIFY(nph != nullptr);
		std::vector<SampleFrame> scratch(static_cast<std::size_t>(fpp), SampleFrame{});
		PlayHandleList handles{nph};
		nph->doProcessing();
		const BlockReport p1 = feedPeriod(rack, handles, scratch);

		nph->noteOff(fpp * 3 / 4);  // late in the period: the fade cannot finish in it
		nph->doProcessing();
		const bool finished = nph->isFinished();
		const BlockReport p2 = feedPeriod(rack, handles, scratch);

		handles.clear();  // the engine removed the finished handle: the bus's list is empty
		const BlockReport p3 = feedPeriod(rack, handles, scratch);
		const BlockReport p4 = feedPeriod(rack, handles, scratch);
		m_track->silenceAllNotes();
		rack.zoneInputs().endPeriod();
		rack.zoneInputs().endPeriod();

		QVERIFY2(p1.delivered && p2.delivered, "the live note's sample must be delivered while its handle plays");
		QVERIFY2(finished, "the note's own release is shorter than the zone fade: its handle must be finished");
		QVERIFY2(p3.delivered, "the zone sample's fade must be delivered after its note handle is gone");
		QVERIFY2(p3.first > 0.0f && p3.first <= p2.last + kContinuity,
			qPrintable(QStringLiteral("the fade starts at %1 after the last period ended at %2: it must carry on").arg(p3.first).arg(p2.last)));
		QVERIFY2(p3.zeroAt >= 0 && p3.zeroAt < static_cast<int>(RackZoneVoice::FadeFrames),
			qPrintable(QStringLiteral("the fade must complete within %1 frames, first silent frame %2").arg(RackZoneVoice::FadeFrames).arg(p3.zeroAt)));
		QVERIFY2(p3.busy == 0, qPrintable(QStringLiteral("the voice must be freed after its tail, %1 busy").arg(p3.busy)));
		QVERIFY2(!p4.delivered && p4.busy == 0, "nothing is left to deliver a period after the tail");
	}
};

QTEST_GUILESS_MAIN(RackZoneReleaseTest)
#include "RackZoneReleaseTest.moc"
