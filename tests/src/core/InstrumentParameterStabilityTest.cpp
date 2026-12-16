/*
 * InstrumentParameterStabilityTest.cpp - cluster new-p14-118: a parameter index keeps its model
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */

//! include/Instrument.h:276-277 promises that an instrument's parameter indices are "the QObject
//! child order and ... stable for the instrument's lifetime", and both index consumers in the
//! product address parameters by that index across calls: the Lua API (src/core/ScriptBindings.cpp
//! LuaInstrument::parameterModel) and the control surface's plugin.param_get/param_set
//! (src/core/ControlDeviceSupport.cpp controlInstrumentParameters -> controlResolveParameterIn).
//!
//! Instrument::parameterCount()/parameterModel() rebuilt the recursive list of named descendant
//! models on every call, so the promise held only while the instrument's QObject tree did not
//! change. It does change during a session: a hosted instrument publishes parameters after
//! construction (plugins/Vestige/Vestige.cpp:223-229 creates its named knob models while the
//! project loads, and again when its window is first opened), and a component container that
//! already sits earlier in the child order - InstrumentSoundShaping/EnvelopeAndLfoParameters are
//! unnamed Model containers with named children (src/core/InstrumentSoundShaping.cpp:57-59) - can
//! gain a named model before standing siblings. findChildren() is depth first, so that model took
//! the index of the parameter behind it, and destroying a named model pulled every later parameter
//! one index down.
//!
//! The cases below hold the documented contract, and each of the first two fails on that tree
//! walk: the parameter a caller read earlier must still be the parameter at that index after the
//! tree changes, a destroyed parameter's own index must be refused instead of repointed, and a
//! genuinely new parameter must still be reachable at the index it takes.

#include <QtTest>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "Instrument.h"

using namespace lmms;

namespace
{

//! A minimal instrument: the API under test is Instrument's own enumeration, so nothing here
//! needs a track, a plug-in module or the audio engine.
class ParameterProbeInstrument final : public Instrument
{
public:
	ParameterProbeInstrument() : Instrument(nullptr, nullptr) {}
	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }
	QString nodeName() const override { return QStringLiteral("parameterprobe"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

} // namespace

namespace
{

/*! The probe and the named models it owns, created in the order a real instrument creates its own
 *  parameters. Models are QObject children of the probe (or of a container under it) exactly like
 *  a product instrument's models, and are freed with the probe unless the test hands one back. */
struct ParameterProbe
{
	FloatModel* add(Model* parent, const QString& name)
	{
		auto* const model = new FloatModel(0.0f, 0.0f, 1.0f, 0.01f, parent, name);
		m_named.append(model);
		return model;
	}
	FloatModel* add(const QString& name) { return add(&m_instrument, name); }
	//! Take \a model back from the probe so the test can destroy it.
	void release(FloatModel* model) { m_named.removeOne(model); }
	~ParameterProbe() { qDeleteAll(m_named); }

	ParameterProbeInstrument m_instrument;
	QList<FloatModel*> m_named;
};

QList<int> parameterNamesMissing(const Instrument& instrument)
{
	QList<int> missing;
	for (int i = 0; i < instrument.parameterCount(); ++i)
	{
		if (instrument.parameterName(i).isEmpty()) { missing.append(i); }
	}
	return missing;
}

} // namespace

class InstrumentParameterStabilityTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// AutomatableModel's constructor sizes its value buffer from the audio engine's period.
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase() { Engine::destroy(); }

	// The failure the finding describes: index 1 was read, a named model appeared under a
	// container that comes earlier in the child order, and index 1 now names a different model.
	void aModelAddedUnderAnEarlierChildDoesNotRepointAnIndex()
	{
		ParameterProbe probe;
		FloatModel* const volume = probe.add(QStringLiteral("Volume"));
		// An unnamed Model container, as InstrumentSoundShaping is: not a parameter itself, but
		// its children are, and it sits between Volume and Pan in the instrument's child order.
		auto* const container = new Model(&probe.m_instrument);
		FloatModel* const pan = probe.add(QStringLiteral("Pan"));
		FloatModel* const gain = probe.add(QStringLiteral("Gain"));
		QCOMPARE(probe.m_instrument.parameterCount(), 3);
		QCOMPARE(probe.m_instrument.parameterModel(1), static_cast<AutomatableModel*>(pan));
		QCOMPARE(probe.m_instrument.parameterName(1), QStringLiteral("Pan"));

		FloatModel* const late = probe.add(container, QStringLiteral("Late"));

		QCOMPARE(probe.m_instrument.parameterModel(0), static_cast<AutomatableModel*>(volume));
		QCOMPARE(probe.m_instrument.parameterModel(1), static_cast<AutomatableModel*>(pan));
		QCOMPARE(probe.m_instrument.parameterModel(2), static_cast<AutomatableModel*>(gain));
		// The new parameter is reachable, at the new index it takes.
		QCOMPARE(probe.m_instrument.parameterModel(3), static_cast<AutomatableModel*>(late));
		QCOMPARE(probe.m_instrument.parameterName(3), QStringLiteral("Late"));
		QCOMPARE(probe.m_instrument.parameterCount(), 4);
		QVERIFY(parameterNamesMissing(probe.m_instrument).isEmpty());
	}

	// A destroyed parameter must not shift its neighbours into the index it left behind.
	void aDestroyedParameterLeavesItsOwnSlotEmpty()
	{
		ParameterProbe probe;
		FloatModel* const volume = probe.add(QStringLiteral("Volume"));
		FloatModel* const doomed = probe.add(QStringLiteral("Doomed"));
		FloatModel* const pan = probe.add(QStringLiteral("Pan"));
		FloatModel* const gain = probe.add(QStringLiteral("Gain"));
		QCOMPARE(probe.m_instrument.parameterCount(), 4);
		QCOMPARE(probe.m_instrument.parameterModel(2), static_cast<AutomatableModel*>(pan));

		probe.release(doomed);
		delete doomed;

		QCOMPARE(probe.m_instrument.parameterModel(0), static_cast<AutomatableModel*>(volume));
		QVERIFY2(probe.m_instrument.parameterModel(1) == nullptr,
			"index 1 named a parameter that no longer exists; it must be refused, not repointed");
		QVERIFY(probe.m_instrument.parameterName(1).isEmpty());
		QCOMPARE(probe.m_instrument.parameterModel(2), static_cast<AutomatableModel*>(pan));
		QCOMPARE(probe.m_instrument.parameterModel(3), static_cast<AutomatableModel*>(gain));
	}

	// Indices outside the list answer nothing, before and after the tree changes.
	void indicesOutsideTheListAnswerNothing()
	{
		ParameterProbe probe;
		FloatModel* const volume = probe.add(QStringLiteral("Volume"));
		QCOMPARE(probe.m_instrument.parameterCount(), 1);
		QCOMPARE(probe.m_instrument.parameterModel(0), static_cast<AutomatableModel*>(volume));
		QVERIFY(probe.m_instrument.parameterModel(-1) == nullptr);
		QVERIFY(probe.m_instrument.parameterModel(1) == nullptr);
		QVERIFY(probe.m_instrument.parameterName(-1).isEmpty());
		QVERIFY(probe.m_instrument.parameterName(1).isEmpty());
	}

	// The slots belong to one instrument: another instrument's models never enter them.
	void eachInstrumentKeepsItsOwnParameters()
	{
		ParameterProbe first;
		ParameterProbe second;
		FloatModel* const firstVolume = first.add(QStringLiteral("Volume"));
		FloatModel* const secondGain = second.add(QStringLiteral("Gain"));
		QCOMPARE(first.m_instrument.parameterCount(), 1);
		QCOMPARE(second.m_instrument.parameterCount(), 1);
		QCOMPARE(first.m_instrument.parameterModel(0), static_cast<AutomatableModel*>(firstVolume));
		QCOMPARE(second.m_instrument.parameterModel(0), static_cast<AutomatableModel*>(secondGain));
	}
};

QTEST_GUILESS_MAIN(InstrumentParameterStabilityTest)
#include "InstrumentParameterStabilityTest.moc"
