/*
 * MidiTakeReplaceCostTest.cpp - new-p14-239: the work Replace mode does when a MIDI take is committed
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

/*! new-p14-239: Replace mode on a MIDI take commit checks each earlier note's id once - a bound on the work,
 *  counted through recordoptions::beforePassIdsExamined(), no clock. The engine is driven period by period
 *  (AudioEngine::renderNextPeriod with the device stopped) like MidiTakeRecordTest. */

#include <QtTest>

#include <algorithm>
#include <utility>
#include <vector>

#include <QJsonObject>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "RecordOptions.h"
#include "Song.h"
#include "Timeline.h"

using namespace lmms;

namespace
{

ControlResult run(const char* id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(QLatin1String(id), args);
}

Song* song() { return Engine::getSong(); }

tick_t songTick() { return song()->getPlayPos(Song::PlayMode::Song).getTicks(); }

//! Render periods until the transport reaches @a tick (or has wrapped past the loop, @a wraps more times).
void renderUntil(tick_t tick, std::uint64_t wraps = 0)
{
	const std::uint64_t target = song()->loopWraps() + wraps;
	for (int guard = 0; guard < 200000; ++guard)
	{
		if (song()->loopWraps() >= target && songTick() >= tick) { return; }
		Engine::audioEngine()->renderNextPeriod();
	}
	QFAIL("the transport never reached the tick");
}

void play(InstrumentTrack* track, int key, int velocity)
{
	track->processInEvent(MidiEvent(MidiNoteOn, 0, key, velocity));
}

void release(InstrumentTrack* track, int key)
{
	track->processInEvent(MidiEvent(MidiNoteOff, 0, key, 0));
}

std::vector<MidiClip*> midiClips(Track* track)
{
	std::vector<MidiClip*> clips;
	for (Clip* clip : track->getClips())
	{
		if (auto* midi = dynamic_cast<MidiClip*>(clip)) { clips.push_back(midi); }
	}
	return clips;
}

} // namespace


class MidiTakeReplaceCostTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;
	QString m_trackId;

	InstrumentTrack* addTrack(QString* id)
	{
		const ControlResult added = run("track.add", {{QStringLiteral("type"), QStringLiteral("instrument")}});
		if (!added.ok) { return nullptr; }
		*id = added.result.value(QStringLiteral("track")).toString();
		ControlResult error;
		auto* track = dynamic_cast<InstrumentTrack*>(control::resolveTrack(*id, &error));
		// 127 makes the volume arithmetic exact: velocity v plays at v * 100 / 127.
		if (track != nullptr) { track->midiPort()->setBaseVelocity(127); }
		return track;
	}

	void stopAt(tick_t tick)
	{
		auto& timeline = song()->getTimeline(Song::PlayMode::Song);
		timeline.setLoopEnabled(false);
		timeline.setStopBehaviour(Timeline::StopBehaviour::KeepPosition);
		song()->setPlayPos(tick, Song::PlayMode::Song);
	}

private slots:
	void initTestCase()
	{
		// main() does this before the engine starts: a live note-on needs the handle pool.
		NotePlayHandleManager::init();
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		ControlRegistry::setReady(true);
		// The test renders each period itself.
		if (auto* device = Engine::audioEngine()->audioDev()) { device->stopProcessing(); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
	}

	void init()
	{
		m_track = addTrack(&m_trackId);
		QVERIFY(m_track != nullptr);
		stopAt(0);
	}

	//! new-p14-239: Replace on commit looks each earlier note up once (only when a recorded note overlaps it), so a
	//! dense earlier clip costs work linear in its notes, not in notes * notes.
	void replaceOverADenseClipLooksUpEachEarlierNoteOnce()
	{
		const ControlResult added = run("clip.add", {{QStringLiteral("track"), m_trackId}, {QStringLiteral("position"), 0}});
		QVERIFY(added.ok);
		const std::vector<MidiClip*> existing = midiClips(m_track);
		QCOMPARE(int(existing.size()), 1);
		MidiClip* earlier = existing.front();
		constexpr int count = 200;
		for (int i = 0; i < count; ++i) { earlier->addNote(Note(TimePos(2), TimePos(i * 2), 40 + i % 40), false); }
		QCOMPARE(int(earlier->notes().size()), count);

		const recordoptions::Options before = recordoptions::options();
		recordoptions::Options replace = before;
		replace.mode = recordoptions::Mode::Replace;
		recordoptions::setOptions(replace);
		run("track.set_midi_arm", {{QStringLiteral("track"), m_trackId}, {QStringLiteral("armed"), true}});
		QVERIFY(run("transport.record").ok);
		const std::uint64_t examinedBefore = recordoptions::beforePassIdsExamined();
		const auto note = [this](tick_t at, tick_t until, int key) {
			renderUntil(at);
			play(m_track, key, 100);
			renderUntil(until);
			release(m_track, key);
		};
		note(20, 60, 70);
		note(120, 160, 72);
		note(220, 260, 74);
		renderUntil(280);
		run("transport.stop");
		const std::uint64_t delta = recordoptions::beforePassIdsExamined() - examinedBefore;
		recordoptions::setOptions(before);
		run("track.set_midi_arm", {{QStringLiteral("track"), m_trackId}, {QStringLiteral("armed"), false}});

		const std::vector<MidiClip*> clips = midiClips(m_track);
		QCOMPARE(int(clips.size()), 2);
		const MidiClip* recorded = clips[0] == earlier ? clips[1] : clips[0];
		QVERIFY(recorded != earlier);
		QVERIFY(!recorded->notes().empty());
		// The earlier clip sits at 0, so its note positions are song ticks.
		const tick_t recordedStart = recorded->startPosition().getTicks();
		int overlapped = 0;
		std::vector<std::pair<tick_t, tick_t>> spans;
		for (const Note* note : recorded->notes())
		{
			const tick_t begin = recordedStart + note->pos().getTicks();
			spans.emplace_back(begin, begin + note->length().getTicks());
		}
		for (int i = 0; i < count; ++i)
		{
			const tick_t begin = i * 2;
			const tick_t end = begin + 2;
			const bool hit = std::any_of(spans.begin(), spans.end(), [&](const auto& span) {
				return begin < span.second && span.first < end;
			});
			if (hit) { ++overlapped; }
		}
		const int kept = int(earlier->notes().size());
		QVERIFY2(overlapped > 0 && overlapped < count, qPrintable(QString::number(overlapped)));
		QCOMPARE(kept, count - overlapped);
		QVERIFY(kept < count);
		QVERIFY2(delta <= std::uint64_t(count), qPrintable(QStringLiteral("before-pass ids examined: %1, bound %2")
			.arg(delta).arg(count)));
	}
};

QTEST_MAIN(MidiTakeReplaceCostTest)
#include "MidiTakeReplaceCostTest.moc"
