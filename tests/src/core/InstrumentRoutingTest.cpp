/*
 * InstrumentRoutingTest.cpp - 0.5.0 F2: the engine halves of MX-114 (output
 * buses, MIDI parts), MX-112 (the zones' every-match lookup) and MX-120 (the
 * voice pool, the per-voice fields' persistence).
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

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include <QDomDocument>
#include <QDomElement>
#include <QTextStream>

#include "Instrument.h"
#include "MidiClip.h"
#include "MidiEvent.h"
#include "MidiPlayback.h"
#include "InstrumentOutputBus.h"
#include "LmmsTypes.h"
#include "Song.h"
#define private public // This TU checks slot publication and installs an in-process instrument probe.
#include "InstrumentTrack.h"
#include "InstrumentOutputBuses.h"
#undef private
#include "InstrumentMidiParts.h"
#include "ModulationLayer.h"
#include "ModulationVoices.h"
#include "RackTestSupport.h"
#include "RackZones.h"

using namespace racktest;

namespace lmms
{

LMMS_EXPORT void resetMixerIndexLookupCountsForTesting();
LMMS_EXPORT auto mixerIndexCacheHitsForTesting() -> int;
LMMS_EXPORT auto mixerIndexFallbacksForTesting() -> int;

} // namespace lmms

namespace
{

const Plugin::Descriptor s_trackNotesProbeDescriptor{
	"instrumenttracknotesprobe", "InstrumentTrack notes probe", "Test probe",
	"Zene Studio test suite", 0x0100, Plugin::Type::Instrument, nullptr, nullptr, nullptr};

class TrackNotesProbe final : public Instrument
{
public:
	explicit TrackNotesProbe(InstrumentTrack* track) : Instrument(track, &s_trackNotesProbeDescriptor)
	{
		m_buses.setLayout({{QStringLiteral("Main"), 2, 0}, {QStringLiteral("Aux"), 2, 2}});
	}

	QString nodeName() const override { return QStringLiteral("instrumenttracknotesprobe"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }
	InstrumentOutputBuses* outputBuses() override { return &m_buses; }
	bool handleMidiEvent(const MidiEvent& event, const TimePos&, f_cnt_t) override
	{
		m_events.push_back(event);
		return true;
	}

	InstrumentOutputBuses& buses() { return m_buses; }
	const std::vector<MidiEvent>& events() const { return m_events; }

protected:
	void playNoteImpl(NotePlayHandle*, std::span<SampleFrame>) override {}

private:
	InstrumentOutputBuses m_buses;
	std::vector<MidiEvent> m_events;
};

class TrackNotesProbeInstall
{
public:
	explicit TrackNotesProbeInstall(InstrumentTrack& track) : m_track(track), m_original(track.m_instrument),
		m_probe(new TrackNotesProbe(&track))
	{
		m_track.m_instrument = m_probe;
	}
	~TrackNotesProbeInstall()
	{
		m_track.m_instrument = m_original;
		delete m_probe;
	}
	TrackNotesProbe* get() const { return m_probe; }

private:
	InstrumentTrack& m_track;
	Instrument* m_original;
	TrackNotesProbe* m_probe;
};

//! A channel of the mixer, created for this test: its index and persistent id.
struct TestChannel
{
	int index = -1;
	int id = -1;
};

TestChannel newChannel()
{
	TestChannel channel;
	channel.index = Engine::mixer()->createChannel();
	channel.id = Engine::mixer()->mixerChannel(channel.index)->id();
	return channel;
}

void silenceChannel(int index)
{
	MixerChannel* channel = Engine::mixer()->mixerChannel(index);
	channel->m_bus.silenceAllChannels();
	channel->m_hasInput = false;
}

template <typename Changed>
bool routeMutationEscapesRenderPeriod(InstrumentOutputBuses& buses, int channelId, Changed changed)
{
	AudioEngine* engine = Engine::audioEngine();
	engine->requestChangeInModel();
	std::atomic<bool> started{false};
	std::thread mutation([&buses, channelId, &started] {
		started.store(true, std::memory_order_release);
		buses.route(1, channelId);
	});
	while (!started.load(std::memory_order_acquire)) { std::this_thread::yield(); }

	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
	while (!changed() && std::chrono::steady_clock::now() < deadline) { std::this_thread::yield(); }
	const bool escaped = changed();
	engine->doneChangeInModel();
	mutation.join();
	return escaped;
}

//! One track's saved <track> element as text, the form InstrumentLayers::insertLayer() reads.
QString savedTrackXml(InstrumentTrack* track)
{
	QDomDocument doc;
	QDomElement wrapper = doc.createElement(QStringLiteral("layer"));
	doc.appendChild(wrapper);
	QDomElement saved = track->saveState(doc, wrapper);
	QString xml;
	QTextStream stream(&xml);
	saved.save(stream, -1);
	return xml;
}

//! Four planar channels of one period: main L/R silent, bus 1 at (0.5, -0.25).
struct PlanarBlock
{
	explicit PlanarBlock(f_cnt_t frames) :
		data(4, std::vector<float>(static_cast<std::size_t>(frames), 0.0f))
	{
		std::fill(data[2].begin(), data[2].end(), 0.5f);
		std::fill(data[3].begin(), data[3].end(), -0.25f);
		for (std::size_t c = 0; c < 4; ++c) { pointers[c] = data[c].data(); }
	}
	std::vector<std::vector<float>> data;
	const float* pointers[4] = {};
};

RackZone zoneOf(int lowKey, int highKey, int lowVelocity, int highVelocity, int chain)
{
	RackZone zone;
	zone.lowKey = lowKey;
	zone.highKey = highKey;
	zone.lowVelocity = lowVelocity;
	zone.highVelocity = highVelocity;
	zone.chain = chain;
	return zone;
}

} // namespace

class InstrumentRoutingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();

	void cleanupTestCase();

	//! A layer track follows the owning track's base note, including after a save/load restore.
	void layerTracksFollowBaseNoteChanges();

	//! A preset omits project mixer routes, while a project without this node still resets old routes.
	void presetWithoutOutputBusNodeKeepsRoutes();

	//! Multi-tick advancement is normal; only an actual seek or clip-loop rewind resends a held value.
	void controllerLaneDoesNotResendAcrossMultiTickAdvances();

	//! A muted clip's held controller state must be restored when it starts playing again.
	void controllerLaneResendsAfterClipUnmute();

	//! Note activity must reach GUI receivers through polling, not queued Qt signals from the event thread.
	void midiNoteActivityDoesNotQueueQtSignalsFromTheEventThread();

	//! MX-114: the main bus is never routed, an inactive bus is enabled through the host's hook, and a routed
	//! bus's channels arrive in its mixer channel - nothing reaches it while the track is muted.
	void outputBusesRouteAndDeliver();

	//! Cluster new-p18-39: a layer's mute and level (its audio bus gain) reach the routed extra buses too.
	void outputBusesFollowTheLayerMix();

	//! A master route (mixer index zero) is cached after its first lookup.
	void outputBusMasterIndexIsCached();

	//! Audio buffered in a bus's delay line before it was unrouted must not emerge after it is routed again.
	void outputBusReroutedDelayLineStartsEmpty();

	//! A newly routed Slot must not become visible to the render worker before the model guard.
	void outputBusSlotPublicationWaitsForRenderPeriod();

	//! MX-114: routes are saved by channel id and read back; a document without them clears them.
	void outputBusRoutesSurviveSaveAndLoad();

	//! A route belonging to a bus removed by a smaller host layout is discarded.
	void outputBusShrinkClearsRoutesFromRemovedBuses();

	//! A route for a bus absent from the loaded layout remains saved for a later layout.
	void outputBusDeferredRoutesSurviveSaveBeforeLayoutAppears();

	//! A loaded route for a bus outside the current layout must not expose a render buffer.
	void outputBusBufferRejectsBusOutsideCurrentLayout();

	//! The fixed slot array's last valid index works, and layout overflow cannot reach it.
	void outputBusCapacityRemainsBounded();

	void malformedOutputBusChannelIsIgnored();

	//! MX-114: without parts every note keeps its channel; with parts, first match wins, the note-off
	//! follows its note-on, and channel-wide messages reach every part's channel.
	void midiPartsPickChannels();

	//! MX-114: a note-on made after the parts were cleared forgets the channel an earlier note-on of its key used,
	//! so its note-off keeps its own fallback channel; a note that started on a part still ends on that part.
	void midiPartsForgetChannelAfterClear();
	void midiPartsUseTheTrackBaseVelocity();

	//! MX-120 with MX-114: a retrigger that lands on another part's channel releases the old channel, so the
	//! per-voice modulator's voice on that channel ends with it instead of running until the pool is cleared.
	void retriggerOnAnotherPartEndsThePreviousChannelsVoice();

	//! A project <zone> naming a MIDI channel outside 0..15 is discarded when the parts load, so no note is sent
	//! on a channel the engine cannot address; the last valid channel (15) still routes, and a reload replaces.
	void midiPartsRefuseChannelsOutsideTheRange();

	//! MX-112: a layer rack stacks - matchMask reports every matching chain, resolve() still the first zone.
	void zonesReportEveryMatch();

	//! MX-120: one voice per (track, channel, key); a retrigger restarts it; the fixed pool drops, never grows.
	void voicePoolIsFixed();

	//! A pool clear must not free a slot a note-on is still filling: the slot stays that worker's until
	//! it publishes, so two claims cannot land on it (clear() runs on the control thread while audio
	//! workers are in noteOn()).
	void clearingThePoolDoesNotHandOutAHalfFilledSlot();

	//! A note whose claim spans a clear belongs to the pool the clear retired: it never becomes a voice
	//! of the new pool, and a cleared pool hands out every slot again.
	void aClaimThatSpansAClearStaysOutOfThePool();

	//! A worker whose generation snapshot predates a clear must not reclaim (and overwrite) a voice a newer
	//! worker published after it.
	void aStaleClaimSnapshotCannotTakeANewerVoice();

	//! A voice read that spans the free and re-claim of its own slot (same pool generation) is refused:
	//! the copy would mix the fields of two notes. A fresh read then returns the new note whole.
	void aVoiceReadAcrossAReuseOfItsSlotIsRefused();

	//! MX-120: a modulator's per-voice flag and a route's track address survive the project file; a
	//! modulator without them writes neither attribute (existing projects keep their bytes).
	void perVoiceFieldsRoundTrip();
};

// cluster new-p15-82: defined here rather than in InstrumentRoutingTestParts1.h, whose code lines are at the
// file-length ratchet's limit.
void InstrumentRoutingTest::retriggerOnAnotherPartEndsThePreviousChannelsVoice() {
	// A held key retriggered at a velocity another part claims. The note-off goes to the old channel, so the
	// per-voice modulator's voice on that channel ends with it; the releases end the new one.
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(track != nullptr);
	TrackNotesProbeInstall probe(*track);
	// Quiet notes (velocity 40 is note volume 62) on channel 1, loud ones (velocity 100 is 156) on channel 2.
	track->midiParts().zones().addZone(zoneOf(0, 127, 0, 100, 1));
	track->midiParts().zones().addZone(zoneOf(0, 127, 101, 200, 2));
	auto& modulation = Engine::getSong()->modulationLayer();
	modulation.edit([trackId = track->id()](ModulationLayer&, ModulationRuntime& runtime) {
		runtime = ModulationRuntime{};
		runtime.sourceCount = 1;
		runtime.sources[0].triggerTrack = trackId;
		runtime.sources[0].perVoice = true;
		return true;
	});
	QCOMPARE(modulation.voices().activeCount(), 0);

	track->processOutEvent(MidiEvent(MidiNoteOn, 0, 60, 40));
	QCOMPARE(modulation.voices().activeCount(), 1);
	track->processOutEvent(MidiEvent(MidiNoteOn, 0, 60, 100));  // another part: channel 1 -> 2
	// The retrigger released channel 1: only the voice of the note now on channel 2 remains.
	QCOMPARE(modulation.voices().activeCount(), 1);
	// Two note-ons are two held notes (aStrayNoteOffDoesNotReleaseAnOverlappingVoice), so the key is released
	// twice; the second release ends the note on channel 2, and no voice the retrigger left is still running.
	track->processOutEvent(MidiEvent(MidiNoteOff, 0, 60, 0));
	track->processOutEvent(MidiEvent(MidiNoteOff, 0, 60, 0));
	QCOMPARE(modulation.voices().activeCount(), 0);

	// What the instrument saw: the retrigger released channel 1 and played on channel 2, and the release ended it.
	const std::vector<MidiEvent>& events = probe.get()->events();
	QCOMPARE(events.size(), std::size_t{4});
	QCOMPARE(static_cast<int>(events[0].channel()), 1);
	QCOMPARE(static_cast<int>(events[1].channel()), 1);
	QCOMPARE(static_cast<int>(events[2].channel()), 2);
	QCOMPARE(static_cast<int>(events[3].channel()), 2);

	modulation.edit([](ModulationLayer& layer, ModulationRuntime& runtime) {
		layer.clear();
		runtime = ModulationRuntime{};
		return true;
	});
}

void InstrumentRoutingTest::layerTracksFollowBaseNoteChanges() {
	auto* owner = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* source = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(owner != nullptr);
	QVERIFY(source != nullptr);
	const QString xml = savedTrackXml(source);
	QVERIFY(!xml.isEmpty());

	owner->baseNoteModel()->setValue(60);
	QCOMPARE(owner->layers().insertLayer(1, xml), 1);
	InstrumentTrack* layer = owner->layers().layer(1);
	QVERIFY(layer != nullptr);
	QCOMPARE(layer->baseNoteModel()->value(), 60);

	owner->baseNoteModel()->setValue(57);
	QCOMPARE(layer->baseNoteModel()->value(), 57);

	// The save/load path adopts the layer again; the reloaded track must follow changes too.
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("trackcontainer"));
	doc.appendChild(root);
	const QDomElement saved = owner->saveState(doc, root);
	owner->restoreState(saved);
	InstrumentTrack* reloaded = owner->layers().layer(1);
	QVERIFY(reloaded != nullptr);
	QCOMPARE(reloaded->baseNoteModel()->value(), 57);
	owner->baseNoteModel()->setValue(55);
	QCOMPARE(reloaded->baseNoteModel()->value(), 55);

	// Removing the layer leaves the owner's model intact.
	QVERIFY(owner->layers().removeLayer(1));
	owner->baseNoteModel()->setValue(69);
	QCOMPARE(owner->baseNoteModel()->value(), 69);
}

// cluster new-p18-39: defined here, not in InstrumentRoutingTestParts1.h, which is at the file-length ratchet.
void InstrumentRoutingTest::outputBusesFollowTheLayerMix() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(track != nullptr);
	const TestChannel target = newChannel();
	InstrumentOutputBuses buses;
	buses.setLayout({{QStringLiteral("Main"), 2, 0}, {QStringLiteral("Aux"), 2, 2}});
	QVERIFY(buses.route(1, target.id));
	const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
	PlanarBlock block(frames);
	const MixerChannel* channel = Engine::mixer()->mixerChannel(target.index);

	InstrumentLayers::Mix mix;
	mix.muted = true;
	QVERIFY(track->layers().setMix(0, mix));
	silenceChannel(target.index);
	buses.deliver(block.pointers, 4, frames, track->audioBusHandle()->gain());
	QVERIFY(!channel->m_hasInput);  // the muted layer's routed bus stays silent

	mix.muted = false;
	QVERIFY(track->layers().setMix(0, mix));
	buses.deliver(block.pointers, 4, frames, track->audioBusHandle()->gain());
	QVERIFY(channel->m_hasInput);
	QCOMPARE(channel->m_buffer[frames - 1][0], 0.5f);

	silenceChannel(target.index);
	buses.deliver(block.pointers, 4, frames, 0.5f);  // a layer at half level: its routed bus is halved
	QCOMPARE(channel->m_buffer[frames - 1][0], 0.25f);
	QCOMPARE(channel->m_buffer[frames - 1][1], -0.125f);
	silenceChannel(target.index);
}
#include "InstrumentRoutingTestParts1.h"
#include "InstrumentRoutingTestParts2.h"

//! A voice read that spans the free and re-claim of its own slot is refused: the slot's state word is
//! identical in both notes (same pool generation), yet the copied fields belong to two different notes.
void InstrumentRoutingTest::aVoiceReadAcrossAReuseOfItsSlotIsRefused() {
	ModulationVoices voices;
	voices.noteOn(7, 0, 60, 1.0);
	ModulationVoice v;
	int found = -1;
	for (int i = 0; i < ModulationVoices::VoiceCount; ++i) {
		if (voices.voice(i, &v)) { found = i; break; }
	}
	QVERIFY2(found >= 0, "the first note is not a live voice");
	QCOMPARE(v.track, 7);

	const ModulationVoices::Slot& slot = voices.m_slots[static_cast<std::size_t>(found)];
	ModulationVoices::ReadMark mark;
	QVERIFY(voices.beginRead(slot, &mark));

	// The reader copies the first half of the voice ...
	ModulationVoice copy;
	copy.track = slot.track.load();
	copy.channel = slot.channel.load();

	// ... then a worker ends that note and another note takes the same slot.
	voices.noteOff(7, 0, 60);
	voices.noteOn(9, 1, 62, 2.0);
	int thatSlot = -1;
	for (int i = 0; i < ModulationVoices::VoiceCount; ++i) {
		if (voices.voice(i, &v) && v.track == 9) { thatSlot = i; break; }
	}
	QVERIFY2(thatSlot >= 0, "the second note is not a live voice");
	QCOMPARE(thatSlot, found);  // the slot was reused

	// The reader copies the second half: note 7's track/channel with note 9's key/start.
	copy.key = slot.key.load();
	copy.startedAt = slot.startedAt.load();
	QCOMPARE(copy.track, 7);
	QCOMPARE(copy.key, 62);  // the copy mixes the two notes

	QVERIFY2(!ModulationVoices::endRead(slot, mark),
		"a voice read that spanned a free and re-claim of its slot was accepted: it mixes two notes' fields");

	// A fresh read returns the new note whole.
	ModulationVoice fresh;
	QVERIFY(voices.voice(found, &fresh));
	QCOMPARE(fresh.track, 9);
	QCOMPARE(fresh.channel, 1);
	QCOMPARE(fresh.key, 62);
	QCOMPARE(fresh.startedAt, 2.0);
}

QTEST_GUILESS_MAIN(InstrumentRoutingTest)
#include "InstrumentRoutingTest.moc"
