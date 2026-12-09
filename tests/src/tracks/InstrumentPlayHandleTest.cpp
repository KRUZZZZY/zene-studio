/*
 * InstrumentPlayHandleTest.cpp - the instrument play handle's per-period note walk
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (as part of Zene Studio); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! cluster new-p12-95: InstrumentPlayHandle::play() runs once per period on the
 *  audio thread and used to collect the track's note handles into a QList
 *  returned by value, allocating and freeing on that path whenever a note was
 *  sounding. These slots drive the real play handle over real queued note
 *  handles on the calling thread - the thread the engine renders on - and
 *  prove it still processes every one of the track's notes (released and
 *  child notes included, other tracks' and already-done notes excluded)
 *  before the instrument's own stream, while handing out no heap memory that
 *  grows with the note count. Its own target because
 *  InstrumentTrackRenderPathTest.cpp sits at Gate 7's 500-code-line limit.
 *  No wall-clock timing, sleeps or second threads: notes are queued
 *  explicitly and the heap is sampled inside the first note-on callback. */

#include <QtTest>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vector>

#if defined(__linux__) && defined(__GLIBC__)
// glibc's mallinfo2() reports the bytes currently handed out by the heap; the
// heap-delta slot below samples it from inside the first note-on, while a
// collected note list would still be alive on InstrumentPlayHandle::play's
// stack. No other platform has the function, so there the slot's heap half
// reads a constant zero and only its operator-new half measures anything.
#include <malloc.h>
#define LMMS_TEST_HEAP_PROBE 1
#else
#define LMMS_TEST_HEAP_PROBE 0
#endif

#include <QDomDocument>

#include "../core/AllocationProbe.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentPlayHandle.h"
#include "InstrumentTrack.h"
#include "NotePlayHandle.h"
#include "Song.h"

using namespace lmms;

namespace {

//! Bytes the heap currently has handed out on this platform (see the
//! LMMS_TEST_HEAP_PROBE note at the includes); zero where there is no probe.
long long heapBytesInUse() noexcept
{
#if LMMS_TEST_HEAP_PROBE
	return static_cast<long long>(mallinfo2().uordblks);
#else
	return 0;
#endif
}

const Plugin::Descriptor s_noteOrderDescriptor{
	"noteorderinstrument", "Note-order-watching instrument", "Proves the instrument play handle processes notes first",
	"Zene Studio test suite", 0x0100, Plugin::Type::Instrument, nullptr, nullptr, nullptr};

/*! cluster new-p12-95: records, in fixed arrays (recording must not allocate, or it
 *  would pollute the measurement it supports), the order the render path reaches
 *  this instrument: note-ons, per-note renders, then the instrument's own stream.
 *  At the first note-on it also samples the heap: that callback runs inside
 *  NotePlayHandle::play, which InstrumentPlayHandle::play drives from its note
 *  loop, so a note list collected there is still alive at the sample. */
class NoteOrderInstrument final : public Instrument
{
public:
	explicit NoteOrderInstrument(InstrumentTrack* track)
		: Instrument(track, &s_noteOrderDescriptor)
	{
	}

	QString nodeName() const override { return QStringLiteral("noteorderinstrument"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }

	bool handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t) override
	{
		if (event.type() == MidiNoteOn)
		{
			if (!m_heapSampled)
			{
				m_heapSampled = true;
				m_heapAtFirstNoteOn = heapBytesInUse();
			}
			if (m_noteOnCount < static_cast<int>(m_noteOnKeys.size()))
			{
				m_noteOnKeys[static_cast<std::size_t>(m_noteOnCount)] = event.key();
			}
			++m_noteOnCount;
		}
		return true;
	}

	//! A plain function pointer (no allocation) run once, inside the first
	//! per-note render: the mid-play-join slot uses it to append a note to the
	//! engine's list while InstrumentPlayHandle::play is walking it.
	using PlayNoteHook = void (*)(void*);
	void setPlayNoteHook(PlayNoteHook hook, void* context)
	{
		m_playNoteHook = hook;
		m_playNoteHookContext = context;
	}

	void playNoteImpl(NotePlayHandle* note, std::span<SampleFrame>) override
	{
		if (m_playNoteCount < static_cast<int>(m_playNoteKeys.size()))
		{
			m_playNoteKeys[static_cast<std::size_t>(m_playNoteCount)] = note->key();
		}
		++m_playNoteCount;
		if (m_playNoteHook != nullptr && !m_playNoteHookDone)
		{
			m_playNoteHookDone = true;
			m_playNoteHook(m_playNoteHookContext);
		}
	}

	void playImpl(std::span<SampleFrame>) override
	{
		++m_playCalls;
		m_noteOnCountAtPlay = m_noteOnCount;
		m_playNoteCountAtPlay = m_playNoteCount;
	}

	int noteOnCount() const { return m_noteOnCount; }
	int playNoteCount() const { return m_playNoteCount; }
	int playCalls() const { return m_playCalls; }
	int noteOnCountAtPlay() const { return m_noteOnCountAtPlay; }
	int playNoteCountAtPlay() const { return m_playNoteCountAtPlay; }
	bool heapSampled() const { return m_heapSampled; }
	long long heapAtFirstNoteOn() const { return m_heapAtFirstNoteOn; }
	const std::array<int, 64>& noteOnKeys() const { return m_noteOnKeys; }
	const std::array<int, 64>& playNoteKeys() const { return m_playNoteKeys; }

private:
	std::array<int, 64> m_noteOnKeys{};
	std::array<int, 64> m_playNoteKeys{};
	int m_noteOnCount = 0;
	int m_playNoteCount = 0;
	int m_playCalls = 0;
	int m_noteOnCountAtPlay = -1;
	int m_playNoteCountAtPlay = -1;
	bool m_heapSampled = false;
	long long m_heapAtFirstNoteOn = 0;
	PlayNoteHook m_playNoteHook = nullptr;
	void* m_playNoteHookContext = nullptr;
	bool m_playNoteHookDone = false;
};

//! Installs a NoteOrderInstrument on @a track (a dummy instrument is loaded
//! first and replaced, as in InstrumentTrackRenderPathTest's slots).
NoteOrderInstrument* installNoteOrderInstrument(InstrumentTrack& track)
{
	track.loadInstrument(QStringLiteral("no_such_instrument_in_this_test"));
	auto* instrument = new NoteOrderInstrument(&track);
	track.setInstrumentForTest(instrument);
	return instrument;
}

//! The first @a count entries of a fixed key array, as a list to compare.
QList<int> recordedKeys(const std::array<int, 64>& keys, int count)
{
	QList<int> recorded;
	const int entries = std::min(count, static_cast<int>(keys.size()));
	for (int i = 0; i < entries; ++i) { recorded << keys[static_cast<std::size_t>(i)]; }
	return recorded;
}

/*! Note handles queued for playback on a track, in the engine's play-handle list
 *  in the order they are added here - the order InstrumentPlayHandle::play walks
 *  them (it queued them itself via the job queue in a real render; here the
 *  queueing is explicit, so no second thread or clock is involved). Removed from
 *  the list and returned to the pool, newest first, when the guard dies. */
class QueuedPlayNotes
{
public:
	QueuedPlayNotes() = default;

	NotePlayHandle* add(InstrumentTrack& track, int key, f_cnt_t frames, NotePlayHandle* parent = nullptr)
	{
		const Note note(TimePos(48), TimePos(0), key);
		const auto origin = parent != nullptr
			? NotePlayHandle::Origin::NoteStacking : NotePlayHandle::Origin::MidiClip;
		NotePlayHandle* handle = NotePlayHandleManager::acquire(&track, 0, frames, note, parent, -1, origin);
		if (handle == nullptr) { return nullptr; }
		m_handles.push_back(handle);
		Engine::audioEngine()->playHandles().append(handle);
		handle->queue();
		return handle;
	}

	~QueuedPlayNotes()
	{
		for (auto it = m_handles.rbegin(); it != m_handles.rend(); ++it)
		{
			Engine::audioEngine()->playHandles().removeAll(*it);
			NotePlayHandleManager::release(*it);
		}
	}

	QueuedPlayNotes(const QueuedPlayNotes&) = delete;
	QueuedPlayNotes& operator=(const QueuedPlayNotes&) = delete;

	int count() const { return static_cast<int>(m_handles.size()); }

private:
	std::vector<NotePlayHandle*> m_handles;
};

//! The context of the mid-play join: a queued note appended to the engine's
//! list from inside a note render, while the play handle is walking it.
struct MidPlayJoin
{
	InstrumentTrack* track = nullptr;
	QueuedPlayNotes* notes = nullptr;
	NotePlayHandle* joined = nullptr;
};

void joinNoteMidPlay(void* context)
{
	auto* join = static_cast<MidPlayJoin*>(context);
	join->joined = join->notes->add(*join->track, 72, 8192);
}

//! The allocations and the frees @a work made on the calling thread.
struct ProbeCounts
{
	int allocations;
	int frees;
};

template <typename Work>
ProbeCounts countAllocationsOf(Work&& work)
{
	lmms::test::resetAllocationCount();
	lmms::test::tlCountAllocations = true;
	work();
	lmms::test::tlCountAllocations = false;
	return {static_cast<int>(lmms::test::tlAllocationCount), static_cast<int>(lmms::test::tlFreeCount)};
}

//! What one InstrumentPlayHandle::play over @a noteCount queued notes did to the heap.
struct PlayHandleMeasurement
{
	long long heapDeltaAtFirstNoteOn = 0;
	ProbeCounts operatorNewCounts{0, 0};
	bool notesPlayedInOrder = false;
};

//! Drives the real InstrumentPlayHandle::play over @a noteCount notes (keys
//! 60, 61, ...) on a fresh track and reports the heap delta sampled inside the
//! first note-on (relative to just before the call) plus the operator-new
//! counts for the call. The caller compares two counts: everything the note
//! path itself hands out by the first note-on is the same for any count, so a
//! delta that grows with the count is a list collected per period.
PlayHandleMeasurement measureInstrumentPlayHandle(int noteCount)
{
	InstrumentTrack track(Engine::getSong());
	NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
	InstrumentPlayHandle playHandle(instrument, &track);
	QueuedPlayNotes notes;
	for (int i = 0; i < noteCount; ++i) { notes.add(track, 60 + i, 8192); }

	std::vector<SampleFrame> buffer(64);
	const long long heapBefore = heapBytesInUse();
	const ProbeCounts counts = countAllocationsOf(
		[&] { playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size())); });

	PlayHandleMeasurement measurement;
	measurement.operatorNewCounts = counts;
	measurement.heapDeltaAtFirstNoteOn = instrument->heapAtFirstNoteOn() - heapBefore;
	bool inOrder = instrument->playNoteCount() == noteCount
		&& instrument->noteOnCount() == noteCount
		&& instrument->playNoteCountAtPlay() == noteCount;
	for (int i = 0; inOrder && i < noteCount; ++i)
	{
		inOrder = instrument->playNoteKeys()[static_cast<std::size_t>(i)] == 60 + i
			&& instrument->noteOnKeys()[static_cast<std::size_t>(i)] == 60 + i;
	}
	measurement.notesPlayedInOrder = inOrder;
	return measurement;
}

} // namespace

class InstrumentPlayHandleTest : public QObject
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
		Engine::destroy();
	}

	/*! cluster new-p12-95: the instrument play handle collects no note list.
	 *
	 *  InstrumentPlayHandle::play() runs once per period on the audio thread for
	 *  every single-streamed instrument. It used to collect the track's note
	 *  handles into a QList returned by value from
	 *  NotePlayHandle::nphsOfInstrumentTrack() on every call: with any note
	 *  sounding that is a heap allocation (and its matching free) per period.
	 *
	 *  The operator-new probe cannot see that allocation - a QList grows
	 *  through Qt's malloc, which the probe does not count (the bound
	 *  cluster new-p12-94 documented) - so the measured half samples the heap
	 *  from inside the first note-on, while a collected list would still be
	 *  alive. Everything else the note path hands out by that point is the
	 *  same for one note as for twelve, so the heap delta must not grow with
	 *  the note count; a collected list's buffer does. A warm-up play pays
	 *  any one-time allocation in the path before the measured calls. On a
	 *  platform without the heap probe the delta reads zero both ways and
	 *  only the operator-new half and the order check below measure. */
	void theInstrumentPlayHandleCollectsNoNoteList()
	{
		measureInstrumentPlayHandle(1);  // warm-up: one-time path allocations are not the list's

		const PlayHandleMeasurement one = measureInstrumentPlayHandle(1);
		const PlayHandleMeasurement twelve = measureInstrumentPlayHandle(12);

		QVERIFY2(one.notesPlayedInOrder, "the one-note play did not process its note before the instrument");
		QVERIFY2(twelve.notesPlayedInOrder, "the twelve-note play did not process its notes before the instrument");
		QVERIFY2(twelve.operatorNewCounts.allocations == 0, qPrintable(QStringLiteral(
			"the instrument play handle allocated %1 time(s) (freed %2) on the render path")
			.arg(twelve.operatorNewCounts.allocations).arg(twelve.operatorNewCounts.frees)));
		QVERIFY2(twelve.operatorNewCounts.frees == 0, qPrintable(QStringLiteral(
			"the instrument play handle freed %1 time(s) on the render path")
			.arg(twelve.operatorNewCounts.frees)));
		QVERIFY2(twelve.heapDeltaAtFirstNoteOn == one.heapDeltaAtFirstNoteOn, qPrintable(QStringLiteral(
			"the heap handed out by the first note-on grew with the note count: %1 byte(s) for one note, %2 for twelve")
			.arg(one.heapDeltaAtFirstNoteOn).arg(twelve.heapDeltaAtFirstNoteOn)));
	}

	/*! cluster new-p12-95: the notes are processed, in play order, before the
	 *  instrument's own stream - the behaviour the un-collected walk must keep.
	 *  The keys are handed over 67, 60, 64, so play order is told apart from
	 *  key order. */
	void theInstrumentPlayHandleProcessesItsNotesBeforeTheInstrument()
	{
		InstrumentTrack track(Engine::getSong());
		NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
		QVERIFY(instrument != nullptr);
		QCOMPARE(track.instrument(), instrument);
		InstrumentPlayHandle playHandle(instrument, &track);

		QueuedPlayNotes notes;
		QVERIFY(notes.add(track, 67, 8192) != nullptr);
		QVERIFY(notes.add(track, 60, 8192) != nullptr);
		QVERIFY(notes.add(track, 64, 8192) != nullptr);
		QCOMPARE(notes.count(), 3);

		std::vector<SampleFrame> buffer(64);
		playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

		QCOMPARE(instrument->playCalls(), 1);
		QCOMPARE(instrument->noteOnCountAtPlay(), 3);
		QCOMPARE(instrument->playNoteCountAtPlay(), 3);
		QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
			(QList<int>{67, 60, 64}));
		QCOMPARE(recordedKeys(instrument->noteOnKeys(), instrument->noteOnCount()),
			(QList<int>{67, 60, 64}));
	}

	/*! cluster new-p12-95: the walk keeps the old collection's "all handles"
	 *  membership (nphsOfInstrumentTrack(..., true)): a released note is
	 *  rendered, and so is a child note, whose parent is a master note and
	 *  therefore renders no note of its own. A walk that skipped either -
	 *  the unreleased, parentless filter the other callers use - would lose
	 *  the released note's tail and the child's voice. */
	void theInstrumentPlayHandleIncludesReleasedAndChildNotes()
	{
		{
			InstrumentTrack track(Engine::getSong());
			NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
			QVERIFY(instrument != nullptr);
			InstrumentPlayHandle playHandle(instrument, &track);
			QueuedPlayNotes notes;
			NotePlayHandle* released = notes.add(track, 65, 8192);
			QVERIFY(released != nullptr);
			// Released with its release still ahead of it: it renders its tail
			// in this period (no note-on: a released note sends none).
			released->noteOff(8192);
			QVERIFY(notes.add(track, 60, 8192) != nullptr);

			std::vector<SampleFrame> buffer(64);
			playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

			QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
				(QList<int>{65, 60}));
			QCOMPARE(recordedKeys(instrument->noteOnKeys(), instrument->noteOnCount()),
				(QList<int>{60}));
			QCOMPARE(instrument->playNoteCountAtPlay(), 2);
		}
		{
			InstrumentTrack track(Engine::getSong());
			NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
			QVERIFY(instrument != nullptr);
			InstrumentPlayHandle playHandle(instrument, &track);
			QueuedPlayNotes notes;
			NotePlayHandle* parent = notes.add(track, 60, 8192);
			QVERIFY(parent != nullptr);
			QVERIFY(notes.add(track, 64, 8192, parent) != nullptr);

			std::vector<SampleFrame> buffer(64);
			playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

			// The child renders; the master parent does not render a note itself.
			QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
				(QList<int>{64}));
			QCOMPARE(recordedKeys(instrument->noteOnKeys(), instrument->noteOnCount()),
				(QList<int>{60, 64}));
			QCOMPARE(instrument->playNoteCountAtPlay(), 1);
		}
	}

	/*! cluster new-p12-95: another track's notes and an already-processed note
	 *  are left alone - the first is not this handle's to render, the second is
	 *  already Done (the loop's exit condition), so the play returns with the
	 *  other note still queued and the done note rendered exactly once. */
	void theInstrumentPlayHandleLeavesOtherTracksAndDoneNotesAlone()
	{
		InstrumentTrack track(Engine::getSong());
		NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
		QVERIFY(instrument != nullptr);
		InstrumentPlayHandle playHandle(instrument, &track);
		InstrumentTrack otherTrack(Engine::getSong());
		QueuedPlayNotes notes;
		QueuedPlayNotes otherNotes;

		NotePlayHandle* done = notes.add(track, 60, 8192);
		QVERIFY(done != nullptr);
		done->process();  // rendered by hand first: the handle is Done now
		NotePlayHandle* other = otherNotes.add(otherTrack, 90, 8192);
		QVERIFY(other != nullptr);
		QVERIFY(notes.add(track, 64, 8192) != nullptr);

		std::vector<SampleFrame> buffer(64);
		playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

		QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
			(QList<int>{60, 64}));
		QCOMPARE(instrument->playNoteCountAtPlay(), 2);
		QCOMPARE(other->state(), ThreadableJob::ProcessingState::Queued);
	}

	/*! cluster new-p12-95: with no note of its track sounding, the play still
	 *  plays the instrument's own stream exactly once and renders nothing. */
	void theInstrumentPlayHandleWithNoNotesStillPlaysTheInstrument()
	{
		InstrumentTrack track(Engine::getSong());
		NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
		QVERIFY(instrument != nullptr);
		InstrumentPlayHandle playHandle(instrument, &track);

		std::vector<SampleFrame> buffer(64);
		playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

		QCOMPARE(instrument->playCalls(), 1);
		QCOMPARE(instrument->playNoteCount(), 0);
		QCOMPARE(instrument->noteOnCount(), 0);
	}

	/*! cluster new-p12-95: a note that joins the engine's list while the walk
	 *  is running is not this period's work - the count is taken once, as the
	 *  collected list was. In a real render such a note queues in the engine's
	 *  staging list and joins at the next period in any case; here it is
	 *  appended directly (the strongest form), so the next period's play -
	 *  and only it - renders it. */
	void theInstrumentPlayHandleLeavesNotesJoinedMidPlayForTheNextPeriod()
	{
		InstrumentTrack track(Engine::getSong());
		NoteOrderInstrument* instrument = installNoteOrderInstrument(track);
		QVERIFY(instrument != nullptr);
		InstrumentPlayHandle playHandle(instrument, &track);
		QueuedPlayNotes notes;
		QVERIFY(notes.add(track, 60, 8192) != nullptr);

		MidPlayJoin join;
		join.track = &track;
		join.notes = &notes;
		instrument->setPlayNoteHook(&joinNoteMidPlay, &join);

		std::vector<SampleFrame> buffer(64);
		playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

		QVERIFY(join.joined != nullptr);
		QCOMPARE(join.joined->state(), ThreadableJob::ProcessingState::Queued);
		QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
			(QList<int>{60}));

		playHandle.play(std::span<SampleFrame>(buffer.data(), buffer.size()));

		QCOMPARE(recordedKeys(instrument->playNoteKeys(), instrument->playNoteCount()),
			(QList<int>{60, 72}));
		QCOMPARE(instrument->playNoteCountAtPlay(), 2);
	}
};

QTEST_GUILESS_MAIN(InstrumentPlayHandleTest)
#include "InstrumentPlayHandleTest.moc"
