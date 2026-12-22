/*
 * VestigeMidiHandoffTest.cpp - the VeSTige VST host's MIDI path.
 *
 * Two properties of plugins/Vestige/Vestige.cpp are proven here:
 *
 *  - the "Turn off all notes" button ends the notes of EVERY MIDI channel, not
 *    only of channel 0 (cluster new-p14-358). The button used to queue the
 *    note-offs of channel 0 only, so a note that was sounding on another
 *    channel of a multitimbral plug-in kept sounding.
 *  - a note that arrives on the audio thread is published into the bounded
 *    hand-off queue and reaches the plug-in in order (cluster 5451). The
 *    queue is what keeps the note path off the plug-in mutex; the static half
 *    of that claim is measured by the rt-safety sweep, which now declares
 *    VestigeInstrument::handleMidiEvent and VestigeInstrument::processImpl
 *    (tests/rt-safety-scope.txt).
 *  - MIDI that is pending while no plug-in is loaded, or for a plug-in that is
 *    being closed, is discarded and never reaches the plug-in that is loaded
 *    next (cluster new-p15-232): processImpl() without a plug-in and
 *    closePlugin() both have to empty the hand-off queue and the overflow cuts.
 *    The producer is gated as well: MIDI produced while no plug-in is published
 *    is dropped at the producer and never enters the queue, and the gate opens
 *    only once a loaded plug-in is published, so only MIDI sent after the
 *    publication reaches it.
 *
 * The plug-in's own sources are compiled into this test (the SlicerT and Vibed
 * tests' shape), so the code under test is the shipping one, and the button is
 * the shipping button: the test clicks it.
 */

#include <QtTest>

#include <QPointer>
#include <QPushButton>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AudioPlugin.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "InstrumentView.h"
#include "MidiEvent.h"
#include "MidiHandoffQueue.h"
#include "RemotePluginAudioPorts.h"
#include "Song.h"
#include "SubWindow.h"
#include "TimePos.h"
#include "Track.h"

// Vestige.h pulls the headers above in; they are included first so that the
// access relaxation below reaches only Vestige's own classes and not the
// engine's.
#define private public
#include "../../../plugins/Vestige/Vestige.h"
#undef private

using namespace lmms;

namespace
{

//! What the plug-in would receive in one period: the queued events and the
//! all-notes-off cuts the overflow path owes.
struct Delivered
{
	std::vector<HandoffMidiEvent> events;
	std::vector<int> cuts;
};

//! The all-notes-off control change (MIDI CC 123) the overflow path sends to
//! cut a channel.
constexpr std::int16_t AllNotesOffController = 123;

bool isAllNotesOff(const HandoffMidiEvent& event)
{
	return event.type == MidiControlChange && event.param1 == AllNotesOffController;
}

//! What the button sent for one MIDI channel: an all-notes-off, or a note-off
//! for every key of the channel.
struct ChannelCoverage
{
	bool allNotesOff = false;
	std::array<bool, 128> noteOff{};

	//! Whether the notes of this channel end with what was sent.
	auto covered() const -> bool
	{
		return allNotesOff || std::all_of(noteOff.begin(), noteOff.end(),
			[](bool ended) { return ended; });
	}
};

//! Publishes the instrument the way a successful loadFile() does, so that it accepts MIDI. Written as a template with
//! a requires-check so this file also builds against a VeSTige without the gate (the revert half of the fix's proof).
void acceptMidiAsIfLoaded(auto& instrument)
{
	if constexpr (requires { instrument.publishLoadedPlugin(); }) { instrument.publishLoadedPlugin(); }
}

} // namespace

class VestigeMidiHandoffTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(Engine::audioEngine() != nullptr);
		// Nothing may pull on the engine in the background while the test drives it.
		Engine::audioEngine()->audioDev()->stopProcessing();

		Engine::getSong()->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::getSong()));
		QVERIFY(m_track != nullptr);

		m_instrument = std::make_unique<VestigeInstrument>(m_track);
		QVERIFY(m_instrument != nullptr);
	}

	void cleanupTestCase()
	{
		m_instrument.reset();
		m_track = nullptr;
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	//! Bug 16: the realtime path's atomics must be lock-free on every build, not only this one. The header has
	//! to reject a target whose std::atomic<uint64_t> would use an internal lock; this test proves that guard is
	//! present and that this build's atomics are lock-free in the first place.
	void realtimeAtomicsMustBeAlwaysLockFree()
	{
		QVERIFY2(std::atomic<std::size_t>::is_always_lock_free,
			"the queue positions are not lock-free on this target");
		QVERIFY2(std::atomic<std::uint64_t>::is_always_lock_free,
			"the overflow bookkeeping is not lock-free on this target");
		QVERIFY2(std::atomic<std::uint32_t>::is_always_lock_free,
			"the overflow flags are not lock-free on this target");

		std::ifstream file(MIDI_HANDOFF_QUEUE_HEADER);
		QVERIFY2(file.good(), "could not read include/MidiHandoffQueue.h");
		std::stringstream buffer;
		buffer << file.rdbuf();
		const std::string text = buffer.str();
		for (const char* assertion : {
			"static_assert(std::atomic<std::size_t>::is_always_lock_free",
			"static_assert(std::atomic<std::uint64_t>::is_always_lock_free",
			"static_assert(std::atomic<std::uint32_t>::is_always_lock_free"})
		{
			QVERIFY2(text.find(assertion) != std::string::npos, assertion);
		}
	}

	//! The button of the instrument view, found by its label.
	void turnOffAllEndsTheNotesOfEveryMidiChannel()
	{
		acceptMidiAsIfLoaded(*m_instrument);
		// A note that is sounding on a channel other than 0: it has to end too.
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 3, 60, 100), TimePos(0)));

		clickTurnOffAllNotes();

		const auto delivered = drain();

		// Every MIDI channel must be covered: either with an all-notes-off, or
		// with a note-off for every key of the channel. Channel 0 was the only
		// one the button used to cover.
		const auto covered = coverage(delivered);
		for (std::size_t channel = 0; channel < covered.size(); ++channel)
		{
			QVERIFY2(covered[channel].covered(),
				qPrintable(QStringLiteral("channel %1 was not cut: a note that is sounding "
					"on it keeps sounding after \"Turn off all notes\"").arg(channel)));
		}

		// The cut lands after the note it has to end: the note-on of channel 3
		// was queued before the button was pressed, so the end of that note has
		// to come after it.
		const auto noteOn = std::find_if(delivered.events.begin(), delivered.events.end(),
			[](const HandoffMidiEvent& event)
			{
				return event.type == MidiNoteOn && event.channel == 3 && event.param1 == 60;
			});
		QVERIFY(noteOn != delivered.events.end());
		const auto endOfTheNote = std::find_if(noteOn, delivered.events.end(),
			[](const HandoffMidiEvent& event)
			{
				return (event.type == MidiNoteOff && event.channel == 3 && event.param1 == 60)
					|| (isAllNotesOff(event) && event.channel == 3);
			});
		QVERIFY2(endOfTheNote != delivered.events.end(),
			"the note of channel 3 was never ended");
	}

	//! A note on the audio thread is published into the queue and reaches the
	//! plug-in in the order it arrived - without the plug-in mutex in between.
	void aNoteIsQueuedForThePlugin()
	{
		acceptMidiAsIfLoaded(*m_instrument);
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 5, 64, 100), TimePos(0)));
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOff, 5, 64, 0), TimePos(0)));

		const auto delivered = drain();

		QCOMPARE(delivered.events.size(), std::size_t{2});
		QCOMPARE(delivered.events[0].type, std::uint8_t(MidiNoteOn));
		QCOMPARE(delivered.events[0].channel, std::int8_t{5});
		QCOMPARE(delivered.events[0].param1, std::int16_t{64});
		QCOMPARE(delivered.events[1].type, std::uint8_t(MidiNoteOff));
		QCOMPARE(delivered.events[1].channel, std::int8_t{5});
		QVERIFY(delivered.cuts.empty());
	}

	//! A producer paused after it announced its slot but before it published it: the stamp is raised and counted, no slot
	//! is visible yet. A one-event drain with the note queued after the refusal must spend its budget on the cut.
	void aCutIsNotHiddenBeforeItsSlotIsPublished()
	{
		MidiHandoffQueue<4> queue; MidiChannelOverflow overflow;
		for (std::uint32_t id = 1; id <= 4; ++id) { HandoffMidiEvent e; e.offset = id; QVERIFY(queue.push(e)); }
		const auto ignore = [](const HandoffMidiEvent&) { return true; };
		std::vector<int> cuts;
		const auto cut = [&cuts](int channel) { cuts.push_back(channel); return true; };
		drainMidi(queue, overflow, 4, ignore, cut);
		overflow.recordWithPublicationHooks(3, 4, [] {}, [&]
			{
				HandoffMidiEvent note; note.offset = 5;
				QVERIFY(queue.push(note));
				drainMidi(queue, overflow, 1, ignore, cut, 1);
				QCOMPARE(queue.consumed(), std::uint64_t{4}); // the budget went to the cut, not to the note
			}, [] {});
		QCOMPARE(cuts, std::vector<int>{3});
	}

	//! Cluster new-p9-504: closePlugin() must delete the manage window it owns
	//! (p_subWindow), not only clear the pointer. The real
	//! ManageVestigeInstrumentView cannot be built here - its constructor needs the
	//! main window (getGUI()->mainWindow()->addWindowedWidget, Vestige.cpp) - so a
	//! QPointer-watched QObject sentinel stands in for it: closePlugin() must
	//! destroy whatever p_subWindow points at, exactly as ~VestigeInstrument and
	//! VestigeInstrumentView::openPlugin() already do. Without the fix the
	//! sentinel survives with a dangling instrument pointer.
	void closePluginDeletesTheManageWindow()
	{
		auto sentinel = new QObject;
		QPointer<QObject> watched(sentinel);
		QPointer<QWidget> parentSentinel(new QWidget);
		sentinel->setParent(parentSentinel.data());

		m_instrument->p_subWindow = sentinel;
		m_instrument->closePlugin();

		QVERIFY2(m_instrument->p_subWindow == nullptr,
			"closePlugin() left the manage-window pointer set");
		QVERIFY2(watched.isNull(),
			"closePlugin() dropped the manage-window pointer without deleting "
			"the manage window: it outlives the instrument with a dangling "
			"instrument pointer (cluster new-p9-504)");
		delete parentSentinel.data();
	}

	//! A producer that raises its stamp and publishes its slot after the consumer read the slot occupancy (0) but before
	//! it read the raised stamp: the consumer reads the stamp last, so the refusal is seen and its cut is due.
	void theRaisedStampIsReadAfterTheSlotOccupancy()
	{
		MidiHandoffQueue<4> queue; MidiChannelOverflow overflow;
		for (std::uint32_t id = 1; id <= 4; ++id) { HandoffMidiEvent e; e.offset = id; QVERIFY(queue.push(e)); }
		drainMidi(queue, overflow, 4, [](const HandoffMidiEvent&) { return true; }, [](int) { return true; });
		const auto cut = overflow.dueCutWithTestHook(3, queue.consumed(), [&] { overflow.record(3, 4); });
		QCOMPARE(cut.effective, std::uint64_t{5});
		QVERIFY(cut.due);
	}

	//! A note that arrives while no plug-in is loaded must not wait for the next plug-in: the period that
	//! finds no plug-in discards it.
	void aNoteQueuedWithoutAPluginIsDiscarded()
	{
		acceptMidiAsIfLoaded(*m_instrument);
		static_cast<void>(drain());
		QVERIFY(m_instrument->m_plugin == nullptr);
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 2, 61, 100), TimePos(0)));
		QVERIFY2(m_instrument->m_midiHandoff.enqueued() > m_instrument->m_midiHandoff.consumed(),
			"the note was not queued");

		processOnePeriod();

		const auto delivered = drain();
		QVERIFY2(delivered.events.empty() && delivered.cuts.empty(),
			"a note queued while no plug-in is loaded is kept for the next plug-in");
	}

	//! Closing a plug-in drops what is still pending for it: queued notes and the cuts of an overflowed queue.
	void closingThePluginDiscardsPendingMidi()
	{
		acceptMidiAsIfLoaded(*m_instrument);
		static_cast<void>(drain());
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 4, 62, 100), TimePos(0)));
		overflowTheQueueOnChannel(7);

		m_instrument->closePlugin();

		const auto delivered = drain();
		QVERIFY2(delivered.events.empty() && delivered.cuts.empty(),
			"pending MIDI of a closed plug-in reaches its replacement");
	}

	//! MIDI produced while no plug-in is published (before the first load, or during a load that has not published
	//! yet) is dropped where it is produced: it never enters the queue, so nothing has to be discarded later.
	void midiSentWhileNoPluginIsPublishedIsDroppedWhereItIsProduced()
	{
		acceptMidiAsIfLoaded(*m_instrument);
		m_instrument->closePlugin(); // the gate closes, as during a load that has not published yet
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 6, 63, 100), TimePos(0)));
		clickTurnOffAllNotes();

		QVERIFY2(m_instrument->m_midiHandoff.enqueued() == m_instrument->m_midiHandoff.consumed(),
			"MIDI produced while no plug-in is published entered the queue");
		const auto delivered = drain();
		QVERIFY2(delivered.events.empty() && delivered.cuts.empty(),
			"MIDI produced while no plug-in is published reaches the next plug-in");
	}

	//! A note sent during a load is not for the plug-in that gets published: only the one sent after is.
	void aPublishedPluginReceivesOnlyMidiSentAfterPublication()
	{
		m_instrument->closePlugin();
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 8, 50, 100), TimePos(0))); // arrives during the load
		acceptMidiAsIfLoaded(*m_instrument);
		QVERIFY(m_instrument->handleMidiEvent(
			MidiEvent(MidiNoteOn, 8, 51, 100), TimePos(0)));

		const auto delivered = drain();
		QCOMPARE(delivered.events.size(), std::size_t{1});
		QCOMPARE(delivered.events[0].param1, std::int16_t{51});
		QVERIFY(delivered.cuts.empty());
	}

private:
	//! Presses the instrument view's "Turn off all notes" button.
	void clickTurnOffAllNotes()
	{
		// The view needs a parent with a parent of its own: the instrument view
		// walks that chain to find the instrument track window, and it copes
		// with not finding one.
		auto* root = new QWidget();
		auto* middle = new QWidget(root);
		auto* view = new gui::VestigeInstrumentView(m_instrument.get(), middle);
		// The product's own path: Plugin::createView() hands the model to the
		// finished view, and that is where the view learns its instrument.
		view->setModel(m_instrument.get());

		QPushButton* button = nullptr;
		const auto buttons = view->findChildren<QPushButton*>();
		for (auto* candidate : buttons)
		{
			if (candidate->text().contains(QStringLiteral("Turn off all")))
			{
				button = candidate;
				break;
			}
		}
		QVERIFY2(button != nullptr, "the instrument view has no \"Turn off all notes\" button");
		button->click();

		// The view first: its destructor walks the parent chain to find the
		// instrument track window, so the chain has to be intact while it goes.
		delete view;
		delete root;
	}

	//! What the button sent for every MIDI channel.
	std::array<ChannelCoverage, 16> coverage(const Delivered& delivered) const
	{
		std::array<ChannelCoverage, 16> result;
		for (const auto& event : delivered.events)
		{
			const auto channel = static_cast<std::size_t>(event.channel);
			if (channel >= result.size()) { continue; }
			if (isAllNotesOff(event)) { result[channel].allNotesOff = true; }
			else if (event.type == MidiNoteOff && event.param1 >= 0 && event.param1 < 128)
			{
				result[channel].noteOff[static_cast<std::size_t>(event.param1)] = true;
			}
		}
		// A channel the overflow path had to cut is cut as well.
		for (const int channel : delivered.cuts)
		{
			result[static_cast<std::size_t>(channel)].allNotesOff = true;
		}
		return result;
	}

	//! One processed period of the instrument; processImpl() ignores the buffers.
	void processOnePeriod()
	{
		const PlanarBufferView<const float> in{nullptr, ch_cnt_t{0}, f_cnt_t{0}};
		const PlanarBufferView<float> out{nullptr, ch_cnt_t{0}, f_cnt_t{0}};
		static_cast<void>(m_instrument->processImpl(in, out));
	}

	//! Queues one more note-on than the queue holds, so the last one is refused and its channel is recorded.
	void overflowTheQueueOnChannel(int channel)
	{
		const auto capacity = m_instrument->m_midiHandoff.capacity();
		for (std::size_t i = 0; i <= capacity; ++i)
		{
			m_instrument->handleMidiEvent(
				MidiEvent(MidiNoteOn, static_cast<int8_t>(channel), 40, 100), TimePos(0));
		}
	}

	//! The events the plug-in receives in one period, drained the way
	//! VestigeInstrument::processImpl() drains them.
	Delivered drain()
	{
		Delivered delivered;
		drainMidi(m_instrument->m_midiHandoff, m_instrument->m_midiOverflow,
			m_instrument->m_midiHandoff.capacity(),
			[&delivered](const HandoffMidiEvent& event) -> bool
			{
				delivered.events.push_back(event);
				return true;
			},
			[&delivered](int channel) -> bool
			{
				delivered.cuts.push_back(channel);
				return true;
			});
		return delivered;
	}

	InstrumentTrack* m_track = nullptr;
	std::unique_ptr<VestigeInstrument> m_instrument;
};

QTEST_MAIN(VestigeMidiHandoffTest)

#include "VestigeMidiHandoffTest.moc"
