/*
 * DeviceToolsTest.cpp - rack splits, parameter search, aliases, randomise and blend (the chain-side tests: DeviceToolsChainTest.cpp)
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
/*! 0.5.0 L10 (W3): a parallel rack splits its input by band, mid / side or left / right and the
 *  sum puts it back together (MX-108); parameters are found by name or alias (MX-089) and renamed
 *  without changing their address (MX-097); new settings are randomised or blended from A/B
 *  (MX-093); a device carries compatibility options (MX-094) - each saved only when set and undone in one
 *  step. The post-fader, delta, clip-print, replace and folding tests are in DeviceToolsChainTest.cpp. */

#include <QtTest>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include <cmath>
#include <limits>
#include <vector>

#include "AudioBus.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DeviceOptions.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Mixer.h"
#include "ParameterAliases.h"
#include "ParameterControls.h"
#include "Plugin.h"
#include "ProjectJournal.h"
#include "Rack.h"
#include "RackSplit.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

constexpr float kRate = 44100.f;
constexpr double kTwoPi = 6.283185307179586;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

MixerChannel* channel(int index) { return Engine::mixer()->mixerChannel(index); }

QString ch(int index) { return control::channelIdOf(channel(index)); }

//! The built-in effect named @a name: its dev-<n> in plugin.list, or empty.
QString deviceNamed(const QString& name)
{
	for (const QJsonValue& device : run(QStringLiteral("plugin.list"), {{QStringLiteral("kind"), QStringLiteral("effect")}})
		.result.value(QStringLiteral("devices")).toArray())
	{
		if (device.toObject().value(QStringLiteral("name")).toString() == name) { return device.toObject().value(QStringLiteral("id")).toString(); }
	}
	return QString();
}

//! Load the built-in device named @a name onto @a target: its fx-<n>, or empty.
QString loadByName(const QString& target, const QString& name)
{
	const QString device = deviceNamed(name);
	if (device.isEmpty()) { return QString(); }
	return run(QStringLiteral("plugin.load"), {{QStringLiteral("target"), target}, {QStringLiteral("device"), device}})
		.result.value(QStringLiteral("id")).toString();
}

double parameterValue(const QString& target, const QString& plugin, const QString& name)
{
	// plugin.param_get reads ONE parameter, by 'name' (or 'index').
	const ControlResult read = run(QStringLiteral("plugin.param_get"), {{QStringLiteral("target"), target},
		{QStringLiteral("plugin"), plugin}, {QStringLiteral("name"), name}});
	return read.ok ? read.result.value(QStringLiteral("parameter")).toObject().value(QStringLiteral("value")).toDouble() : -1e9;
}

bool setParameter(const QString& target, const QString& plugin, const QString& name, double value)
{
	return run(QStringLiteral("plugin.param_set"), {{QStringLiteral("target"), target}, {QStringLiteral("plugin"), plugin},
		{QStringLiteral("name"), name}, {QStringLiteral("value"), value}}).ok;
}

//! The peak of the last half of @a frames of a @a hz sine through @a filter (one channel read).
float bandPeak(RackSplitFilter& filter, double hz, int frames)
{
	std::vector<float> block(static_cast<std::size_t>(frames) * 2);
	for (int f = 0; f < frames; ++f)
	{
		const auto x = static_cast<float>(std::sin(kTwoPi * hz * f / kRate));
		block[2 * f] = x;
		block[2 * f + 1] = x;
	}
	filter.process(block.data(), frames);
	float peak = 0.f;
	for (int f = frames / 2; f < frames; ++f) { peak = std::max(peak, std::abs(block[2 * f])); }
	return peak;
}

RackSplit bandsAt(float hz)
{
	RackSplit split;
	split.mode = RackSplitMode::Bands;
	split.crossovers[0] = hz;
	split.crossoverCount = 1;
	return split;
}

Effect* effectOn(int index)
{
	const std::vector<Effect*>& effects = channel(index)->m_fxChain.effects();
	return effects.empty() ? nullptr : effects.back();
}

//! The amplifier @a effect's Volume parameter, or nullptr.
AutomatableModel* volumeOf(Effect* effect)
{
	ControlResult error;
	return controlResolveParameter(effect, QStringLiteral("Volume"), 0, false, &error);
}

//! A device whose three parameters name themselves "gain", "gain" and "gain#2": the second
//! "gain" is the one that makes the key "id:gain#2" for the parameter that literally
//! names itself that. A LADSPA plug-in can own a port whose symbol ends in "#2".
class AliasCollisionEffect : public Effect
{
public:
	explicit AliasCollisionEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr}
	{
		m_first.setObjectName(QStringLiteral("gain"));
		m_second.setObjectName(QStringLiteral("gain"));
		m_third.setObjectName(QStringLiteral("gain#2"));
	}

	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

public:
	FloatModel m_first{0.f, 0.f, 1.f, 0.01f, this, QStringLiteral("First")};
	FloatModel m_second{0.f, 0.f, 1.f, 0.01f, this, QStringLiteral("Second")};
	FloatModel m_third{0.f, 0.f, 1.f, 0.01f, this, QStringLiteral("Third")};

private:
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor AliasCollisionEffect::s_descriptor
{
	"aliascollisiontest",
	"Alias key collision effect",
	"Three same-named parameters, one naming itself the generated key",
	"LMMS",
	0x0100,
	Plugin::Type::Effect,
	nullptr,
	nullptr,
	nullptr
};

//! A device whose ParameterControls list registers two models under one save key. Saving writes
//! each model under that key, so the second write used to overwrite the first one's value.
class RepeatedSaveKeyControls : public ParameterControls
{
public:
	explicit RepeatedSaveKeyControls(Effect* effect) : ParameterControls(effect, QStringLiteral("RepeatedSaveKeyControls")) {}
	using ParameterControls::addParameter;
	gui::EffectControlDialog* createView() override { return nullptr; }
};

class RepeatedSaveKeyEffect : public Effect
{
public:
	explicit RepeatedSaveKeyEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr}, m_controls{this}
	{
		m_controls.addParameter(&m_first, QStringLiteral("gain"));
		m_controls.addParameter(&m_second, QStringLiteral("gain"));
	}

	EffectControls* controls() override { return &m_controls; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

public:
	FloatModel m_first{0.f, 0.f, 1.f, 0.01f, this, QStringLiteral("First")};
	FloatModel m_second{0.f, 0.f, 1.f, 0.01f, this, QStringLiteral("Second")};

private:
	RepeatedSaveKeyControls m_controls;
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor RepeatedSaveKeyEffect::s_descriptor
{
	"repeatedsavekeytest",
	"Repeated save key effect",
	"Two parameters registered under one save key",
	"LMMS",
	0x0100,
	Plugin::Type::Effect,
	nullptr,
	nullptr,
	nullptr
};

/*! A device with ONE plain 0..200 number parameter, owned by the test itself.
 *
 *  new-p22-48: the NaN refusal is a property of the param_set handler, not of any module a
 *  build happens to ship, so the device that proves it is built here and put on the channel's
 *  own chain - controlEffectParameters() finds the model through findChildren, exactly as it
 *  does for a loaded device, and resolveControlEffect() finds the device by effect->id().
 */
class NonFiniteParameterEffect : public Effect
{
public:
	explicit NonFiniteParameterEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr} {}

	EffectControls* controls() override { return nullptr; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

public:
	FloatModel m_volume{100.f, 0.f, 200.f, 1.f, this, QStringLiteral("Volume")};

private:
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor NonFiniteParameterEffect::s_descriptor
{
	"nonfiniteparametertest",
	"Non-finite parameter effect",
	"One 0..200 number parameter, owned by the test",
	"LMMS",
	0x0100,
	Plugin::Type::Effect,
	nullptr,
	nullptr,
	nullptr
};

/*! A device with ONE plain 0..200 number parameter owned by its controls (like a real
 *  device's), plus the generic effect models every Effect carries (enabled, wet/dry mix,
 *  decay). Built by the test and put on a channel's own chain, so the blend test below
 *  needs no plug-in module of the build and cannot turn into a skip.
 */
class BlendTestControls : public ParameterControls
{
public:
	explicit BlendTestControls(Effect* effect) : ParameterControls(effect, QStringLiteral("BlendTestControls")) {}
	using ParameterControls::addParameter;
	gui::EffectControlDialog* createView() override { return nullptr; }

	FloatModel m_volume{100.f, 0.f, 200.f, 1.f, this, QStringLiteral("Volume")};
};

class BlendTestEffect : public Effect
{
public:
	explicit BlendTestEffect(Model* parent) : Effect{&s_descriptor, parent, nullptr}, m_controls{this}
	{
		m_controls.addParameter(&m_controls.m_volume, QStringLiteral("volume"));
	}

	EffectControls* controls() override { return &m_controls; }

protected:
	ProcessStatus processImpl(SampleFrame*, const f_cnt_t) override { return ProcessStatus::Continue; }

private:
	BlendTestControls m_controls;
	static const Plugin::Descriptor s_descriptor;
};

const Plugin::Descriptor BlendTestEffect::s_descriptor
{
	"blendtesteffectnewp1218",
	"Blend test effect",
	"One 0..200 number parameter, owned by its controls",
	"LMMS",
	0x0100,
	Plugin::Type::Effect,
	nullptr,
	nullptr,
	nullptr
};

} // namespace

class DeviceToolsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();

	void cleanupTestCase();

	//! MX-108: each band keeps its own frequencies, and two bands sum flat in level.
	void bandsSplitAndSumFlat();

	//! MX-108: mid / side and left / right parts add back to the input exactly.
	void midSideAndLeftRightAddBack();

	//! MX-108: rack.split needs two chains, renders through the rack, is saved and is undone.
	void aRackSplitIsSetSavedAndUndone();

	//! Repeating the current mode and crossover must not create a second journal step.
	void reapplyingAnUnchangedRackSplitDoesNotAddUndoStep();

	//! new-p22-13: 'crossovers' is an array in the command's args schema, so a number, string, boolean, null or
	//! object is refused before the handler - never read as "no crossovers" - and leaves the split untouched.
	void aNonArrayCrossoverIsRefusedBeforeTheHandler();

	//! new-p12-195: a split whose count exceeds the five frequencies the array holds is clamped where
	//! it is stored, and saving such a split reads nothing past the end of crossovers.
	void anOverlongCrossoverCountIsClampedAndSavedSafely();

	//! new-p12-194: crossovers above the output Nyquist frequency still sum flat at a 32 kHz output rate.
	void crossoversAboveNyquistStillSumFlatAtLowOutputRate();

	//! cluster 5258: three, four and six bands sum flat in level across every crossover region, which
	//! is what exactly one all-pass section per higher crossover gives.
	void bandsSumFlatThroughEveryCrossover();

	//! A 64-character alias keeps a supplementary Unicode character intact at the length limit.
	void aliasTruncationPreservesUnicodeCodePoints();

	//! MX-089 / MX-097: a parameter is found by its name, renamed, found by its alias, keeps its own name
	//! as its address, saves the alias only when set, and the rename undoes.
	void aParameterIsFoundAndRenamed();

	//! W6: an alias is kept by the parameter's stable key, so it follows the parameter when its display name changes
	//! (the project opened in another language). A project saved before W6 keyed it by the display name: that entry
	//! is still read by the name and is moved to the key, while an entry that names no parameter here is kept.
	void anAliasFollowsTheParameterNotItsName();

	//! A legacy alias remains available when the stable key already has a newer alias.
	void aLegacyAliasSurvivesWhenItsStableKeyIsAlreadyOccupied();
	void aLegacyAliasSurvivesWhenItsValueCannotBeStoredUnderItsKey();

	//! MX-097: the "#2" suffix a duplicate key gets is checked against every other parameter's
	//! own key too, so a device that owns a port named "gain" twice AND a port named "gain#2"
	//! still gives each parameter a key of its own.
	void generatedKeysNeverCollideWithALiteralParameterKey();

	//! Two parameters can SHOW the same display name (two sub-sections each naming a knob
	//! "Gain"), and each keeps its own alias under its own stable key. The report is a JSON
	//! object, so a display name can only name one of them - the report must still show BOTH
	//! aliases rather than letting the later one overwrite the earlier.
	void twoParametersWithTheSameDisplayNameBothKeepTheirAlias();

	//! A display name can equal ANOTHER parameter's stable key. The duplicate that is reported under
	//! its stable key must not be overwritten by the parameter whose display name is that key.
	void aDisplayNameEqualToAnotherStableKeyDoesNotOverwriteIt();

	//! The same collision in the other order: the parameter whose display name is a later
	//! duplicate's stable key comes FIRST, so its literal name must not be taken either.
	void aDisplayNameEqualToLaterStableKeyDoesNotOverwriteIt();

	//! MX-093: randomise moves every setting inside its range; blend sets the A/B midpoint; both undo.
	void settingsAreRandomisedAndBlended();

	//! new-p12-18: plugin.blend blends every stored parameter, including the effect-owned
	//! mix, decay and on/off switch that plugin.randomise deliberately leaves alone; if only
	//! those differ between the slots, blend still moves them (and undoes in one step).
	void blendMovesTheEffectOwnedMixDecayAndSwitch();

	//! MX-093: a seed is an unsigned 32-bit integer: one above int's range repeats its own roll rather than
	//! reading as zero, and one above 32 bits is refused rather than truncated.
	void randomiseKeepsLargeSeeds();

	//! A non-finite seed never reaches seedOf's uint32 cast: NaN fails the schema's integer check (floor(NaN) != NaN)
	//! before the handler runs, and the infinities are refused by the handler's range test. Nothing is written.
	void aNonFiniteSeedIsRefusedBeforeItIsRead();

	//! new-p22-48: a non-finite parameter VALUE never reaches the model either. The schema's number type accepts a
	//! NaN, so plugin.param_set's range check is what refuses it - written as "inside the range", so the NaN (which
	//! fails every comparison) is refused with the rest instead of being stored. The device is built by the test
	//! (NonFiniteParameterEffect) and put on the channel's own chain, so no module of the build is needed and the
	//! check cannot turn into a skip.
	void aNonFiniteParameterValueIsRefusedBeforeItIsStored();

	//! MX-093: randomise that changes nothing reports no change and takes no undo step of its own.
	void aRandomiseThatChangesNothingIsAnEmptyUndoStep();

	//! A device saves its list through Effect::saveSettings and reads it back through loadSettings. With two
	//! models under one key the saved value must be the first model's: the second is refused at registration.
	void aRepeatedSaveKeyKeepsTheFirstModelsValueThroughTheDeviceSave();

	//! new-p22-11: NaN compares false against every bound, so a crossover that is not a finite number would
	//! pass the range test and be stored. rack.split refuses it, keeps the split it had and takes no undo step;
	//! in-range frequencies still apply.
	void aNonFiniteCrossoverIsRefused();

	//! new-p22-11 (the other way in): a project element states crossovers as text, and Qt reads "nan" as a NaN
	//! float. Loading one drops it - a NaN has no clamped value - while an out-of-range frequency keeps its clamp.
	void aNonFiniteStoredCrossoverIsDroppedOnLoad();
};

//! Defined here rather than in DeviceToolsTestParts1.h (included below), which is at the
//! file-length ratchet; the synthetic device it drives is defined above.
void DeviceToolsTest::blendMovesTheEffectOwnedMixDecayAndSwitch() {
	// A device built by the test (BlendTestEffect), so no plug-in module of the build is
	// needed and this case cannot turn into a skip. Its Volume is owned by its controls,
	// like a real device's; enabled, Wet/Dry mix and Decay are the generic effect models.
	auto* effect = new BlendTestEffect(&channel(3)->m_fxChain);
	channel(3)->m_fxChain.appendEffect(effect);
	const QString fx = control::effectIdOf(effect);
	const QJsonObject device{{QStringLiteral("target"), ch(3)}, {QStringLiteral("plugin"), fx}};
	const auto param = [fx](const QString& name, double value) { return setParameter(ch(3), fx, name, value); };
	const auto valueOf = [fx](const QString& name) { return parameterValue(ch(3), fx, name); };
	QJsonObject store = device;
	store.insert(QStringLiteral("action"), QStringLiteral("store"));
	// Slot A: Volume 100, mix 0, decay 1000, on. Slot B: Volume 200, mix 1, decay 3000, on.
	QVERIFY(param(QStringLiteral("Volume"), 100.0));
	QVERIFY(param(QStringLiteral("Wet/Dry mix"), 0.0));
	QVERIFY(param(QStringLiteral("Decay"), 1000.0));
	QVERIFY(param(QStringLiteral("Effect enabled"), 1.0));
	store.insert(QStringLiteral("slot"), QStringLiteral("a"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	QVERIFY(param(QStringLiteral("Volume"), 200.0));
	QVERIFY(param(QStringLiteral("Wet/Dry mix"), 1.0));
	QVERIFY(param(QStringLiteral("Decay"), 3000.0));
	store.insert(QStringLiteral("slot"), QStringLiteral("b"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	// Heard now: Volume 40, mix -0.5, decay 500. The midpoint is 150 / 0.5 / 2000 - and the
	// mix and decay are effect-owned, the controls blend used to skip while answering success.
	QVERIFY(param(QStringLiteral("Volume"), 40.0));
	QVERIFY(param(QStringLiteral("Wet/Dry mix"), -0.5));
	QVERIFY(param(QStringLiteral("Decay"), 500.0));
	QJsonObject half = device;
	half.insert(QStringLiteral("amount"), 0.5);
	const ControlResult blended = run(QStringLiteral("plugin.blend"), half);
	QVERIFY2(blended.ok, qPrintable(blended.errorMessage));
	QVERIFY(std::abs(valueOf(QStringLiteral("Volume")) - 150.0) < 1e-3);
	QVERIFY(std::abs(valueOf(QStringLiteral("Wet/Dry mix")) - 0.5) < 1e-3);
	QVERIFY(std::abs(valueOf(QStringLiteral("Decay")) - 2000.0) < 1e-3);
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the blend is one undo step
	QVERIFY(std::abs(valueOf(QStringLiteral("Volume")) - 40.0) < 1e-3);
	QVERIFY(std::abs(valueOf(QStringLiteral("Wet/Dry mix")) + 0.5) < 1e-3);
	QVERIFY(std::abs(valueOf(QStringLiteral("Decay")) - 500.0) < 1e-3);
	// The on/off switch: stored on in A, off in B, heard on now; a full blend lands on B (off).
	QVERIFY(param(QStringLiteral("Effect enabled"), 1.0));
	store.insert(QStringLiteral("slot"), QStringLiteral("a"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	QVERIFY(param(QStringLiteral("Effect enabled"), 0.0));
	store.insert(QStringLiteral("slot"), QStringLiteral("b"));
	QVERIFY(run(QStringLiteral("plugin.ab"), store).ok);
	QVERIFY(param(QStringLiteral("Effect enabled"), 1.0));
	QJsonObject full = device;
	full.insert(QStringLiteral("amount"), 1.0);
	QVERIFY2(run(QStringLiteral("plugin.blend"), full).ok, "a blend where only the switch differs still succeeds");
	QVERIFY(!effect->isEnabled());
	QVERIFY(param(QStringLiteral("Effect enabled"), 1.0));
	// Sibling guard: plugin.randomise still leaves the device's own switch, mix and decay alone.
	QVERIFY(param(QStringLiteral("Wet/Dry mix"), 0.25));
	QJsonObject random = device;
	random.insert(QStringLiteral("amount"), 1.0);
	random.insert(QStringLiteral("seed"), 7);
	QVERIFY(run(QStringLiteral("plugin.randomise"), random).ok);
	QVERIFY(std::abs(valueOf(QStringLiteral("Wet/Dry mix")) - 0.25) < 1e-3);
	QVERIFY(std::abs(valueOf(QStringLiteral("Decay")) - 500.0) < 1e-3);
	QVERIFY(effect->isEnabled());
	channel(3)->m_fxChain.clear();
}

#include "DeviceToolsTestParts1.h"

// Defined here, not in DeviceToolsTestParts1.h, whose code-line count is at the file-length ratchet.
void DeviceToolsTest::aDisplayNameEqualToLaterStableKeyDoesNotOverwriteIt() {
	AliasCollisionEffect effect(nullptr);
	const QList<AutomatableModel*> all{&effect.m_first, &effect.m_second, &effect.m_third};
	// The FIRST parameter's display name is the THIRD parameter's stable key, and the third
	// is the later duplicate of "Gain": reserving every stable key must stop the first from
	// taking that name literally, or the third's fallback would overwrite its alias.
	effect.m_first.setDisplayName(parameteraliases::keysOf(&effect, all).at(2));
	effect.m_second.setDisplayName(QStringLiteral("Gain"));
	effect.m_third.setDisplayName(QStringLiteral("Gain"));
	DeviceOptions options;
	parameteraliases::setAlias(&effect, &effect.m_first, QStringLiteral("Alpha"), &options);
	parameteraliases::setAlias(&effect, &effect.m_second, QStringLiteral("Beta"), &options);
	parameteraliases::setAlias(&effect, &effect.m_third, QStringLiteral("Gamma"), &options);

	const QJsonObject reported = parameteraliases::toJson(&effect, options);
	QStringList values; for (auto it = reported.begin(); it != reported.end(); ++it) { values << it.value().toString(); } values.sort();
	QCOMPARE(values, QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"), QStringLiteral("Gamma")}));
}

void DeviceToolsTest::aNonFiniteCrossoverIsRefused() {
	// A fresh channel, so the split starts at "none" whatever the cases before this one did.
	const int index = Engine::mixer()->createChannel();
	QVERIFY(index > 0);
	Rack& rack = channel(index)->m_rack;
	QVERIFY(rack.addChain() >= 1);
	QCOMPARE(rack.split().mode, RackSplitMode::None);
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const int depthBefore = journal->undoDepth();
	const QJsonObject bands{{QStringLiteral("channel"), ch(index)}, {QStringLiteral("mode"), QStringLiteral("bands")}};
	const double nan = std::numeric_limits<double>::quiet_NaN();
	const double infinity = std::numeric_limits<double>::infinity();
	for (const double hz : {nan, infinity, -infinity})
	{
		QJsonObject refused = bands;
		refused.insert(QStringLiteral("crossovers"), QJsonArray{hz});
		QCOMPARE(run(QStringLiteral("rack.split"), refused).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(rack.split().mode, RackSplitMode::None);
		QCOMPARE(rack.split().crossoverCount, 0);
		QCOMPARE(journal->undoDepth(), depthBefore);
	}
	// One bad frequency refuses the whole array: the 1000 before the NaN is not stored either.
	QJsonObject mixed = bands;
	mixed.insert(QStringLiteral("crossovers"), QJsonArray{1000.0, nan});
	QCOMPARE(run(QStringLiteral("rack.split"), mixed).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(rack.split().crossoverCount, 0);
	// In-range frequencies still apply, as exactly one undo step, and the undo puts the split back.
	QJsonObject inRange = bands;
	inRange.insert(QStringLiteral("crossovers"), QJsonArray{1000.0, 15000.0});
	const ControlResult applied = run(QStringLiteral("rack.split"), inRange);
	QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
	QCOMPARE(rack.split().mode, RackSplitMode::Bands);
	QCOMPARE(rack.split().crossoverCount, 2);
	QCOMPARE(rack.split().crossovers[0], 1000.f);
	QCOMPARE(rack.split().crossovers[1], 15000.f);
	QCOMPARE(journal->undoDepth(), depthBefore + 1);
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(rack.split().mode, RackSplitMode::None);
	QCOMPARE(journal->undoDepth(), depthBefore);
}

void DeviceToolsTest::aNonFiniteStoredCrossoverIsDroppedOnLoad() {
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("rack"));
	element.setAttribute(QStringLiteral("split"), QStringLiteral("bands"));
	element.setAttribute(QStringLiteral("crossovers"), QStringLiteral("nan,1000,40000"));
	RackSplit loaded;
	loaded.load(element);
	QCOMPARE(loaded.mode, RackSplitMode::Bands);
	// The NaN is dropped where it is read; 40 kHz is out of range but finite, so it keeps its clamp.
	QCOMPARE(loaded.crossoverCount, 2);
	QCOMPARE(loaded.crossovers[0], 1000.f);
	QCOMPARE(loaded.crossovers[1], RackSplit::MaxCrossoverHz);
}

QTEST_MAIN(DeviceToolsTest)
#include "DeviceToolsTest.moc"
