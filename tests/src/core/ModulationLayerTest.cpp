/*
 * ModulationLayerTest.cpp - the ENGINE half of the #602 modulation layer: the
 *                           LFO arithmetic, the layer's own bounds, the target
 *                           resolver, the per-block relative write, the
 *                           allocation-free audio path and the persistence
 *                           round trip (docs/MODULATION.md).
 *
 * The SURFACE half - the ten registered commands, their schemas, their A16
 * classes and their inverses - is ControlModulatorCommandsTest.cpp. They are
 * two files for the same reason the rack group's are: this fork's file-length
 * ratchet measures a file as a unit.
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

#include <QDomDocument>
#include <QDomElement>
#include <QString>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <memory>
#include <new>

#include "AllocationProbe.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "EnvelopeAndLfoParameters.h"
#include "TempoMap.h"
#include "Engine.h"
#include "Mixer.h"
#include "ModulationLayer.h"
#include "ModulationTestSupport.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace modtest;

namespace
{

//! Restores a transport/tempo-map case to the no-map state it must leave the
//! shared fixture in, whatever the case itself did. The modulation layer is
//! reset by init(), but the tempo map and the frames-per-tick scalar are not.
struct ModulationSongRestore
{
	Song* song;
	int tempo;
	~ModulationSongRestore()
	{
		song->stop();
		song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; });
		song->setPlayPos(0, Song::PlayMode::Song);
		song->setTempo(tempo);
		Engine::updateFramesPerTick();
	}
};

//! One modulator at 1 Hz driving Gain by depth 0.25, with gain's base set
//! explicitly: init() resets the layer, not the parameter's value, and the
//! runtime captures the base when the route is bound.
bool bindTempoMapPhaseRoute(FloatModel** gain)
{
	*gain = gainModel();
	if (*gain == nullptr) { return false; }
	(*gain)->setValue(50.0f, false);
	Song* const song = Engine::getSong();
	return song->modulationLayer().edit([](ModulationLayer& layer, ModulationRuntime& runtime) {
		layer.clear();
		runtime = ModulationRuntime{};
		const int modulator = layer.addModulator(QStringLiteral("Phase"),
			sineAt(1.0f, 0.0f, false));
		if (modulator != 0) { return false; }
		if (layer.addRoute(modulator, routeOf("Gain", 0.25f)) != 0) { return false; }
		rebuildModulationRuntimeRestoring(layer, &runtime);
		return true;
	});
}

//! The project block a track route loads from (cluster new-p23-178): one named
//! route whose 'track' is \a track, everything else well formed.
QDomElement aTrackRouteDocument(QDomDocument& doc, const QString& track)
{
	QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
	doc.appendChild(root);
	QDomElement block = doc.createElement(QStringLiteral("modulator"));
	block.setAttribute(QStringLiteral("name"), QStringLiteral("Bound"));
	block.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
	block.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
	QDomElement route = doc.createElement(QStringLiteral("route"));
	route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
	route.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
	route.setAttribute(QStringLiteral("track"), track);
	block.appendChild(route);
	root.appendChild(block);
	return root;
}

} // namespace


class ModulationLayerTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
	}

	void cleanupTestCase() { teardownRackFixture(); }

	/*! Every test starts from a layer nobody has edited.
	 *
	 *  NOT Song::clearProject(): that rebuilds the mixer, and the fixture this
	 *  file shares with the rack group (RackTestSupport.h) is built once in
	 *  initTestCase - clearing the project would take the rack chain and its
	 *  two parameters out from under every test after the first.
	 */
	void init()
	{
		Engine::getSong()->modulationLayer().edit([](ModulationLayer& layer,
			ModulationRuntime& runtime) {
			layer.clear();
			runtime = ModulationRuntime{};
			return true;
		});
		Engine::projectJournal()->clearJournal();
	}

	//! A route is resolved through the rack lane's own addressing, so a
	//! modulator route and a macro target cannot disagree about what a
	//! parameter name means.
	void routesResolveThroughTheRackAddress()
	{
		QVERIFY(gainModel() != nullptr);
		QString why;
		QCOMPARE(static_cast<const void*>(modulationTargetModel(routeOf("Gain", 0.5f), &why)),
			static_cast<const void*>(gainModel()));
		QCOMPARE(static_cast<const void*>(modulationTargetModel(routeOf("Panning", 0.5f), &why)),
			static_cast<const void*>(panModel()));
		QVERIFY(modulationTargetModel(routeOf("NoSuchParameter", 0.5f), &why) == nullptr);
		QVERIFY(!why.isEmpty());
		// A channel that is not there is a typed refusal from the resolveRack
		// path, not a crash and not a guess.
		ModulationRoute stray = routeOf("Gain", 0.5f);
		stray.channel = kChannels + 3;
		QVERIFY(modulationTargetModel(stray, &why) == nullptr);
		QVERIFY(!why.isEmpty());
	}

	//! THE LOAD-BEARING CASE. The same depth moves two parameters with
	//! different ranges and different values by the same FRACTION of their own
	//! range, which is what "independent of each parameter's absolute value"
	//! means.
	void aBlockWritesTheRelativeOffset()
	{
		FloatModel* const gain = gainModel();
		FloatModel* const pan = panModel();
		QVERIFY(gain != nullptr && pan != nullptr);
		// Bases chosen so BOTH half cycles stay inside each range: the clamp
		// is `theBlockClampsAtTheRange`'s subject, not this test's.
		gain->setValue(50.0f, false);
		pan->setValue(0.0f, false);

		ModulationRuntime runtime;
		ModulationRuntime::Entry first;
		first.model = gain;
		first.modulator = 0;
		first.depth = 0.25f;
		first.base = 50.0f;
		first.minimum = kGainMinimum;
		first.maximum = kGainMaximum;
		ModulationRuntime::Entry second = first;
		second.model = pan;
		second.base = 0.0f;
		second.minimum = kPanMinimum;
		second.maximum = kPanMaximum;
		runtime.entries[0] = first;
		runtime.entries[1] = second;
		runtime.entryCount = 2;
		runtime.sources[0] = sineAt(1.0f, 0.0f, false);
		runtime.sourceCount = 1;

		// Quarter of a cycle: the sine is +1, so each writes base + depth*range.
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 50.0f + 0.25f * 100.0f);
		QCOMPARE(valueOf(pan), 0.0f + 0.25f * 200.0f);
		// Three quarters: -1, so the offset is the same size in the other
		// direction - and the SAME fraction of each range.
		applyModulationBlock(runtime, 0.75);
		QCOMPARE(valueOf(gain), 50.0f - 0.25f * 100.0f);
		QCOMPARE(valueOf(pan), 0.0f - 0.25f * 200.0f);
		evidence("relative-offset",
			QStringLiteral("depth 0.25 on 0..100 and -100..100 moved both by 25% of their range"));
	}

	//! The write is clamped to the parameter's own range, so a deep modulator
	//! on a parameter near its limit cannot push it out of bounds.
	void theBlockClampsAtTheRange()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		ModulationRuntime runtime;
		ModulationRuntime::Entry entry;
		entry.model = gain;
		entry.modulator = 0;
		entry.depth = 1.0f;
		entry.base = 90.0f;
		entry.minimum = kGainMinimum;
		entry.maximum = kGainMaximum;
		runtime.entries[0] = entry;
		runtime.entryCount = 1;
		runtime.sources[0] = sineAt(1.0f, 0.0f, false);
		runtime.sourceCount = 1;
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), kGainMaximum);
		applyModulationBlock(runtime, 0.75);
		QCOMPARE(valueOf(gain), kGainMinimum);
	}

	//! An empty or switched-off layer is exactly today's engine: nothing is
	//! written, so the whole path is a no-op - the property the release's
	//! behaviour-preservation claim rests on.
	void anEmptyOrInactiveLayerWritesNothing()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		gain->setValue(42.0f, false);

		applyModulationBlock(ModulationRuntime{}, 0.25);
		QCOMPARE(valueOf(gain), 42.0f);

		ModulationRuntime runtime;
		ModulationRuntime::Entry entry;
		entry.model = gain;
		entry.modulator = 0;
		entry.depth = 1.0f;
		entry.base = 42.0f;
		entry.minimum = kGainMinimum;
		entry.maximum = kGainMaximum;
		runtime.entries[0] = entry;
		runtime.entryCount = 1;
		ModulatorSource off = sineAt(1.0f, 0.0f, false);
		off.active = false;
		runtime.sources[0] = off;
		runtime.sourceCount = 1;
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 42.0f);

		// A zero depth is bookkeeping: bound, but driving nothing.
		runtime.sources[0].active = true;
		runtime.entries[0].depth = 0.0f;
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 42.0f);

		// A target destroyed under the audio thread reads null and is skipped.
		runtime.entries[0].depth = 1.0f;
		runtime.entries[0].model = nullptr;
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 42.0f);

		// A modulator index the runtime does not describe is skipped too.
		runtime.entries[0].model = gain;
		runtime.entries[0].modulator = 7;
		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 42.0f);
	}

	//! Cluster 4481-port: past a mid-song tempo change the modulator's seconds
	//! must be the tempo map's INTEGRATED seconds at the play head, not the
	//! whole tick count times the rate now in force. Global 240 BPM, map
	//! 60 BPM from tick 24, play head at tick 36: integrated time is
	//! 24*(1.25/240) + 12*(1.25/60) = 0.375 s, sine(0.375) = +sqrt(2)/2 at
	//! 1 Hz, so gain 50 + 0.25*100*sqrt(2)/2 = 67.677... The legacy
	//! whole-span product (36 ticks at 60 BPM) is 0.75 s, sine = -1, gain 25.
	void modulationPhaseFollowsTheTempoMapAfterATempoChange()
	{
		Song* const song = Engine::getSong();
		ModulationSongRestore restore{song, static_cast<int>(song->getTempo())};
		FloatModel* gain = nullptr;
		QVERIFY(bindTempoMapPhaseRoute(&gain));
		song->setTempo(240);
		QVERIFY(song->tempoMap().edit([](TempoMap& map) {
			map.clear();
			TempoMapEvent event;
			event.tick = 24;
			event.hasTempo = true;
			event.tempo = 60;
			return map.addEvent(event) && (map.setActive(true), true);
		}));
		song->setPlayPos(36, Song::PlayMode::Song);
		song->playSong();
		song->processNextBuffer();
		// Read before stop(): stopping hands every route back to its base.
		const float written = valueOf(gain);
		QCOMPARE(Engine::framesPerTick(),
			Engine::audioEngine()->outputSampleRate() * 60.0f * 4 / DefaultTicksPerBar / 60);
		song->stop();
		QCOMPARE(written, 67.67767f);
	}

	//! The other side of cluster 4481-port: with no tempo map in force the
	//! modulator keeps the engine's legacy whole-span product exactly, so an
	//! unmapped project is bit-identical. Global 60 BPM (the mapped rate
	//! above, so the frames-per-tick scalar is the same) and tick 36 is
	//! 0.75 s, sine = -1, gain 25.
	void modulationPhaseWithoutATempoMapKeepsTheLegacyProduct()
	{
		Song* const song = Engine::getSong();
		ModulationSongRestore restore{song, static_cast<int>(song->getTempo())};
		FloatModel* gain = nullptr;
		QVERIFY(bindTempoMapPhaseRoute(&gain));
		song->setTempo(60);
		QVERIFY(song->tempoMap().edit([](TempoMap& map) { map.clear(); return true; }));
		song->setPlayPos(36, Song::PlayMode::Song);
		song->playSong();
		song->processNextBuffer();
		// Read before stop(): stopping hands every route back to its base.
		const float written = valueOf(gain);
		song->stop();
		QCOMPARE(written, 25.0f);
	}

	//! Workspace rule 4, measured: the block path allocates nothing.
	void theAudioPathAllocatesNothing()
	{
		ModulationRuntime runtime;
		for (int i = 0; i < 2; ++i)
		{
			ModulationRuntime::Entry entry;
			entry.model = (i == 0) ? static_cast<AutomatableModel*>(gainModel())
								   : static_cast<AutomatableModel*>(panModel());
			QVERIFY(!entry.model.isNull());
			entry.modulator = 0;
			entry.depth = 0.5f;
			entry.base = i == 0 ? 50.0f : 0.0f;
			entry.minimum = i == 0 ? kGainMinimum : kPanMinimum;
			entry.maximum = i == 0 ? kGainMaximum : kPanMaximum;
			runtime.entries[static_cast<std::size_t>(i)] = entry;
		}
		runtime.entryCount = 2;
		runtime.sources[0] = sineAt(2.0f, 0.0f, false);
		runtime.sourceCount = 1;
		QVERIFY2(runtime.active(), "the runtime is not on the path - the allocation claim would be vacuous");

		lmms::test::tlCountAllocations = true;
		lmms::test::resetAllocationCount();
		for (int block = 0; block < 64; ++block)
		{
			applyModulationBlock(runtime, 0.001 * static_cast<double>(block));
		}
		const std::uint64_t allocations = lmms::test::tlAllocationCount;
		lmms::test::tlCountAllocations = false;
		evidence("modulation-allocations",
			QStringLiteral("allocations=%1 over 64 blocks").arg(static_cast<qulonglong>(allocations)));
		QCOMPARE(allocations, std::uint64_t{0});
	}

	//! restoreModulationBases hands every target back, which is what
	//! Song::stop() and every layer edit call it for.
	void restoringHandsTheParameterBack()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		gain->setValue(20.0f, false);
		ModulationRuntime runtime;
		ModulationRuntime::Entry entry;
		entry.model = gain;
		entry.modulator = 0;
		entry.depth = 0.25f;
		entry.base = 20.0f;
		entry.minimum = kGainMinimum;
		entry.maximum = kGainMaximum;
		runtime.entries[0] = entry;
		runtime.entryCount = 1;
		runtime.sources[0] = sineAt(1.0f, 0.0f, false);
		runtime.sourceCount = 1;

		applyModulationBlock(runtime, 0.25);
		QCOMPARE(valueOf(gain), 45.0f);
		restoreModulationBases(runtime);
		QCOMPARE(valueOf(gain), 20.0f);
	}

	//! The whole authored layer survives a save/load round trip, and an empty
	//! layer writes nothing at all - the property that keeps a project which
	//! never used a modulator byte-identical.
	void theLayerPersistsAndReloads()
	{
		ModulationLayer layer;
		QVERIFY(!layer.shouldPersist());
		QDomDocument empty;
		QDomElement emptyRoot = empty.createElement(QStringLiteral("song"));
		empty.appendChild(emptyRoot);
		// An empty layer writes NO element at all, which is the property that
		// keeps a project that never used a modulator byte-identical.
		QVERIFY(!layer.saveSettings(empty, emptyRoot));
		QVERIFY(emptyRoot.childNodes().isEmpty());

		const int sine = layer.addModulator(QStringLiteral("Wobble"), sineAt(2.5f, 0.125f, true));
		const int saw = layer.addModulator(QStringLiteral("Ramp"), sineAt(0.25f, 0.0f, false));
		QCOMPARE(sine, 0);
		QCOMPARE(saw, 1);
		ModulatorSource ramp;
		ramp.shape = ModulationShape::Saw;
		ramp.rateHz = 0.25f;
		ramp.phase = 0.5f;
		layer.setSource(saw, ramp);
		QCOMPARE(layer.addRoute(sine, routeOf("Gain", 0.75f)), 0);
		QCOMPARE(layer.addRoute(sine, routeOf("Panning", -0.5f)), 1);
		QCOMPARE(layer.addRoute(saw, routeOf("Gain", 0.25f)), 0);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		doc.appendChild(root);
		QVERIFY(layer.saveSettings(doc, root));
		QDomElement element = root.firstChildElement(QStringLiteral("modulation-layer"));
		QVERIFY(!element.isNull());
		QCOMPARE(element.attribute(QStringLiteral("version")).toInt(), 1);
		QCOMPARE(element.attribute(QStringLiteral("modulators")).toInt(), 2);
		QCOMPARE(element.elementsByTagName(QStringLiteral("modulator")).count(), 2);
		QCOMPARE(element.elementsByTagName(QStringLiteral("route")).count(), 3);

		ModulationLayer reloaded;
		QVERIFY(reloaded.loadSettings(element));
		QCOMPARE(reloaded.modulatorCount(), 2);
		QCOMPARE(reloaded.modulator(0)->name, QStringLiteral("Wobble"));
		QCOMPARE(reloaded.modulator(0)->source.rateHz, 2.5f);
		QCOMPARE(reloaded.modulator(0)->source.phase, 0.125f);
		QCOMPARE(reloaded.modulator(0)->source.unipolar, true);
		QCOMPARE(reloaded.modulator(1)->source.shape, ModulationShape::Saw);
		QCOMPARE(reloaded.modulator(1)->source.phase, 0.5f);
		QCOMPARE(reloaded.modulator(0)->routeCount(), 2);
		QCOMPARE(reloaded.modulator(0)->routes[0].parameter, QStringLiteral("Gain"));
		QCOMPARE(reloaded.modulator(0)->routes[0].depth, 0.75f);
		QCOMPARE(reloaded.modulator(0)->routes[1].depth, -0.5f);
		QCOMPARE(reloaded.modulator(0)->routes[0].channel, underTestChannelId());
		QCOMPARE(reloaded.modulator(0)->routes[0].chain, kDrivenChain);

		// Re-save is stable: the round trip is not lossy in either direction.
		QDomDocument again;
		QDomElement againRoot = again.createElement(QStringLiteral("song"));
		again.appendChild(againRoot);
		QVERIFY(reloaded.saveSettings(again, againRoot));
		QCOMPARE(again.toString(), doc.toString());
		evidence("persistence-round-trip",
			QStringLiteral("2 modulators, 3 routes, saved = loaded = re-saved"));
	}

	//! A corrupt or empty block degrades to NO layer, never to a wrong one -
	//! the same rule the tempo map's reader follows.
	void aCorruptBlockLoadsAsAnEmptyLayer()
	{
		ModulationLayer layer;
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// A modulator whose rate is out of bounds is refused, not repaired.
		QDomElement bad = doc.createElement(QStringLiteral("modulator"));
		bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		bad.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		bad.setAttribute(QStringLiteral("rate"), QStringLiteral("0"));
		bad.setAttribute(QStringLiteral("phase"), QStringLiteral("0"));
		root.appendChild(bad);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// An unknown shape name is not guessed at either: it falls back to the
		// default the reader declares, and the row is still bounded.
		QDomElement unknown = doc.createElement(QStringLiteral("modulator"));
		unknown.setAttribute(QStringLiteral("name"), QStringLiteral("Odd"));
		unknown.setAttribute(QStringLiteral("shape"), QStringLiteral("fractal"));
		unknown.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		unknown.setAttribute(QStringLiteral("phase"), QStringLiteral("0"));
		QDomElement route = doc.createElement(QStringLiteral("route"));
		route.setAttribute(QStringLiteral("channel"), kChannel);
		route.setAttribute(QStringLiteral("chain"), kDrivenChain);
		route.setAttribute(QStringLiteral("effect"), 0);
		route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		route.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
		unknown.appendChild(route);
		root.appendChild(unknown);
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulatorCount(), 1);
		QCOMPARE(layer.modulator(0)->source.shape, ModulationShape::Sine);
		// A route with no parameter name is dropped: it names nothing.
		QDomElement nameless = doc.createElement(QStringLiteral("route"));
		nameless.setAttribute(QStringLiteral("channel"), kChannel);
		unknown.appendChild(nameless);
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulator(0)->routeCount(), 1);
	}

	//! Cluster 5182: a phase attribute that is not a number is a corrupt block.
	//! toDouble() returning 0 quietly produced a modulator at phase zero, which
	//! is a legal phase nobody authored.
	void aMalformedPhaseIsRefused()
	{
		ModulationLayer layer;
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement bad = doc.createElement(QStringLiteral("modulator"));
		bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		bad.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		bad.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		bad.setAttribute(QStringLiteral("phase"), QStringLiteral("bad"));
		root.appendChild(bad);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// An absent phase keeps its documented default of 0.
		QDomElement absent = doc.createElement(QStringLiteral("modulator"));
		absent.setAttribute(QStringLiteral("name"), QStringLiteral("Fine"));
		absent.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		absent.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		root.appendChild(absent);
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulator(0)->source.phase, 0.0f);
	}

	//! Cluster new-p17-111: an attack attribute that is not a number is a corrupt
	//! block. QString::toFloat() returns 0 for text it cannot convert, and that 0
	//! is finite, so attack="bad" loaded as 0 - an immediate peak nobody authored -
	//! instead of being refused like any other malformed number.
	void aMalformedAttackIsRefused()
	{
		ModulationLayer layer;
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement bad = doc.createElement(QStringLiteral("modulator"));
		bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		bad.setAttribute(QStringLiteral("shape"), QStringLiteral("envelope"));
		bad.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		bad.setAttribute(QStringLiteral("attack"), QStringLiteral("bad"));
		root.appendChild(bad);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// "nan" converts without an error flag and is refused the same way: it is
		// not a finite number, and a NaN attack would reach a parameter on the
		// audio thread.
		QDomDocument nan;
		QDomElement nanRoot = nan.createElement(QStringLiteral("modulation-layer"));
		nan.appendChild(nanRoot);
		QDomElement notANumber = nan.createElement(QStringLiteral("modulator"));
		notANumber.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		notANumber.setAttribute(QStringLiteral("shape"), QStringLiteral("envelope"));
		notANumber.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		notANumber.setAttribute(QStringLiteral("attack"), QStringLiteral("nan"));
		nanRoot.appendChild(notANumber);
		QCOMPARE(layer.loadSettings(nanRoot), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// An absent attack keeps its documented default of 0.1; a numeric one reads
		// as written, and an out-of-range one is still clamped to 0..1 as before.
		QDomDocument valid;
		QDomElement validRoot = valid.createElement(QStringLiteral("modulation-layer"));
		valid.appendChild(validRoot);
		const auto addEnvelope = [&valid, &validRoot](const QString& name, const QString& attack) {
			QDomElement modulator = valid.createElement(QStringLiteral("modulator"));
			modulator.setAttribute(QStringLiteral("name"), name);
			modulator.setAttribute(QStringLiteral("shape"), QStringLiteral("envelope"));
			modulator.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
			if (!attack.isNull()) { modulator.setAttribute(QStringLiteral("attack"), attack); }
			validRoot.appendChild(modulator);
		};
		addEnvelope(QStringLiteral("Absent"), QString());
		addEnvelope(QStringLiteral("Quarter"), QStringLiteral("0.25"));
		addEnvelope(QStringLiteral("Over"), QStringLiteral("2"));

		ModulationLayer loaded;
		QVERIFY(loaded.loadSettings(validRoot));
		QCOMPARE(loaded.modulatorCount(), 3);
		QCOMPARE(loaded.modulator(0)->source.attack, 0.1f);
		QCOMPARE(loaded.modulator(1)->source.attack, 0.25f);
		QCOMPARE(loaded.modulator(2)->source.attack, 1.0f);

		// No collateral damage: a step value and a route's depth that are not
		// numbers still read as their fallback of zero, the value a failed
		// conversion produced, so nothing outside the attack changes.
		QDomDocument others;
		QDomElement othersRoot = others.createElement(QStringLiteral("modulation-layer"));
		others.appendChild(othersRoot);
		QDomElement stairs = others.createElement(QStringLiteral("modulator"));
		stairs.setAttribute(QStringLiteral("name"), QStringLiteral("Stairs"));
		stairs.setAttribute(QStringLiteral("shape"), QStringLiteral("steps"));
		stairs.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		stairs.setAttribute(QStringLiteral("steps"), QStringLiteral("bad,0.5"));
		QDomElement route = others.createElement(QStringLiteral("route"));
		route.setAttribute(QStringLiteral("channel"), kChannel);
		route.setAttribute(QStringLiteral("chain"), kDrivenChain);
		route.setAttribute(QStringLiteral("effect"), 0);
		route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		route.setAttribute(QStringLiteral("depth"), QStringLiteral("bad"));
		stairs.appendChild(route);
		othersRoot.appendChild(stairs);

		ModulationLayer unchanged;
		QVERIFY(unchanged.loadSettings(othersRoot));
		QCOMPARE(unchanged.modulatorCount(), 1);
		QCOMPARE(unchanged.modulator(0)->source.stepCount, 2);
		QCOMPARE(unchanged.modulator(0)->source.steps[0], 0.0f);
		QCOMPARE(unchanged.modulator(0)->source.steps[1], 0.5f);
		QCOMPARE(unchanged.modulator(0)->routes.front().depth, 0.0f);
	}

	//! Cluster new-p17-111, round 2: the envelope is the only shape that reads the attack, so
	//! only its own text is checked. A shape that does not read it keeps the parse it has always
	//! had - "bad" reads as 0, "nan" as boundedValue()'s fallback of 0.1, a number as written,
	//! an out-of-range one clamped - so a project that loaded before this fix still loads.
	void unusedAttackDoesNotRejectOtherShapes()
	{
		struct Case
		{
			const char* shape;
			const char* attack;
			float expected;
		};
		const Case cases[] = {{"sine", "bad", 0.0f}, {"sine", "nan", 0.1f}, {"sine", "0.25", 0.25f},
			{"saw", "2", 1.0f}, {"triangle", "bad", 0.0f}, {"steps", "bad", 0.0f}};
		for (const Case& one : cases)
		{
			QDomDocument doc;
			QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
			doc.appendChild(root);
			QDomElement modulator = doc.createElement(QStringLiteral("modulator"));
			modulator.setAttribute(QStringLiteral("name"), QStringLiteral("Unread"));
			modulator.setAttribute(QStringLiteral("shape"), QString::fromLatin1(one.shape));
			modulator.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
			modulator.setAttribute(QStringLiteral("steps"), QStringLiteral("0.5"));
			modulator.setAttribute(QStringLiteral("attack"), QString::fromLatin1(one.attack));
			root.appendChild(modulator);
			ModulationLayer layer;
			QVERIFY2(layer.loadSettings(root), qPrintable(QStringLiteral("shape %1 attack=%2 was refused")
				.arg(QString::fromLatin1(one.shape), QString::fromLatin1(one.attack))));
			QCOMPARE(layer.modulatorCount(), 1);
			QCOMPARE(layer.modulator(0)->source.attack, one.expected);
		}
	}

	//! A boolean attribute that is present and is not "0" or "1" is a corrupt
	//! block. toInt() != 0 read "bad" as false, so a modulator with active="bad"
	//! loaded and drove nothing; unipolar, pervoice and persample failed the same way.
	void aMalformedBooleanIsRefused()
	{
		const QStringList sourceFlags = {QStringLiteral("active"), QStringLiteral("unipolar"),
			QStringLiteral("pervoice")};
		for (const QString& flag : sourceFlags)
		{
			ModulationLayer layer;
			QDomDocument doc;
			QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
			doc.appendChild(root);
			QDomElement bad = doc.createElement(QStringLiteral("modulator"));
			bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
			bad.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
			bad.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
			bad.setAttribute(flag, QStringLiteral("bad"));
			root.appendChild(bad);
			QCOMPARE(layer.loadSettings(root), false);
			QCOMPARE(layer.modulatorCount(), 0);
		}

		// The same refusal holds for a route's persample flag: the whole block is
		// refused, so a route is never kept with its flag quietly read as off.
		ModulationLayer layer;
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement block = doc.createElement(QStringLiteral("modulator"));
		block.setAttribute(QStringLiteral("name"), QStringLiteral("Routed"));
		block.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		block.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		QDomElement route = doc.createElement(QStringLiteral("route"));
		route.setAttribute(QStringLiteral("channel"), kChannel);
		route.setAttribute(QStringLiteral("chain"), kDrivenChain);
		route.setAttribute(QStringLiteral("effect"), 0);
		route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		route.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
		route.setAttribute(QStringLiteral("persample"), QStringLiteral("bad"));
		block.appendChild(route);
		root.appendChild(block);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);

		// "0" and "1" read as written, and the absent flags keep their defaults.
		QDomDocument valid;
		QDomElement validRoot = valid.createElement(QStringLiteral("modulation-layer"));
		valid.appendChild(validRoot);
		QDomElement off = valid.createElement(QStringLiteral("modulator"));
		off.setAttribute(QStringLiteral("name"), QStringLiteral("Off"));
		off.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		off.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		off.setAttribute(QStringLiteral("active"), QStringLiteral("0"));
		off.setAttribute(QStringLiteral("unipolar"), QStringLiteral("1"));
		off.setAttribute(QStringLiteral("pervoice"), QStringLiteral("1"));
		QDomElement onRoute = valid.createElement(QStringLiteral("route"));
		onRoute.setAttribute(QStringLiteral("channel"), kChannel);
		onRoute.setAttribute(QStringLiteral("chain"), kDrivenChain);
		onRoute.setAttribute(QStringLiteral("effect"), 0);
		onRoute.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		onRoute.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
		onRoute.setAttribute(QStringLiteral("persample"), QStringLiteral("1"));
		off.appendChild(onRoute);
		// A route without a parameter is ignored, so its unrelated malformed flag
		// must not make this otherwise valid modulator disappear.
		QDomElement unnamedRoute = valid.createElement(QStringLiteral("route"));
		unnamedRoute.setAttribute(QStringLiteral("persample"), QStringLiteral("bad"));
		off.appendChild(unnamedRoute);
		validRoot.appendChild(off);
		QDomElement plain = valid.createElement(QStringLiteral("modulator"));
		plain.setAttribute(QStringLiteral("name"), QStringLiteral("Plain"));
		plain.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		plain.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		validRoot.appendChild(plain);

		ModulationLayer loaded;
		QVERIFY(loaded.loadSettings(validRoot));
		QCOMPARE(loaded.modulatorCount(), 2);
		QCOMPARE(loaded.modulator(0)->source.active, false);
		QCOMPARE(loaded.modulator(0)->source.unipolar, true);
		QCOMPARE(loaded.modulator(0)->source.perVoice, true);
		QCOMPARE(loaded.modulator(0)->routeCount(), 1);
		QCOMPARE(loaded.modulator(0)->routes.front().perSample, true);
		QCOMPARE(loaded.modulator(1)->source.active, true);
		QCOMPARE(loaded.modulator(1)->source.unipolar, false);
		QCOMPARE(loaded.modulator(1)->source.perVoice, false);
	}

	//! Cluster 5184: a route's channel, chain, effect or track that is not a number
	//! is a corrupt block. toInt() returned 0 and quietly routed the modulator to
	//! channel, chain or effect zero, an address nobody authored.
	void aMalformedRouteAddressIsRefused_data()
	{
		QTest::addColumn<QString>("field");
		QTest::newRow("channel") << QStringLiteral("channel");
		QTest::newRow("chain") << QStringLiteral("chain");
		QTest::newRow("effect") << QStringLiteral("effect");
		QTest::newRow("track") << QStringLiteral("track");
	}

	void aMalformedRouteAddressIsRefused()
	{
		QFETCH(QString, field);
		ModulationLayer layer;
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement bad = doc.createElement(QStringLiteral("modulator"));
		bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		bad.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		bad.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		QDomElement route = doc.createElement(QStringLiteral("route"));
		route.setAttribute(QStringLiteral("channel"), kChannel);
		route.setAttribute(QStringLiteral("chain"), kDrivenChain);
		route.setAttribute(QStringLiteral("effect"), 0);
		route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		route.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
		route.setAttribute(field, QStringLiteral("bad"));
		bad.appendChild(route);
		root.appendChild(bad);
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);
	}

	//! Cluster new-p23-178: a named route whose 'track' is present and is not a
	//! number is a corrupt block, not track 0. The checked intAttribute in
	//! readRoute is what refuses it: an unchecked toInt() read "bad" as 0,
	//! std::max(-1, 0) kept it, and the route silently followed track 0.
	void aMalformedTrackAttributeIsRefused()
	{
		QDomDocument doc;
		ModulationLayer layer;
		QCOMPARE(layer.loadSettings(aTrackRouteDocument(doc, QStringLiteral("bad"))), false);
		QCOMPARE(layer.modulatorCount(), 0);
	}

	//! The other side of that check: a numeric 'track' is kept exactly as
	//! authored, so the checked parse never refuses a legitimate track route.
	void aNumericTrackAttributeKeepsItsTrack()
	{
		QDomDocument doc;
		ModulationLayer layer;
		QVERIFY(layer.loadSettings(aTrackRouteDocument(doc, QStringLiteral("3"))));
		QCOMPARE(layer.modulatorCount(), 1);
		QCOMPARE(layer.modulator(0)->routeCount(), 1);
		QCOMPARE(layer.modulator(0)->routes.front().track, 3);
	}

	//! An absent route address keeps its documented default (channel, chain and
	//! effect 0, track -1). A nameless route is ignored whatever its address says,
	//! so the otherwise valid modulator still loads.
	void aRouteAddressAbsentKeepsItsDefault()
	{
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement block = doc.createElement(QStringLiteral("modulator"));
		block.setAttribute(QStringLiteral("name"), QStringLiteral("Bare"));
		block.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		block.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		QDomElement route = doc.createElement(QStringLiteral("route"));
		route.setAttribute(QStringLiteral("parameter"), QStringLiteral("Gain"));
		route.setAttribute(QStringLiteral("depth"), QStringLiteral("0.5"));
		block.appendChild(route);
		QDomElement nameless = doc.createElement(QStringLiteral("route"));
		nameless.setAttribute(QStringLiteral("channel"), QStringLiteral("bad"));
		block.appendChild(nameless);
		root.appendChild(block);

		ModulationLayer layer;
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulatorCount(), 1);
		QCOMPARE(layer.modulator(0)->routeCount(), 1);
		QCOMPARE(layer.modulator(0)->routes.front().channel, 0);
		QCOMPARE(layer.modulator(0)->routes.front().chain, 0);
		QCOMPARE(layer.modulator(0)->routes.front().effect, 0);
		QCOMPARE(layer.modulator(0)->routes.front().track, -1);
	}

	//! Cluster 5183: a trigger track that is present and is not a number is a
	//! corrupt block. toInt() returned 0 for the text, and 0 is a REAL track id,
	//! so a project carrying trigger="bad" loaded as a modulator that restarts on
	//! track 0's notes (the publisher stamps every modulator whose trigger track
	//! equals the track the note started on). Nobody authored that.
	void aMalformedTriggerTrackIsRefused_data()
	{
		QTest::addColumn<QString>("text");
		QTest::newRow("word") << QStringLiteral("bad");
		QTest::newRow("fraction") << QStringLiteral("3.5");
		QTest::newRow("overflow") << QStringLiteral("2147483648");
	}

	void aMalformedTriggerTrackIsRefused()
	{
		QFETCH(QString, text);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement bad = doc.createElement(QStringLiteral("modulator"));
		bad.setAttribute(QStringLiteral("name"), QStringLiteral("Broken"));
		bad.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
		bad.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		bad.setAttribute(QStringLiteral("trigger"), text);
		root.appendChild(bad);
		ModulationLayer layer;
		QCOMPARE(layer.loadSettings(root), false);
		QCOMPARE(layer.modulatorCount(), 0);
	}

	//! What the writer emits still loads: the track it names, track 0 when the
	//! user picked track 0 (a real trigger, not a missing one), -1 when the
	//! attribute is absent, and a negative value still meaning "no track".
	void aTriggerTrackLoadsAsWritten()
	{
		struct Case
		{
			const char* name;
			const char* trigger;  //!< nullptr: the attribute is absent
			int expected;
		};
		const Case cases[] = {{"Follows", "7", 7}, {"TrackZero", "0", 0},
			{"Free", nullptr, -1}, {"Negative", "-5", -1}};
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		for (const Case& one : cases)
		{
			QDomElement modulator = doc.createElement(QStringLiteral("modulator"));
			modulator.setAttribute(QStringLiteral("name"), QString::fromLatin1(one.name));
			modulator.setAttribute(QStringLiteral("shape"), QStringLiteral("sine"));
			modulator.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
			if (one.trigger != nullptr) { modulator.setAttribute(QStringLiteral("trigger"), QString::fromLatin1(one.trigger)); }
			root.appendChild(modulator);
		}
		ModulationLayer layer;
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulatorCount(), static_cast<int>(std::size(cases)));
		for (std::size_t i = 0; i < std::size(cases); ++i)
		{
			QCOMPARE(layer.modulator(static_cast<int>(i))->source.triggerTrack, cases[i].expected);
		}
	}


	//! Cluster 1530: every step value survives save and reload EXACTLY. Six
	//! significant digits is not enough to round-trip a float, so a step like
	//! 0.12345678 came back as a different value and changed the modulator's
	//! output.
	void stepValuesSurviveSaveAndReload()
	{
		ModulationLayer layer;
		const ModulatorSource authored = [] {
			ModulatorSource source;
			source.shape = ModulationShape::Steps;
			source.rateHz = 2.0f;
			source.phase = 0.25f;
			source.stepCount = 4;
			source.steps[0] = 0.12345678f;
			source.steps[1] = -0.87654321f;
			source.steps[2] = 0.03141592f;
			source.steps[3] = 1.0f;
			return source;
		}();
		QCOMPARE(layer.addModulator(QStringLiteral("Staircase"), authored), 0);

		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		doc.appendChild(root);
		QVERIFY(layer.saveSettings(doc, root));
		const QDomElement element = root.firstChildElement(QStringLiteral("modulation-layer"));

		ModulationLayer reloaded;
		QVERIFY(reloaded.loadSettings(element));
		QCOMPARE(reloaded.modulatorCount(), 1);
		const ModulatorSource& back = reloaded.modulator(0)->source;
		QCOMPARE(back.stepCount, 4);
		// QCOMPARE's float compare is FUZZY, which would hide exactly the loss
		// this case is about; these are exact float-to-float comparisons.
		for (int i = 0; i < back.stepCount; ++i)
		{
			QVERIFY2(back.steps[static_cast<std::size_t>(i)] == authored.steps[static_cast<std::size_t>(i)],
				qPrintable(QStringLiteral("step %1 came back as %2, not %3")
					.arg(i).arg(back.steps[static_cast<std::size_t>(i)])
					.arg(authored.steps[static_cast<std::size_t>(i)])));
		}
		// The modulator's own output is bit-identical, not merely close.
		QCOMPARE(ModulationLayer::outputAt(back, 0.0f), ModulationLayer::outputAt(authored, 0.0f));
	}


	//! Cluster new-p20-87-port: an empty token in a steps value is a step of
	//! its own (zero), not something to drop. Skipping it pulled every later
	//! step one slot earlier, so "0.25,,0.5" played 0.25, 0.5, 0.5 instead of
	//! 0.25, 0, 0.5. An empty attribute still means no steps, and the token
	//! count stays capped at MaxSteps.
	void emptyStepTokensKeepTheirSlots()
	{
		struct Case
		{
			QString steps;
			QList<float> expected;
		};
		const QList<Case> cases = {
			{QStringLiteral("0.25,0.5"), {0.25f, 0.5f}},
			{QStringLiteral("0.25,,0.5"), {0.25f, 0.0f, 0.5f}},
			{QStringLiteral(",0.5"), {0.0f, 0.5f}},
			{QStringLiteral("0.5,"), {0.5f, 0.0f}},
			{QStringLiteral(""), {}},
			{QString(), {}},
		};
		for (const Case& one : cases)
		{
			QDomDocument doc;
			QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
			doc.appendChild(root);
			QDomElement modulator = doc.createElement(QStringLiteral("modulator"));
			modulator.setAttribute(QStringLiteral("name"), QStringLiteral("Stairs"));
			modulator.setAttribute(QStringLiteral("shape"), QStringLiteral("steps"));
			modulator.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
			if (!one.steps.isNull()) { modulator.setAttribute(QStringLiteral("steps"), one.steps); }
			root.appendChild(modulator);
			ModulationLayer layer;
			QVERIFY(layer.loadSettings(root));
			QCOMPARE(layer.modulatorCount(), 1);
			const ModulatorSource& source = layer.modulator(0)->source;
			QVERIFY2(source.stepCount == one.expected.size(), qPrintable(QStringLiteral("steps '%1' loaded %2 steps, expected %3")
				.arg(one.steps).arg(source.stepCount).arg(one.expected.size())));
			for (int i = 0; i < source.stepCount; ++i)
			{
				QCOMPARE(source.steps[static_cast<std::size_t>(i)], one.expected.at(i));
			}
		}

		// More tokens than MaxSteps, with an empty one among them: the empty
		// token keeps its slot and the excess is still dropped at the bound.
		QStringList tokens;
		for (int i = 0; i < ModulatorSource::MaxSteps + 1; ++i) { tokens << (i == 1 ? QString() : QStringLiteral("0.5")); }
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("modulation-layer"));
		doc.appendChild(root);
		QDomElement modulator = doc.createElement(QStringLiteral("modulator"));
		modulator.setAttribute(QStringLiteral("name"), QStringLiteral("Overflow"));
		modulator.setAttribute(QStringLiteral("shape"), QStringLiteral("steps"));
		modulator.setAttribute(QStringLiteral("rate"), QStringLiteral("1"));
		modulator.setAttribute(QStringLiteral("steps"), tokens.join(QLatin1Char(',')));
		root.appendChild(modulator);
		ModulationLayer layer;
		QVERIFY(layer.loadSettings(root));
		QCOMPARE(layer.modulatorCount(), 1);
		const ModulatorSource& source = layer.modulator(0)->source;
		QCOMPARE(source.stepCount, ModulatorSource::MaxSteps);
		QCOMPARE(source.steps[0], 0.5f);
		QCOMPARE(source.steps[1], 0.0f);
		QCOMPARE(source.steps[2], 0.5f);
		QCOMPARE(source.steps[ModulatorSource::MaxSteps - 1], 0.5f);
	}

	//! A shape change during playback must render a defined random value even
	//! when the current block does not cross phase zero.
	void randomLfoIsDefinedWhenSelectedAtANonzeroPhase()
	{
		struct DestroyLfo
		{
			void operator()(EnvelopeAndLfoParameters* lfo) const
			{
				lfo->~EnvelopeAndLfoParameters();
			}
		};
		alignas(EnvelopeAndLfoParameters) unsigned char storage[sizeof(EnvelopeAndLfoParameters)];
		std::memset(storage, 0xFF, sizeof(storage));
		std::unique_ptr<EnvelopeAndLfoParameters, DestroyLfo> lfo(
			new (storage) EnvelopeAndLfoParameters(0.0f, nullptr));
		lfo->getLfoAmountModel().setValue(1.0f);
		QVERIFY(lfo->getLfoOscillationFrames() > 2 * Engine::audioEngine()->framesPerPeriod());
		EnvelopeAndLfoParameters::instances()->trigger();

		QDomDocument settings;
		QDomElement element = settings.createElement(QStringLiteral("el"));
		element.setAttribute(QStringLiteral("lshp"),
			static_cast<int>(EnvelopeAndLfoParameters::LfoShape::RandomWave));
		element.setAttribute(QStringLiteral("lamt"), 1.0);
		lfo->loadSettings(element);
		QCOMPARE(lfo->getLfoWaveModel().value(),
			static_cast<int>(EnvelopeAndLfoParameters::LfoShape::RandomWave));

		float output = 0.0f;
		lfo->fillLevel(&output, 1, std::numeric_limits<f_cnt_t>::max(), 1);
		QVERIFY2(std::isfinite(output), "random LFO rendered an uninitialized sample");
	}

	//! Cluster new-p16-139: a track route (track >= 0) names an instrument parameter
	//! by its track and display name alone - channel, chain and effect are unused for
	//! it. findRoute compared those unused fields too, so two track routes on the same
	//! parameter that differed only there both passed duplicate detection and resolved
	//! to the same model. Rack routes keep the full address.
	void aTrackRouteIsFoundByItsTrackAndParameterAlone()
	{
		ModulationLayer layer;
		const int sine = layer.addModulator(QStringLiteral("Wobble"), sineAt(1.0f, 0.0f, false));
		ModulationRoute bound = routeOf("Cutoff", 0.5f);
		bound.channel = -1;
		bound.chain = 0;
		bound.effect = 0;
		bound.track = 7;
		QCOMPARE(layer.addRoute(sine, bound), 0);

		// The same track and parameter with other unused fields is the same binding.
		ModulationRoute again = bound;
		again.channel = 3;
		again.chain = 2;
		again.effect = 5;
		again.depth = -0.25f;
		QVERIFY(layer.findRoute(again) != nullptr);

		// The same parameter name on another track is a different binding.
		ModulationRoute otherTrack = bound;
		otherTrack.track = 8;
		QVERIFY(layer.findRoute(otherTrack) == nullptr);

		// A rack route with that display name is not the track's parameter.
		QVERIFY(layer.findRoute(routeOf("Cutoff", 0.5f)) == nullptr);

		// Rack routes still bind by the full rack address: another channel is another binding.
		ModulationRoute rack = routeOf("Gain", 0.5f);
		QCOMPARE(layer.addRoute(sine, rack), 1);
		ModulationRoute otherChannel = rack;
		otherChannel.channel = rack.channel + 1;
		QVERIFY(layer.findRoute(otherChannel) == nullptr);
		QVERIFY(layer.findRoute(rack) != nullptr);
	}
};

QTEST_GUILESS_MAIN(ModulationLayerTest)
#include "ModulationLayerTest.moc"
