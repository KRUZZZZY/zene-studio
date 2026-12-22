/*
 * ControlInstrumentParameterStabilityTest.cpp - cluster new-p14-118: the indexed control commands
 * keep addressing the same model while an instrument's parameters are destroyed and added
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

//! plugin.param_get / plugin.param_set / dsp.get_state address a device parameter by an index that
//! is read in one call and used in a later one (a tool lists the parameters, the user edits the
//! device, the tool writes "index 2"). controlInstrumentParameters() handed out the position in a
//! list it rebuilt per call: a destroyed parameter pulled every later parameter one index down, and
//! a parameter the instrument gained was inserted before the linked-model-group parameters a hosted
//! device publishes its ports in (ControlDeviceSupport.cpp appendLinkedModelGroupParameters) - so
//! index 2 named a different model than the one the earlier reply named.
//!
//! These cases drive the shipping command path (the registry's own handlers, the same ones a
//! client calls) through a deletion and an addition and hold the indices that were handed out:
//!  * a destroyed parameter's index is refused, not answered with its neighbour;
//!  * a parameter added later takes the next free index, so the port keeps its own;
//!  * the setter writes the model the index named, and dsp.get_state lists the same indices.

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <memory>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "LinkedModelGroups.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

const Plugin::Descriptor s_probeDescriptor{
	"controlparameterprobe", "Control parameter probe", "Test probe",
	"Zene Studio test suite", 0x0100, Plugin::Type::Instrument, nullptr, nullptr, nullptr};

/*! An instrument whose parameters a test can destroy and add while the control surface watches.
 *  Its models are QObject children exactly like a product instrument's, and the linked group is the
 *  shape a hosted device publishes its ports in. */
class ControlParameterProbe final : public Instrument
{
public:
	explicit ControlParameterProbe(InstrumentTrack* track) : Instrument(track, &s_probeDescriptor) {}

	FloatModel* addParameter(Model* parent, const QString& name)
	{
		return new FloatModel(0.0f, 0.0f, 1.0f, 0.01f, parent, name);
	}

	gui::PluginView* instantiateView(QWidget*) override { return nullptr; }
	QString nodeName() const override { return QStringLiteral("controlparameterprobe"); }
	void saveSettings(QDomDocument&, QDomElement&) override {}
	void loadSettings(const QDomElement&) override {}
};

//! A track carrying the probe with Volume, Pan and one linked-group port, in that order.
//! The port has no QObject parent, which is the shape a hosted device publishes its ports in:
//! Lv2Proc::createPort() constructs each control-port model with a nullptr parent and only names it,
//! so the port is reached through its LinkedModelGroup and not through the instrument's own tree.
struct ProbeTrack
{
	ProbeTrack()
	{
		track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		instrument = new ControlParameterProbe(track);
		track->setInstrumentForTest(instrument);
		volume = instrument->addParameter(instrument, QStringLiteral("Volume"));
		pan = instrument->addParameter(instrument, QStringLiteral("Pan"));
		group = new LinkedModelGroup(instrument);
		port = std::make_unique<FloatModel>(0.5f, 0.0f, 1.0f, 0.01f, nullptr, QStringLiteral("Port A"));
		group->addModel(port.get(), QStringLiteral("port_a"));
	}
	~ProbeTrack()
	{
		if (track != nullptr) { control::removeTrack(track); }
	}
	ProbeTrack(const ProbeTrack&) = delete;
	ProbeTrack& operator=(const ProbeTrack&) = delete;

	QString target() const { return control::trackIdOf(track); }

	InstrumentTrack* track = nullptr;
	ControlParameterProbe* instrument = nullptr;
	FloatModel* volume = nullptr;
	FloatModel* pan = nullptr;
	LinkedModelGroup* group = nullptr;
	std::unique_ptr<FloatModel> port;
	FloatModel* gain = nullptr;
};

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

ControlResult readParameter(const QString& target, int index)
{
	return run(QStringLiteral("plugin.param_get"), {{QStringLiteral("target"), target},
		{QStringLiteral("plugin"), QStringLiteral("inst")}, {QStringLiteral("index"), index}});
}

//! The name index \a index answers with, or an empty string when the read is refused.
QString parameterNameAt(const QString& target, int index)
{
	const ControlResult read = readParameter(target, index);
	if (!read.ok) { return QString(); }
	return read.result.value(QStringLiteral("parameter")).toObject()
		.value(QStringLiteral("name")).toString();
}

//! "index:name" of every parameter dsp.get_state reports for the target's instrument.
QStringList listedParameters(const QString& target)
{
	QStringList listed;
	const ControlResult state = run(QStringLiteral("dsp.get_state"), {{QStringLiteral("target"), target}});
	if (!state.ok) { return listed; }
	const QJsonArray chains = state.result.value(QStringLiteral("chains")).toArray();
	if (chains.isEmpty()) { return listed; }
	const QJsonArray parameters = chains.at(0).toObject().value(QStringLiteral("instrument"))
		.toObject().value(QStringLiteral("parameters")).toArray();
	for (const QJsonValue& value : parameters)
	{
		const QJsonObject parameter = value.toObject();
		listed << QStringLiteral("%1:%2").arg(parameter.value(QStringLiteral("index")).toInt())
			.arg(parameter.value(QStringLiteral("name")).toString());
	}
	return listed;
}

} // namespace

class ControlInstrumentParameterStabilityTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	// The failure the reviewer described: index 1 was read, the parameter behind it was destroyed,
	// and index 1 then answered with the model that used to be index 2.
	void aDestroyedParameterIndexIsRefusedNotRepointed()
	{
		ProbeTrack probe;
		const QString target = probe.target();
		QCOMPARE(parameterNameAt(target, 0), QStringLiteral("Volume"));
		QCOMPARE(parameterNameAt(target, 1), QStringLiteral("Pan"));
		QCOMPARE(parameterNameAt(target, 2), QStringLiteral("Port A"));

		delete probe.pan;

		const ControlResult gone = readParameter(target, 1);
		QVERIFY2(!gone.ok, "a destroyed parameter's index was answered with another parameter");
		QVERIFY(gone.errorKind == ControlErrorKind::NotFound);
		QCOMPARE(parameterNameAt(target, 0), QStringLiteral("Volume"));
		QCOMPARE(parameterNameAt(target, 2), QStringLiteral("Port A"));
	}

	// The other half: a parameter the instrument gains is inserted before the linked-group ports in
	// the rebuilt list, so the port index a client already holds names the new parameter.
	void anAddedParameterDoesNotTakeThePortIndex()
	{
		ProbeTrack probe;
		const QString target = probe.target();
		QCOMPARE(parameterNameAt(target, 2), QStringLiteral("Port A"));

		probe.gain = probe.instrument->addParameter(probe.instrument, QStringLiteral("Gain"));

		QCOMPARE(parameterNameAt(target, 1), QStringLiteral("Pan"));
		QCOMPARE(parameterNameAt(target, 2), QStringLiteral("Port A"));
		QCOMPARE(parameterNameAt(target, 3), QStringLiteral("Gain"));
	}

	// Writing through the stable index must reach the model that index named, not its neighbour.
	void theSetterWritesTheModelTheIndexNamed()
	{
		ProbeTrack probe;
		const QString target = probe.target();
		QCOMPARE(parameterNameAt(target, 2), QStringLiteral("Port A"));
		probe.gain = probe.instrument->addParameter(probe.instrument, QStringLiteral("Gain"));

		const ControlResult written = run(QStringLiteral("plugin.param_set"),
			{{QStringLiteral("target"), target}, {QStringLiteral("plugin"), QStringLiteral("inst")},
				{QStringLiteral("index"), 2}, {QStringLiteral("value"), 0.75}});
		QVERIFY2(written.ok, qPrintable(written.errorMessage));
		QCOMPARE(probe.port->value(), 0.75f);
		QCOMPARE(probe.gain->value(), 0.0f);
	}

	// The listing a client reads carries the same indices the indexed commands accept.
	void theListingCarriesTheSameIndices()
	{
		ProbeTrack probe;
		const QString target = probe.target();
		const QStringList before{QStringLiteral("0:Volume"), QStringLiteral("1:Pan"),
			QStringLiteral("2:Port A")};
		QCOMPARE(listedParameters(target), before);  // what the client read first

		delete probe.pan;
		probe.gain = probe.instrument->addParameter(probe.instrument, QStringLiteral("Gain"));

		const QStringList expected{QStringLiteral("0:Volume"), QStringLiteral("2:Port A"),
			QStringLiteral("3:Gain")};
		QCOMPARE(listedParameters(target), expected);
	}
};

QTEST_GUILESS_MAIN(ControlInstrumentParameterStabilityTest)
#include "ControlInstrumentParameterStabilityTest.moc"
