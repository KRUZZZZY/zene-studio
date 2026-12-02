/*
 * LayerRoutedBusMixTest.cpp - cluster new-p18-39: a layer's mute, solo and level reach its routed extra output buses.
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

/*
 * WHAT THIS PROVES
 * ----------------
 * The subject is the in-tree CLAP fixture's multi-output class (tests/data/clap-test-plugin/clap-test-instrument.c:
 * a main port and an Aux port at half level, one voice = 0.25), loaded through the real ClapInstrument onto a track
 * and onto a layer of it. Each Aux bus is routed to a mixer channel of its own. The layer mix is set only through
 * InstrumentLayers::setMix, the song plays a bar-long note, and AudioEngine::renderNextPeriod runs the host's
 * processImpl -> InstrumentOutputBuses::deliver. The channel's pre-fader peak is the measurement. Without the fix
 * the host delivered an Aux bus at full level whatever the layer mix said. Nothing here uses an API the fix adds.
 */

#include <QtTest>

#include <QFileInfo>

#include <utility>

#include "AudioEngine.h"
#include "AudioDevice.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentOutputBuses.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PluginFactory.h"
#include "Song.h"
#include "Track.h"

#ifndef CLAP_TEST_INSTRUMENT_DIR
#define CLAP_TEST_INSTRUMENT_DIR ""
#endif

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The dev-<n> id plugin.list gives the CLAP class @a clapId, or empty.
QString clapDevice(const QString& clapId)
{
	const ControlResult listed = run(QStringLiteral("plugin.list"), {{QStringLiteral("format"), QStringLiteral("clap")}});
	for (const QJsonValue& entry : listed.result.value(QStringLiteral("devices")).toArray())
	{
		const QJsonObject device = entry.toObject();
		if (device.value(QStringLiteral("clap_id")).toString() == clapId) { return device.value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! A new instrument track carrying @a device (through plugin.load) and a bar-long note at tick 0.
InstrumentTrack* addPlayingTrack(const QString& device)
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	if (track == nullptr) { return nullptr; }
	const ControlResult loaded = run(QStringLiteral("plugin.load"),
		{{QStringLiteral("target"), control::trackIdOf(track)}, {QStringLiteral("device"), device}});
	if (!loaded.ok) { return nullptr; }
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(DefaultTicksPerBar), TimePos(0), 60), false);
	return track;
}

//! True when this build has the CLAP host module and the fixture, and the plug-in scan points at the fixture.
bool clapFixtureAvailable()
{
	const QString dir = QStringLiteral(CLAP_TEST_INSTRUMENT_DIR);
	if (getPluginFactory()->pluginInfo("clapinstrument").isNull() || dir.isEmpty() || !QFileInfo::exists(dir)) { return false; }
	ConfigManager::inst()->setVSTDir(dir);
	return true;
}

//! Cluster new-p18-39: a track and one layer, both the CLAP fixture's multi-output class, each with its Aux
//! bus routed to a channel of its own. Real hosts (ClapInstrument::processImpl) deliver those buses, and the
//! layer mix is set through InstrumentLayers::setMix, so what the channels hear is the whole product path.
struct LayerBusRig
{
	InstrumentTrack* base = nullptr;
	InstrumentTrack* layer = nullptr;
	int baseChannel = -1;
	int layerChannel = -1;

	static int routedChannel(InstrumentTrack* track)
	{
		Mixer* mixer = Engine::mixer();
		const int index = mixer->createChannel();
		InstrumentOutputBuses* buses = track->instrument()->outputBuses();
		const bool routed = buses != nullptr && buses->route(1, mixer->mixerChannel(index)->id());
		return routed ? index : -1;
	}

	bool build(const QString& device)
	{
		Engine::getSong()->clearProject();
		qunsetenv("CLAP_TEST_INSTRUMENT_LATENCY");
		base = addPlayingTrack(device);
		if (base == nullptr) { return false; }
		const ControlResult added = run(QStringLiteral("rack.layer_add"),
			{{QStringLiteral("target"), control::trackIdOf(base)}, {QStringLiteral("device"), device}});
		layer = added.ok ? base->layers().layer(1) : nullptr;
		if (layer == nullptr) { return false; }
		baseChannel = routedChannel(base);
		layerChannel = routedChannel(layer);
		return baseChannel >= 0 && layerChannel >= 0;
	}

	//! The channel's pre-fader peak (left) over the last rendered period: the fixture writes a constant, and the
	//! mixer's meters keep it after the period's buffers are recycled (a silent channel reads exactly 0).
	static float heard(int channel)
	{
		return Engine::mixer()->mixerChannel(channel)->m_livePeakLeft.get();
	}

	//! Plays the song a few periods, so each routed bus has delivered; the heard levels are read before the stop.
	std::pair<float, float> play()
	{
		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		for (int period = 0; period < 4; ++period) { Engine::audioEngine()->renderNextPeriod(); }
		const std::pair<float, float> levels{heard(baseChannel), heard(layerChannel)};
		song->stop();
		for (int period = 0; period < 8; ++period) { Engine::audioEngine()->renderNextPeriod(); }
		return levels;
	}

	//! Sets layer @a index's mix through the layers' own setMix; false when it is refused.
	bool mix(int index, bool muted, bool solo, float level) const
	{
		InstrumentLayers::Mix mixState;
		mixState.muted = muted;
		mixState.solo = solo;
		mixState.level = level;
		return base->layers().setMix(index, mixState);
	}
};

//! One voice (0.25) times the fixture's Aux scale (0.5): what an unattenuated routed Aux bus carries.
constexpr float AuxLevel = 0.125f;

//! A muted layer's Aux is silent, the track's is untouched; a half-level layer's Aux is halved.
void checkLayerMuteAndLevel(LayerBusRig& rig)
{
	QVERIFY(rig.mix(1, true, false, 1.0f));
	auto heard = rig.play();
	QCOMPARE(heard.first, AuxLevel);
	QCOMPARE(heard.second, 0.0f);
	QVERIFY(rig.mix(1, false, false, 0.5f));
	heard = rig.play();
	QCOMPARE(heard.first, AuxLevel);
	QCOMPARE(heard.second, AuxLevel * 0.5f);
}

//! Layer 0's Aux is silent while another layer solos (and when it is muted itself); the soloist stays audible.
void checkLayerSolo(LayerBusRig& rig)
{
	QVERIFY(rig.mix(1, false, true, 1.0f));
	auto heard = rig.play();
	QCOMPARE(heard.first, 0.0f);
	QCOMPARE(heard.second, AuxLevel);
	QVERIFY(rig.mix(1, false, false, 1.0f));
	QVERIFY(rig.mix(0, true, false, 1.0f));
	heard = rig.play();
	QCOMPARE(heard.first, 0.0f);
	QCOMPARE(heard.second, AuxLevel);
}

} // namespace

class LayerRoutedBusMixTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // the build's host modules
#endif
		qunsetenv("CLAP_TEST_INSTRUMENT_LATENCY");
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

	/*! Cluster new-p18-39: a layer's mute, solo and level reach its routed extra output bus. The CLAP fixture's
	 *  multi-output class is the real host: a track and one layer each route Aux to a channel of their own, the
	 *  layer mix is set through InstrumentLayers::setMix, and the song is rendered. Without the fix the hosts
	 *  deliver the Aux bus at full level whatever the layer mix says (they only honour the track's own mute).
	 *  A build without the CLAP module or fixture has no real host to drive and the case has nothing to run. */
	void routedOutputBusFollowsTheLayerMix()
	{
		if (!clapFixtureAvailable()) { return; }
		LayerBusRig rig;
		QVERIFY(rig.build(clapDevice(QStringLiteral("org.lmms.test.clap-instrument-multiout"))));
		const auto unity = rig.play();
		QCOMPARE(unity.first, AuxLevel);  // the fixture works and both buses are audible at unity
		QCOMPARE(unity.second, AuxLevel);
		checkLayerMuteAndLevel(rig);
		checkLayerSolo(rig);
	}
};

QTEST_GUILESS_MAIN(LayerRoutedBusMixTest)
#include "LayerRoutedBusMixTest.moc"
