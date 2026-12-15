/*
 * BounceMixerDependencyTest.cpp - what a queued bounce's mixer dependency set covers, case by case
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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

/*! Cluster new-p14-49, the dependency set itself. A bounce renders a serialised copy of the session in a
 *  child process, so the mixer channels its audio runs through are baked into the file it lands, and the stale
 *  check has to compare exactly those - no more, no less. Each case here pins one rule of that set:
 *
 *   - a hosted instrument's routed extra output bus is on the path, outside the track's own route (MX-114);
 *   - a channel that only sends into the path is a dependency for the alignment it imposes (its chain's
 *     latency raises the path's summing point, src/core/Mixer.cpp:2260-2288), but its fader is not audio;
 *   - a switched-off send is a dependency for nothing (src/core/Mixer.cpp:2267-2272);
 *   - a strip's tooltip, its meter choice, its name, its colour and its position are not audio;
 *   - a VCA group no path channel is a member of cannot affect the render.
 *
 *  The two fixture modules (an effect, a multi-output instrument) are the build's own, added to the plugin
 *  search paths in initTestCase, before the factory's first scan.
 */

#include <QtTest>

#include <QColor>
#include <QDir>
#include <QJsonObject>

#include <algorithm>
#include <vector>

#include "ControlBounceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Song.h"
#include "Track.h"
#include "VcaGroup.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

Track* trackWithClip(const QString& name)
{
	Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
	track->setName(name);
	track->createClip(TimePos(0));
	return track;
}

//! A channel of its own, with the default send to the master, for a track to play into.
int routedChannel(Track* track)
{
	Mixer* mixer = Engine::mixer();
	const int index = mixer->createChannel();
	// The model's range is sized when the track is built, when the mixer still holds the master alone.
	track->mixerChannelModel()->setRange(0, static_cast<int>(mixer->numChannels()) - 1);
	track->mixerChannelModel()->setValue(index);
	return index;
}

QString channelIdOfIndex(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! True when the render's path runs through the channel at @a index.
bool covers(const control::RenderMixerState& captured, int index)
{
	const int id = Engine::mixer()->mixerChannel(index)->id();
	return std::find(captured.channels.begin(), captured.channels.end(), id) != captured.channels.end();
}

//! The mixer outlives a cleared project, so every case starts from the master alone.
void kickOutChannels()
{
	Mixer* mixer = Engine::mixer();
	while (mixer->numChannels() > 1) { mixer->deleteChannel(static_cast<mix_ch_t>(mixer->numChannels()) - 1); }
	for (VcaGroup* group : std::vector<VcaGroup*>(mixer->vcaGroups())) { mixer->deleteVcaGroup(group->id()); }
}

} // namespace

class BounceMixerDependencyTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QDir::addSearchPath(QStringLiteral("plugins"), QStringLiteral(ZENE_TEST_PLUGIN_DIR));
		QDir::addSearchPath(QStringLiteral("plugins"), QStringLiteral(ZENE_TEST_BUSES_INSTRUMENT_DIR));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		kickOutChannels();
	}

	/*! A hosted instrument's extra output bus plays into a channel of its own, outside the track's route, so
	 *  that channel's devices are in the bounce as much as the track's own channel's are. */
	void aRoutedOutputBusIsOnTheRenderPath()
	{
		auto* hosted = qobject_cast<InstrumentTrack*>(trackWithClip(QStringLiteral("Hosted")));
		QVERIFY(hosted != nullptr);
		Instrument* instrument = hosted->loadInstrument(QStringLiteral("buses_test_instrument"));
		QVERIFY2(instrument != nullptr && instrument->outputBuses() != nullptr,
			"the multi-output test instrument did not load");
		InstrumentOutputBuses* buses = instrument->outputBuses();
		QVERIFY(buses->busCount() > 1);
		const int busChannel = Engine::mixer()->createChannel();
		QVERIFY(buses->route(1, Engine::mixer()->mixerChannel(busChannel)->id()));

		const control::RenderMixerState captured = control::captureRenderMixer({hosted});
		QVERIFY2(covers(captured, busChannel), "the bus's channel is not on the render's path");
		QVERIFY(control::renderMixerChanged(captured).isEmpty());
		// What happens on that channel is in the file: the job may not land over it.
		Engine::mixer()->mixerChannel(busChannel)->m_volumeModel.setValue(0.5f);
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}

	/*! The alignment the path is delayed by is set by everything that sends into it, so an upstream channel's
	 *  chain latency is part of the render even when none of its audio is: its fader, which is not, is not. */
	void anIncomingSenderIsDependencyForLatencyOnly()
	{
		Track* source = trackWithClip(QStringLiteral("Aligned"));
		const int routed = routedChannel(source);
		const int upstream = Engine::mixer()->createChannel();
		QVERIFY(Engine::mixer()->createChannelSend(static_cast<mix_ch_t>(upstream), static_cast<mix_ch_t>(routed))
			!= nullptr);

		const control::RenderMixerState captured = control::captureRenderMixer({source});
		QVERIFY(covers(captured, routed));
		QVERIFY(!covers(captured, upstream));  // no audio of its own reaches the file
		Engine::mixer()->mixerChannel(upstream)->m_volumeModel.setValue(0.5f);
		QVERIFY2(control::renderMixerChanged(captured).isEmpty(),
			"an upstream fader is not audio and must not refuse the bounce");
		// Its channel delay moves the alignment everything downstream is pulled to: that is stale audio.
		Engine::mixer()->mixerChannel(upstream)->setOffsetFrames(64);
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}

	//! A switched-off send carries neither audio nor latency (src/core/Mixer.cpp:2267-2272): not a dependency.
	void aSwitchedOffSendIsNotADependency()
	{
		Track* source = trackWithClip(QStringLiteral("Switched"));
		const int routed = routedChannel(source);
		const int off = Engine::mixer()->createChannel();
		// Only the one route into the path: a new channel's default send to the master goes first.
		Engine::mixer()->deleteChannelSend(static_cast<mix_ch_t>(off), 0);
		QVERIFY(Engine::mixer()->createChannelSend(static_cast<mix_ch_t>(off), static_cast<mix_ch_t>(routed))
			!= nullptr);
		QVERIFY(run(QStringLiteral("mixer.send_enable"), {{QStringLiteral("channel"), channelIdOfIndex(off)},
			{QStringLiteral("to"), channelIdOfIndex(routed)}, {QStringLiteral("enabled"), false}}).ok);

		const control::RenderMixerState captured = control::captureRenderMixer({source});
		QVERIFY(!covers(captured, off));
		Engine::mixer()->mixerChannel(off)->setOffsetFrames(64);
		QVERIFY2(control::renderMixerChanged(captured).isEmpty(),
			"a switched-off route carries no audio and no latency, so it cannot refuse the bounce");
		// Switched on, it raises the path's alignment point: the render that ran without it is stale.
		QVERIFY(run(QStringLiteral("mixer.send_enable"), {{QStringLiteral("channel"), channelIdOfIndex(off)},
			{QStringLiteral("to"), channelIdOfIndex(routed)}, {QStringLiteral("enabled"), true}}).ok);
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}

	//! A strip's tooltip, its meter choice, its name and its position are display state: none of it is audio.
	void stripMetadataAndPositionAreNotAudio()
	{
		Track* source = trackWithClip(QStringLiteral("Decorative"));
		const int routed = routedChannel(source);
		Engine::mixer()->createChannel();  // so the routed strip has somewhere to move to
		const int routedId = Engine::mixer()->mixerChannel(routed)->id();
		const control::RenderMixerState captured = control::captureRenderMixer({source});
		QVERIFY(covers(captured, routed));

		QVERIFY(run(QStringLiteral("mixer.set_strip"), {{QStringLiteral("channel"), channelIdOfIndex(routed)},
			{QStringLiteral("note"), QStringLiteral("lead")},
			{QStringLiteral("meter_mode"), QStringLiteral("lufs")}}).ok);
		Engine::mixer()->mixerChannel(routed)->m_name = QStringLiteral("Lead");
		Engine::mixer()->mixerChannel(routed)->setColor(QColor(200, 30, 30));
		Engine::mixer()->moveChannelRight(static_cast<mix_ch_t>(routed));
		QCOMPARE(Engine::mixer()->mixerChannel(routed + 1)->id(), routedId);  // the strip's position did change
		QVERIFY2(control::renderMixerChanged(captured).isEmpty(),
			qPrintable(control::renderMixerChanged(captured)));
		// A fader is audio, and still refuses (found by its stable id, after the move).
		run(QStringLiteral("mixer.set_volume"), {{QStringLiteral("channel"), QStringLiteral("ch-%1").arg(routedId)},
			{QStringLiteral("volume"), 0.5}});
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}

	//! A VCA group scales only its own members: the gain of one no path channel is in cannot fail a bounce.
	void anIndependentVcaGroupIsNotADependency()
	{
		Track* source = trackWithClip(QStringLiteral("Grouped"));
		const int routed = routedChannel(source);
		const int elsewhere = Engine::mixer()->createChannel();
		VcaGroup* away = Engine::mixer()->createVcaGroup(QStringLiteral("Away"));
		QVERIFY(away->addMember(static_cast<mix_ch_t>(elsewhere)));
		VcaGroup* here = Engine::mixer()->createVcaGroup(QStringLiteral("Here"));
		QVERIFY(here->addMember(static_cast<mix_ch_t>(routed)));

		const control::RenderMixerState captured = control::captureRenderMixer({source});
		away->vcaModel()->setValue(0.5f);
		QVERIFY2(control::renderMixerChanged(captured).isEmpty(),
			"a group no path channel belongs to cannot change the render");
		here->vcaModel()->setValue(0.5f);
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}

	/*! Two strips downstream of the track's own, both fed by it and in one VCA group, trade places: neither the
	 *  routing nor any audio state changed, only the order the mixer serializes them in - so the bounce lands. */
	void swappingTwoPathStripsDoesNotRefuseTheBounce()
	{
		Track* source = trackWithClip(QStringLiteral("Swapped"));
		const int routed = routedChannel(source);
		const mix_ch_t busA = Engine::mixer()->createChannel();
		const mix_ch_t busB = Engine::mixer()->createChannel();
		Engine::mixer()->mixerChannel(busA)->setIsBus(true);
		QVERIFY(Engine::mixer()->createChannelSend(static_cast<mix_ch_t>(routed), busA) != nullptr);
		QVERIFY(Engine::mixer()->createChannelSend(static_cast<mix_ch_t>(routed), busB) != nullptr);
		VcaGroup* group = Engine::mixer()->createVcaGroup(QStringLiteral("Buses"));
		QVERIFY(group->addMember(busA));
		QVERIFY(group->addMember(busB));

		const control::RenderMixerState captured = control::captureRenderMixer({source});
		const int idA = Engine::mixer()->mixerChannel(busA)->id();
		QVERIFY(covers(captured, busA) && covers(captured, busB));
		Engine::mixer()->moveChannelRight(busA);
		QCOMPARE(Engine::mixer()->mixerChannel(busB)->id(), idA);  // the two strips did trade places
		QVERIFY2(control::renderMixerChanged(captured).isEmpty(),
			qPrintable(control::renderMixerChanged(captured)));
		// Audio state on either one is still caught, by its stable id, after the swap.
		Engine::mixer()->mixerChannel(busA)->m_volumeModel.setValue(0.5f);
		QVERIFY(!control::renderMixerChanged(captured).isEmpty());
	}
};

QTEST_GUILESS_MAIN(BounceMixerDependencyTest)

#include "BounceMixerDependencyTest.moc"
