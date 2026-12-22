/*
 * ControlModulatorCommandsTest.cpp - the SURFACE half of the #602 modulation
 *                                    layer: the ten registered commands, their
 *                                    schemas, their SPEC A16 classes, their
 *                                    typed refusals and their inverses - plus
 *                                    the note.expression.* group, which is #602's
 *                                    per-note half driving task #601's own
 *                                    fields.
 *
 * The ENGINE half (the LFO arithmetic, the target resolver, the per-block write,
 * the allocation-free path and the persistence round trip) is
 * ModulationLayerTest.cpp. They are two files for the same reason the rack
 * group's are: this fork's file-length ratchet measures a file as a unit.
 *
 * The load-bearing case is `bindDriveUndoAndRebind`: a modulator is created,
 * a parameter is bound to it, the PUBLISHED runtime is applied for a block (the
 * real audio path, minus the Song wrapper), and control.undo then has to take
 * both the route and the parameter back. A modulator that could not be undone
 * would leave a parameter permanently offset, which is the failure this group
 * exists to prevent.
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

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <cstdio>
#include <limits>

#include "AllocationProbe.h"
#include "ControlModulationSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "ModulationLayer.h"
#include "ModulationTestSupport.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace modtest;

namespace
{

const ModulationLayer& layer() { return Engine::getSong()->modulationLayer().layer(); }
const ModulationRuntime& runtime() { return Engine::getSong()->modulationLayer().runtime(); }

QJsonObject targetArgs(const QString& modulator, const char* parameter, double depth)
{
	return QJsonObject{{QStringLiteral("modulator"), modulator},
		{QStringLiteral("channel"), channelIdOf()},
		{QStringLiteral("chain"), kDrivenChain},
		{QStringLiteral("effect"), 0},
		{QStringLiteral("parameter"), QString::fromLatin1(parameter)},
		{QStringLiteral("depth"), depth}};
}

//! @a args with one address field replaced by @a value: a chain or effect the
//! fixture's rack does not have (cluster new-p23-50).
QJsonObject addressWith(const QJsonObject& args, const char* key, int value)
{
	QJsonObject copy = args;
	copy.insert(QString::fromLatin1(key), value);
	return copy;
}

//! Cluster new-p16-41: @a args are refused as invalid - the shape a non-finite
//! value must take, so that it is never stored and never reaches the runtime.
bool refusedNaN(const QString& id, const QJsonObject& args)
{
	return run(id, args).errorKind == ControlErrorKind::InvalidArgs;
}

const control::ReversibilityEntry* contractRow(const QString& id)
{
	return control::ReversibilityTable::instance().lookup(id);
}

//! Release the layer's vector buffer, so a later refill to the cap cannot fit
//! in it: the move in moveLayerStorage() then does not depend on the growth
//! factor or on the capacity an earlier test left behind.
void releaseLayerStorage()
{
	Engine::getSong()->modulationLayer().edit([](ModulationLayer& target, ModulationRuntime&) {
		target = ModulationLayer{};
		return true;
	});
}

//! One nested edit that forces the layer's vector to reallocate: modulator 0
//! (with its routes) is kept, the layer is cleared and refilled to the cap.
//! The re-add of MaxModulators cannot fit in the small capacity left by
//! releaseLayerStorage() + two modulators, whatever the growth factor.
void moveLayerStorage()
{
	Engine::getSong()->modulationLayer().edit([](ModulationLayer& target, ModulationRuntime&) {
		Modulator kept;
		if (const Modulator* const first = target.modulator(0)) { kept = *first; }
		target.clear();
		target.insertModulator(0, kept);
		for (int i = 1; i < ModulationLayer::MaxModulators; ++i)
		{
			Modulator filler;
			filler.name = QStringLiteral("Filler %1").arg(i);
			target.insertModulator(i, filler);
		}
		return true;
	});
}

//! Two routes on modulator 0, driven for one block, so the layer captured
//! bases that differ from the models' values: the next edit's restore writes
//! the models back and emits dataChanged().
bool prepareTwoBoundRoutes()
{
	releaseLayerStorage();
	FloatModel* const gain = gainModel();
	FloatModel* const pan = panModel();
	if (gain == nullptr || pan == nullptr) { return false; }
	gain->setValue(30.0f, false);
	pan->setValue(0.0f, false);
	if (!run(QStringLiteral("modulator.create"),
		{{QStringLiteral("name"), QStringLiteral("Depth")}}).ok)
	{
		return false;
	}
	if (!run(QStringLiteral("modulator.target_set"),
		targetArgs(QStringLiteral("modulator-0"), "Gain", 0.1)).ok)
	{
		return false;
	}
	if (!run(QStringLiteral("modulator.target_set"),
		targetArgs(QStringLiteral("modulator-0"), "Panning", 0.1)).ok)
	{
		return false;
	}
	applyModulationBlock(runtime(), 0.25);
	return valueOf(gain) != 30.0f;
}

//! Run @a command with a one-shot dataChanged() hook that edits the layer:
//! the real reentrant path, no timer, thread or sleep.
ControlResult runWithLayerMove(const QString& command, const QJsonObject& args)
{
	bool reentered = false;
	const QMetaObject::Connection hook = QObject::connect(gainModel(), &Model::dataChanged,
		gainModel(), [&reentered]() {
			if (reentered) { return; }
			reentered = true;
			moveLayerStorage();
		});
	const ControlResult result = run(command, args);
	QObject::disconnect(hook);
	return result;
}

} // namespace


class ControlModulatorCommandsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		QString why;
		QVERIFY2(initRackFixture(&why), qPrintable(why));
	}

	void cleanupTestCase() { teardownRackFixture(); }

	/*! Every test starts from a layer nobody has edited - and NOT from
	 *  Song::clearProject(), which rebuilds the mixer and would take the
	 *  shared rack fixture (RackTestSupport.h) out from under the tests that
	 *  follow. The fixture is built once, in initTestCase.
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
		ControlRegistry::instance()->clearTransactions();
	}

	//! Both groups declare the contract's parts: a group.verb id, both schemas,
	//! a description, an empty requires (headless parity, SPEC A13) and the
	//! mutating flag the A16 table expects.
	void requiredCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QStringList mutating = {
			QStringLiteral("modulator.create"), QStringLiteral("modulator.remove"),
			QStringLiteral("modulator.rate_set"), QStringLiteral("modulator.target_set"),
			QStringLiteral("modulator.depth_set"), QStringLiteral("modulator.per_sample_set"),
			QStringLiteral("modulator.target_remove"),
			QStringLiteral("note.expression_set"), QStringLiteral("note.expression_clear")};
		const QStringList all = mutating
			+ QStringList{QStringLiteral("modulator.get_state"),
				QStringLiteral("note.expression_get")};
		for (const QString& id : all)
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing %1").arg(id)));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY(!cmd->argsSchema.isEmpty());
			QVERIFY(!cmd->resultSchema.isEmpty());
			QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requires excuse"));
			QCOMPARE(cmd->mutating, mutating.contains(id));
		}
		// The group name is the id's own prefix, which is what the MCP bridge
		// derives its tool grouping from.
		QCOMPARE(registry->command(QStringLiteral("modulator.get_state"))->group,
			QStringLiteral("modulator"));
		QCOMPARE(registry->command(QStringLiteral("note.expression_set"))->group,
			QStringLiteral("note"));
		evidence("group-registered", QStringLiteral("10 commands, ids and schemas"));
	}

	//! A fresh project reports an empty layer that drives nothing - the state
	//! the engine was in before this feature existed.
	void aFreshProjectReportsAnEmptyLayer()
	{
		const QJsonObject state = run(QStringLiteral("modulator.get_state")).result;
		QCOMPARE(state.value(QStringLiteral("modulator_count")).toInt(), 0);
		QCOMPARE(state.value(QStringLiteral("driving")).toInt(), 0);
		QCOMPARE(state.value(QStringLiteral("engine_active")).toBool(), false);
		QCOMPARE(state.value(QStringLiteral("modulators")).toArray().size(), 0);
		QCOMPARE(state.value(QStringLiteral("max_modulators")).toInt(),
			ModulationLayer::MaxModulators);
	}

	//! Every successful edit of the modulation layer dirties the project, so closing without a
	//! manual save prompts instead of losing the modulation (new-p8-45). Each step starts from a
	//! clean project and must leave it modified; a refused edit must leave it clean.
	void everyModulatorEditMarksTheProjectModified()
	{
		Song* const song = Engine::getSong();
		const auto clean = [song]() { song->noteProjectSaved(song->projectFileName()); };
		const auto step = [&clean, song](const QString& command, const QJsonObject& args) {
			clean();
			QVERIFY2(!song->isModified(), "could not mark the project clean");
			const ControlResult result = run(command, args);
			QVERIFY2(result.ok, qPrintable(command + QStringLiteral(": ") + result.errorMessage));
			QVERIFY2(song->isModified(), qPrintable(command + QStringLiteral(" left the project clean")));
		};

		step(QStringLiteral("modulator.create"), {{QStringLiteral("name"), QStringLiteral("Dirty")}});
		const QString id = QStringLiteral("modulator-0");
		step(QStringLiteral("modulator.rate_set"), {{QStringLiteral("modulator"), id}, {QStringLiteral("rate"), 2.0}});
		step(QStringLiteral("modulator.target_set"), targetArgs(id, "Gain", 0.25));
		step(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), id}, {QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.5}});
		step(QStringLiteral("modulator.per_sample_set"),
			{{QStringLiteral("modulator"), id}, {QStringLiteral("target"), 0}, {QStringLiteral("per_sample"), true}});
		step(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), id}, {QStringLiteral("target"), 0}});
		step(QStringLiteral("modulator.remove"), {{QStringLiteral("modulator"), id}});

		// A refused edit changes nothing, so it must not dirty the project.
		clean();
		const ControlResult refused = run(QStringLiteral("modulator.remove"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-9")}});
		QVERIFY(!refused.ok);
		QVERIFY(!song->isModified());
	}

	//! THE LOAD-BEARING CASE: create, bind, drive a block, undo - twice, so a
	//! re-bind after the undo is proven to work as well.
	void bindDriveUndoAndRebind()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		gain->setValue(40.0f, false);

		const ControlResult created = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Wobble")},
				{QStringLiteral("rate"), 1.0}, {QStringLiteral("shape"), QStringLiteral("sine")}});
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		const QString id = created.result.value(QStringLiteral("modulator")).toString();
		QCOMPARE(id, QStringLiteral("modulator-0"));

		const ControlResult bound = run(QStringLiteral("modulator.target_set"),
			targetArgs(id, "Gain", 0.25));
		QVERIFY2(bound.ok, qPrintable(bound.errorMessage));
		QCOMPARE(bound.result.value(QStringLiteral("target_count")).toInt(), 1);
		QCOMPARE(runtime().entryCount, 1);
		QCOMPARE(runtime().entries[0].base, 40.0f);

		// The published runtime, applied for one block at a quarter cycle.
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 40.0f + 0.25f * 100.0f);
		evidence("surface-drive",
			QStringLiteral("base 40 + depth 0.25 * range 100 = %1")
				.arg(static_cast<double>(valueOf(gain))));

		// ONE undo takes the route back AND hands the parameter back.
		QVERIFY2(run(QStringLiteral("control.undo")).ok, "control.undo refused the bind");
		QCOMPARE(layer().modulator(0)->routeCount(), 0);
		QCOMPARE(runtime().entryCount, 0);
		QCOMPARE(valueOf(gain), 40.0f);
		// And it does not write anything afterwards: the layer drives nothing.
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 40.0f);

		// Re-bind after the undo: the base is re-captured from the value the
		// parameter was handed back to.
		gain->setValue(10.0f, false);
		QVERIFY(run(QStringLiteral("modulator.target_set"), targetArgs(id, "Gain", 0.5)).ok);
		QCOMPARE(runtime().entries[0].base, 10.0f);
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 10.0f + 0.5f * 100.0f);

		// A remove hands the parameter back and drops the write target with it.
		QVERIFY(run(QStringLiteral("modulator.remove"),
			{{QStringLiteral("modulator"), id}}).ok);
		QCOMPARE(layer().modulatorCount(), 0);
		QCOMPARE(runtime().entryCount, 0);
		QCOMPARE(valueOf(gain), 10.0f);
		// Its inverse re-inserts the modulator with the route list intact.
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layer().modulatorCount(), 1);
		QCOMPARE(layer().modulator(0)->routeCount(), 1);
		QCOMPARE(runtime().entryCount, 1);
	}

	//! The same depth on two parameters with different ranges: the fraction of
	//! each range is what is shared, which is the whole point of #602.
	void oneModulatorDrivesASetOfParameters()
	{
		FloatModel* const gain = gainModel();
		FloatModel* const pan = panModel();
		QVERIFY(gain != nullptr && pan != nullptr);
		gain->setValue(0.0f, false);
		pan->setValue(0.0f, false);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Both")},
				{QStringLiteral("rate"), 1.0}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.2)).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", 0.2)).ok);
		QCOMPARE(runtime().entryCount, 2);
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 20.0f);
		QCOMPARE(valueOf(pan), 40.0f);
		evidence("set-of-parameters",
			QStringLiteral("one depth 0.2 moved 0..100 by 20 and -100..100 by 40"));
	}

	//! Q050-164: per_sample_set changes how the route is evaluated, right away, keeps its depth and
	//! base, is one undo step each way, and a repeated value records nothing.
	void perSampleSetSwitchesEvaluationAndIsOneUndoStep()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		gain->setValue(30.0f, false);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Fast")}, {QStringLiteral("rate"), 20.0}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.1)).ok);
		const float base = runtime().entries[0].base;
		const auto setSwitch = [](const QJsonValue& value) {
			return run(QStringLiteral("modulator.per_sample_set"),
				{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
					{QStringLiteral("target"), 0}, {QStringLiteral("per_sample"), value}});
		};
		const auto reported = [] {
			return run(QStringLiteral("modulator.get_state")).result.value(QStringLiteral("modulators")).toArray()
				.at(0).toObject().value(QStringLiteral("targets")).toArray()
				.at(0).toObject().value(QStringLiteral("per_sample")).toBool();
		};
		const auto rendersARamp = [gain] {
			AutomatableModel::incrementPeriodCounter();
			applyModulationBlock(runtime(), 0.013, ModulationBlock{256, 44100});
			return gain->automationRamp() != nullptr;
		};
		QVERIFY(!reported());
		QVERIFY(!rendersARamp());

		const ControlResult on = setSwitch(true);
		QVERIFY2(on.ok, qPrintable(on.errorMessage));
		QVERIFY(reported());
		QVERIFY(rendersARamp());
		QCOMPARE(runtime().entries[0].depth, 0.1f);
		QCOMPARE(runtime().entries[0].base, base);

		// Asking for what it already is changes nothing and adds no undo step.
		QVERIFY(setSwitch(true).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!reported());
		QVERIFY(!rendersARamp());
		QVERIFY(run(QStringLiteral("control.redo")).ok);
		QVERIFY(reported());
		QVERIFY(rendersARamp());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layer().modulator(0)->routeCount(), 1);  // the undo took the switch, not the bind

		QVERIFY(!setSwitch(QStringLiteral("yes")).ok);
		QCOMPARE(run(QStringLiteral("modulator.per_sample_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 7}, {QStringLiteral("per_sample"), true}}).errorKind,
			ControlErrorKind::NotFound);
		QVERIFY(!reported());
	}

	//! depth_set changes the amount and KEEPS the base; rate_set switching the
	//! modulator off hands every target back.
	void depthAndRateKeepTheirPromises()
	{
		FloatModel* const gain = gainModel();
		QVERIFY(gain != nullptr);
		gain->setValue(30.0f, false);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Amount")},
				{QStringLiteral("rate"), 1.0}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.1)).ok);
		const float base = runtime().entries[0].base;
		QCOMPARE(base, 30.0f);

		QVERIFY(run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.4}}).ok);
		// A depth change is not a move of the parameter: the base is kept.
		QCOMPARE(runtime().entries[0].base, base);
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 30.0f + 0.4f * 100.0f);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(runtime().entries[0].depth, 0.1f);

		// Switching the modulator off hands the parameter back and writes
		// nothing, while the route stays bound.
		QVERIFY(run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("active"), false}}).ok);
		QCOMPARE(valueOf(gain), 30.0f);
		QCOMPARE(runtime().entries[0].model.isNull(), false);
		applyModulationBlock(runtime(), 0.25);
		QCOMPARE(valueOf(gain), 30.0f);
		QVERIFY(run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("active"), true}, {QStringLiteral("rate"), 4.0},
				{QStringLiteral("shape"), QStringLiteral("square")}}).ok);
		QCOMPARE(layer().modulator(0)->source.rateHz, 4.0f);
		QCOMPARE(layer().modulator(0)->source.shape, ModulationShape::Square);
	}

	//! Cluster new-p18-1: a repeated depth is a successful no-op, so Ctrl+Z
	//! still undoes the real depth edit underneath it.
	void identicalDepthSetDoesNotShadowUndo()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Depth")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.1)).ok);
		QVERIFY(run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.4}}).ok);
		QVERIFY(run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.4}}).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layer().modulator(0)->routes[0].depth, 0.1f);
	}

	//! The rate_set sibling follows the same no-op rule as depth_set.
	void identicalRateSetDoesNotShadowUndo()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Rate")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("rate"), 2.0}}).ok);
		QVERIFY(run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("rate"), 2.0}}).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layer().modulator(0)->source.rateHz, 1.0f);
	}

	//! new-p9-197 r3: create may be born per-voice on a track ('trigger' + 'per_voice'), refused
	//! exactly as voice_set refuses a triggerless per-voice modulator, and one undo step.
	void createCanBeBornPerVoiceOnATrack()
	{
		const ControlResult refused = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Orphan")}, {QStringLiteral("per_voice"), true}});
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulatorCount(), 0);

		const ControlResult track = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		QVERIFY(!trackId.isEmpty());

		const ControlResult created = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Born")},
				{QStringLiteral("per_voice"), true}, {QStringLiteral("trigger"), trackId}});
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		QCOMPARE(layer().modulatorCount(), 1);
		QVERIFY(layer().modulator(0)->source.perVoice);
		QVERIFY(layer().modulator(0)->source.triggerTrack >= 0);

		QVERIFY2(run(QStringLiteral("control.undo")).ok, "control.undo refused the create");
		QCOMPARE(layer().modulatorCount(), 0);
	}

	//! The voice_set sibling must leave the preceding trigger change as one undo.
	void identicalVoiceSetDoesNotShadowUndo()
	{
		const ControlResult track = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		QVERIFY(!trackId.isEmpty());
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Voice")}}).ok);
		const QJsonObject args{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
			{QStringLiteral("per_voice"), false}, {QStringLiteral("trigger"), trackId}};
		QVERIFY(run(QStringLiteral("modulator.voice_set"), args).ok);
		QVERIFY(run(QStringLiteral("modulator.voice_set"), args).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(layer().modulator(0)->source.triggerTrack, -1);
	}

	//! Cluster new-p21-33: the parameter write inside the restore emits
	//! dataChanged(); a slot connected to it may edit the layer itself, and the
	//! layer's storage MOVES. The commands must report target_count from the
	//! layer as it is after the edit, not from a pointer they captured before it.
	//! One test for the depth_set and target_remove siblings. The two reentrant
	//! inserts are placed so each one grows the layer vector exactly when it
	//! runs (the suite leaves the layer's capacity at one, and the vector
	//! doubles): the indices keep, the storage moves.
	void routeCountIsReadFromAfterTheEditMovesTheLayer()
	{
		FloatModel* const gain = gainModel();
		FloatModel* const pan = panModel();
		QVERIFY(gain != nullptr && pan != nullptr);
		gain->setValue(30.0f, false);
		pan->setValue(0.0f, false);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Depth")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Filler")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.1)).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", 0.1)).ok);
		// The parameters now differ from the bases the layer captured, so the
		// restore inside the edit writes them back and emits dataChanged().
		applyModulationBlock(runtime(), 0.25);
		QVERIFY(valueOf(gain) != 30.0f);

		// The first reentrant edit: one more modulator at the end.
		bool reentered = false;
		const QMetaObject::Connection first = QObject::connect(gain, &Model::dataChanged,
			gain, [&reentered]() {
				if (reentered) { return; }
				reentered = true;
				Engine::getSong()->modulationLayer().edit(
					[](ModulationLayer& target, ModulationRuntime&) {
						Modulator extra;
						extra.name = QStringLiteral("Reentrant");
						return target.insertModulator(target.modulatorCount(), extra);
					});
			});
		const ControlResult depthSet = run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.4}});
		QObject::disconnect(first);
		QVERIFY2(depthSet.ok, qPrintable(depthSet.errorMessage));
		// 0 if it read through the moved-from modulator, 2 for the two bound routes.
		QCOMPARE(depthSet.result.value(QStringLiteral("target_count")).toInt(), 2);

		// One more modulator, so the second reentrant insert grows the vector again.
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Extra")}}).ok);
		applyModulationBlock(runtime(), 0.25);
		QVERIFY(valueOf(gain) != 30.0f);

		bool reenteredAgain = false;
		const QMetaObject::Connection second = QObject::connect(gain, &Model::dataChanged,
			gain, [&reenteredAgain]() {
				if (reenteredAgain) { return; }
				reenteredAgain = true;
				Engine::getSong()->modulationLayer().edit(
					[](ModulationLayer& target, ModulationRuntime&) {
						Modulator extra;
						extra.name = QStringLiteral("ReentrantAgain");
						return target.insertModulator(target.modulatorCount(), extra);
					});
			});
		const ControlResult removed = run(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}});
		QObject::disconnect(second);
		QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
		// One of the two bound routes remains: 1, or 0 through the stale pointer.
		QCOMPARE(removed.result.value(QStringLiteral("target_count")).toInt(), 1);
	}

	//! Cluster new-p9-49: the parameter write inside the edit's restore emits
	//! dataChanged(); a slot connected to it may edit the layer itself, and the
	//! nested edit here CLEARS the layer and re-adds MaxModulators (keeping
	//! modulator 0 and its routes), so the layer's vector is GUARANTEED to
	//! reallocate. No Modulator* captured before the edit may be read after it:
	//! every route command re-resolves the layer and treats a missing modulator
	//! as zero routes. Covers the depth_set, per_sample_set and target_remove
	//! siblings.
	void routeCommandsReResolveAfterAReentrantLayerEdit()
	{
		struct Case
		{
			QString command;
			QJsonObject args;
			int expectedCount;
		};
		const Case cases[] = {
			{QStringLiteral("modulator.depth_set"),
				{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
					{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 0.4}}, 2},
			{QStringLiteral("modulator.per_sample_set"),
				{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
					{QStringLiteral("target"), 0}, {QStringLiteral("per_sample"), true}}, 2},
			{QStringLiteral("modulator.target_remove"),
				{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
					{QStringLiteral("target"), 0}}, 1},
		};
		for (const Case& one : cases)
		{
			resetLayer();
			QVERIFY2(prepareTwoBoundRoutes(), qPrintable(one.command));
			const ControlResult result = runWithLayerMove(one.command, one.args);
			QVERIFY2(result.ok, qPrintable(one.command + QStringLiteral(": ") + result.errorMessage));
			// The count after the edit - never one read through the freed pointer.
			const int count = result.result.value(QStringLiteral("target_count")).toInt();
			QVERIFY2(count == one.expectedCount,
				qPrintable(QStringLiteral("%1 reported target_count %2, expected %3")
					.arg(one.command).arg(count).arg(one.expectedCount)));
		}
	}

	//! Cluster 201: the route creation contract rejects invalid depth values but
	//! keeps both inclusive endpoints usable.
	void targetSetEnforcesDocumentedDepthRange()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Depth bounds")}}).ok);
		const ControlResult track = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const ControlResult invalidInstrumentDepth = run(QStringLiteral("modulator.instrument_target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), track.result.value(QStringLiteral("track")).toString()},
				{QStringLiteral("parameter"), QStringLiteral("Unavailable")},
				{QStringLiteral("depth"), 5.0}});
		QCOMPARE(invalidInstrumentDepth.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(invalidInstrumentDepth.errorMessage.contains(QStringLiteral("'depth'")));
		QCOMPARE(layer().modulator(0)->routeCount(), 0);

		ControlResult result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 5.0));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulator(0)->routeCount(), 0);
		QCOMPARE(runtime().entryCount, 0);
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", -5.0));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulator(0)->routeCount(), 0);
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain",
				std::numeric_limits<double>::infinity()));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulator(0)->routeCount(), 0);

		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 1.0)).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", -1.0)).ok);
		QCOMPARE(layer().modulator(0)->routes[0].depth, 1.0f);
		QCOMPARE(layer().modulator(0)->routes[1].depth, -1.0f);
	}

	//! Cluster new-p16-21: binding a route must name its depth. Omitting it
	//! silently bound depth 0 (a route that drives nothing); an explicit 0 is
	//! still legal - the absence is the refusal.
	void targetSetRequiresDepth()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("No depth")}}).ok);
		QJsonObject args = targetArgs(QStringLiteral("modulator-0"), "Gain", 0.0);
		args.remove(QStringLiteral("depth"));
		const ControlResult refused = run(QStringLiteral("modulator.target_set"), args);
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("'depth'")),
			qPrintable(refused.errorMessage));
		QCOMPARE(layer().modulator(0)->routeCount(), 0);
		QCOMPARE(runtime().entryCount, 0);

		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.0)).ok);
		QCOMPARE(layer().modulator(0)->routes[0].depth, 0.0f);
	}

	//! The instrument sibling binds the same way: an omitted depth is refused,
	//! an explicit 0 binds.
	void instrumentTargetSetRequiresDepth()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("No instrument depth")}}).ok);
		const ControlResult track = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString target = track.result.value(QStringLiteral("track")).toString();
		const ControlResult refused = run(QStringLiteral("modulator.instrument_target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), target},
				{QStringLiteral("parameter"), QStringLiteral("Unavailable")}});
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("'depth'")),
			qPrintable(refused.errorMessage));
		QCOMPARE(layer().modulator(0)->routeCount(), 0);

		// The default instrument on a fresh track resolves no parameter name, so
		// the explicit-zero bind is refused for the parameter - without 'depth'
		// in the message, which proves the zero was accepted as present.
		const ControlResult zero = run(QStringLiteral("modulator.instrument_target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), target},
				{QStringLiteral("parameter"), QStringLiteral("Unavailable")},
				{QStringLiteral("depth"), 0.0}});
		QCOMPARE(zero.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(!zero.errorMessage.contains(QStringLiteral("'depth'")),
			qPrintable(zero.errorMessage));
	}

	//! Cluster new-p16-41: a non-finite rate or phase is refused by the command,
	//! so no NaN reaches the stored source the audio thread's LFO evaluates.
	void nonFiniteSourceIsRefused()
	{
		const double nan = std::numeric_limits<double>::quiet_NaN();
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Kept")}}).ok);
		const ModulatorSource before = layer().modulator(0)->source;
		QVERIFY(refusedNaN(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("NaN rate")}, {QStringLiteral("rate"), nan}}));
		QVERIFY(refusedNaN(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("rate"), nan}}));
		QVERIFY(refusedNaN(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("phase"), nan}}));
		QCOMPARE(layer().modulatorCount(), 1);
		QCOMPARE(layer().modulator(0)->source.rateHz, before.rateHz);
		QCOMPARE(layer().modulator(0)->source.phase, before.phase);
	}

	//! The rack depth siblings: a NaN depth is refused before a route is built or
	//! a bound route is edited, so the stored and published depth stay finite.
	void nonFiniteDepthIsRefused()
	{
		const double nan = std::numeric_limits<double>::quiet_NaN();
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Kept")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.25)).ok);
		QVERIFY(refusedNaN(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", nan)));
		QVERIFY(refusedNaN(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), nan}}));
		QCOMPARE(layer().modulator(0)->routeCount(), 1);
		QCOMPARE(runtime().entries[0].depth, 0.25f);
	}

	//! The instrument sibling, separated from the rack one: the refusal must be
	//! the DEPTH refusal, not the unrelated "parameter does not resolve" error
	//! the same call returns for an unavailable name. The second call is the
	//! control - the same unavailable parameter with a finite depth fails for
	//! the parameter instead, so only the first call's 'depth' message can come
	//! from the depth guard.
	void nonFiniteInstrumentDepthIsRefused()
	{
		const double nan = std::numeric_limits<double>::quiet_NaN();
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Kept")}}).ok);
		const ControlResult track = run(QStringLiteral("track.add"),
			{{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY2(track.ok, qPrintable(track.errorMessage));
		const QString target = track.result.value(QStringLiteral("track")).toString();
		const ControlResult refused = run(QStringLiteral("modulator.instrument_target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), target},
				{QStringLiteral("parameter"), QStringLiteral("Unavailable")},
				{QStringLiteral("depth"), nan}});
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("'depth'")),
			qPrintable(refused.errorMessage));
		const ControlResult unresolved = run(QStringLiteral("modulator.instrument_target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), target},
				{QStringLiteral("parameter"), QStringLiteral("Unavailable")},
				{QStringLiteral("depth"), 0.5}});
		QCOMPARE(unresolved.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(!unresolved.errorMessage.contains(QStringLiteral("'depth'")),
			qPrintable(unresolved.errorMessage));
		QCOMPARE(layer().modulator(0)->routeCount(), 0);
	}

	/*! Cluster new-p23-50: an address the live rack does not have - a negative
	 *  chain or effect, or an index past the chain / past the chain's own
	 *  effects - is REFUSED at bind time by the rack's index check
	 *  (RackMacros.cpp's effectOfTarget, reached through the target resolver),
	 *  so the layer never stores a route that could only fail later as
	 *  "unresolved". Only the values are impossible: the keys are the same
	 *  schema-checked integers a real address uses, so the refusals measure the
	 *  range check and not a malformed argument.
	 */
	void targetSetRefusesAddressOutsideTheRack()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Address")}}).ok);
		EffectChain* const driven = rackUnderTest().chain(kDrivenChain);
		QVERIFY(driven != nullptr);
		const int chains = rackUnderTest().chainCount();
		const int effects = static_cast<int>(driven->effects().size());
		QCOMPARE(chains, 2);   // the channel's own chain plus the fixture's parallel one
		QCOMPARE(effects, 1);  // the one RackParamEffect the fixture put in it

		const QJsonObject valid = targetArgs(QStringLiteral("modulator-0"), "Gain", 0.25);
		const struct { const char* key; int value; const char* why; } outside[] = {
			{"chain", -1, "chain -1 is not a chain index"},
			{"chain", chains, "has no chain"},
			{"effect", -1, "effect -1 is not an effect index"},
			{"effect", effects, "has no effect"},
		};
		for (const auto& bad : outside)
		{
			const ControlResult result = run(QStringLiteral("modulator.target_set"),
				addressWith(valid, bad.key, bad.value));
			const QString tried = QStringLiteral("%1 %2").arg(QString::fromLatin1(bad.key)).arg(bad.value);
			QVERIFY2(result.errorKind == ControlErrorKind::InvalidArgs,
				qPrintable(tried + ": " + result.errorMessage));
			QVERIFY2(result.errorMessage.contains(QString::fromLatin1(bad.why)),
				qPrintable(tried + ": " + result.errorMessage));
			// Nothing was stored: no route and no published runtime entry, so
			// the parameter is not driven by a route that cannot resolve.
			QCOMPARE(layer().modulator(0)->routeCount(), 0);
			QCOMPARE(runtime().entryCount, 0);
		}

		// The same arguments with an address the rack HAS are accepted, so the
		// four refusals above are about the index and not about the fixture.
		QVERIFY(run(QStringLiteral("modulator.target_set"), valid).ok);
		QCOMPARE(layer().modulator(0)->routeCount(), 1);
		QCOMPARE(layer().modulator(0)->routes[0].chain, kDrivenChain);
		QCOMPARE(layer().modulator(0)->routes[0].effect, 0);
		QCOMPARE(runtime().entryCount, 1);
	}

	//! Cluster 4802: replay the reported target_remove inverse against the same
	//! route, including its depth and per-sample setting.
	void targetRemoveInverseRecreatesCapturedRoute()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Inverse")}}).ok);
		QJsonObject bind = targetArgs(QStringLiteral("modulator-0"), "Gain", 0.35);
		bind.insert(QStringLiteral("per_sample"), true);
		QVERIFY(run(QStringLiteral("modulator.target_set"), bind).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", -0.2)).ok);
		QVERIFY(run(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}}).ok);
		const ControlRegistry::Transaction* transaction = ControlRegistry::instance()->lastTransaction();
		QVERIFY(transaction != nullptr);
		QCOMPARE(transaction->command, QStringLiteral("modulator.target_remove"));
		const QString inverseOp = transaction->inverse.value(QStringLiteral("op")).toString();
		const QJsonObject inverseArgs = transaction->inverse.value(QStringLiteral("args")).toObject();
		QCOMPARE(inverseOp, QStringLiteral("modulator.target_set"));
		const ControlResult replayed = run(inverseOp, inverseArgs);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		const ModulationRoute& restored = layer().modulator(0)->routes[0];
		const ModulationRoute& following = layer().modulator(0)->routes[1];
		QCOMPARE(restored.channel, underTestChannelId());
		QCOMPARE(restored.chain, kDrivenChain);
		QCOMPARE(restored.effect, 0);
		QCOMPARE(restored.parameter, QStringLiteral("Gain"));
		QCOMPARE(restored.depth, 0.35f);
		QCOMPARE(restored.perSample, true);
		QCOMPARE(following.parameter, QStringLiteral("Panning"));
		QCOMPARE(following.depth, -0.2f);
	}

	//! Cluster 4801: removing a modulator must report a replayable inverse.
	//! The old record named modulator.create with only a modulator id, which
	//! create refuses (no name/source) and which could not restore routes.
	//! Replaying the reported inverse must restore the captured modulator
	//! at its own index, source and routes included, in one undo step.
	void removeInverseIsReplayableUndoRestoringModulatorAndRoutes()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("First")},
				{QStringLiteral("rate"), 2.0}, {QStringLiteral("shape"), QStringLiteral("triangle")}}).ok);
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Second")}}).ok);
		QJsonObject bind = targetArgs(QStringLiteral("modulator-0"), "Gain", 0.35);
		bind.insert(QStringLiteral("per_sample"), true);
		QVERIFY(run(QStringLiteral("modulator.target_set"), bind).ok);
		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Panning", -0.2)).ok);
		QVERIFY(run(QStringLiteral("modulator.remove"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")}}).ok);
		QCOMPARE(layer().modulatorCount(), 1);
		QCOMPARE(layer().modulator(0)->name, QStringLiteral("Second"));

		const ControlRegistry::Transaction* transaction = ControlRegistry::instance()->lastTransaction();
		QVERIFY(transaction != nullptr);
		QCOMPARE(transaction->command, QStringLiteral("modulator.remove"));
		QVERIFY(transaction->reversible);
		const QString inverseOp = transaction->inverse.value(QStringLiteral("op")).toString();
		const QJsonObject inverseArgs = transaction->inverse.value(QStringLiteral("args")).toObject();
		QCOMPARE(inverseOp, QStringLiteral("control.undo"));
		QCOMPARE(inverseArgs, QJsonObject());

		const ControlResult replayed = run(inverseOp, inverseArgs);
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(replayed.result.value(QStringLiteral("undone_command")).toString(),
			QStringLiteral("modulator.remove"));
		QCOMPARE(layer().modulatorCount(), 2);
		QCOMPARE(layer().modulator(0)->name, QStringLiteral("First"));
		QCOMPARE(layer().modulator(1)->name, QStringLiteral("Second"));
		QCOMPARE(layer().modulator(0)->source.rateHz, 2.0f);
		QCOMPARE(layer().modulator(0)->source.shape, ModulationShape::Triangle);
		QCOMPARE(layer().modulator(0)->routeCount(), 2);
		QCOMPARE(runtime().entryCount, 2);
		const ModulationRoute& restored = layer().modulator(0)->routes[0];
		QCOMPARE(restored.parameter, QStringLiteral("Gain"));
		QCOMPARE(restored.depth, 0.35f);
		QCOMPARE(restored.perSample, true);
		const ModulationRoute& following = layer().modulator(0)->routes[1];
		QCOMPARE(following.parameter, QStringLiteral("Panning"));
		QCOMPARE(following.depth, -0.2f);
	}

	//! Every refusal is typed, changes nothing, and records no transaction -
	//! so it cannot shadow the undo of a real edit underneath it.
	void refusalsAreTypedAndChangeNothing()
	{
		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Kept")}}).ok);
		QCOMPARE(layer().modulatorCount(), 1);

		ControlResult result = run(QStringLiteral("modulator.create"), QJsonObject());
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("   ")}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulatorCount(), 1);
		result = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Bad")},
				{QStringLiteral("rate"), 500.0}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Bad")},
				{QStringLiteral("shape"), QStringLiteral("fractal")}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Bad")},
				{QStringLiteral("phase"), 2.0}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(layer().modulatorCount(), 1);

		// A malformed id and an absent one are different failures.
		result = run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("one")}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.rate_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-9")}});
		QCOMPARE(result.errorKind, ControlErrorKind::NotFound);
		QCOMPARE(layer().modulatorCount(), 1);

		// A target that does not resolve, an empty parameter name, a malformed
		// channel and a depth outside -1..1.
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "NoSuchParameter", 0.5));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "", 0.5));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.target_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("channel"), QStringLiteral("channel-1")},
				{QStringLiteral("effect"), 0}, {QStringLiteral("parameter"), QStringLiteral("Gain")},
				{QStringLiteral("depth"), 0.5}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "garbage", 0.5));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);

		QVERIFY(run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.5)).ok);
		// One parameter has one depth: the same address twice is refused.
		result = run(QStringLiteral("modulator.target_set"),
			targetArgs(QStringLiteral("modulator-0"), "Gain", 0.9));
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(result.errorMessage.contains(QStringLiteral("already")));
		QCOMPARE(layer().modulator(0)->routeCount(), 1);

		// A target index that is not there, and a depth out of range.
		result = run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 4}, {QStringLiteral("depth"), 0.5}});
		QCOMPARE(result.errorKind, ControlErrorKind::NotFound);
		result = run(QStringLiteral("modulator.depth_set"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 0}, {QStringLiteral("depth"), 3.0}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		result = run(QStringLiteral("modulator.target_remove"),
			{{QStringLiteral("modulator"), QStringLiteral("modulator-0")},
				{QStringLiteral("target"), 4}});
		QCOMPARE(result.errorKind, ControlErrorKind::NotFound);
		QCOMPARE(layer().modulator(0)->routeCount(), 1);

		// A refused call records NO transaction.
		QVERIFY(ControlRegistry::instance()->lastTransaction() != nullptr);
		const QString recorded = ControlRegistry::instance()->lastTransaction()->command;
		QCOMPARE(recorded, QStringLiteral("modulator.target_set"));
	}

	//! The contract table classifies every id of both groups, and the registry
	//! stamps the class the table states - not the one a handler claims.
	void contractRowsClassifyTheGroup()
	{
		const QStringList action = {
			QStringLiteral("modulator.create"), QStringLiteral("modulator.remove"),
			QStringLiteral("modulator.rate_set"), QStringLiteral("modulator.target_set"),
			QStringLiteral("modulator.depth_set"), QStringLiteral("modulator.per_sample_set"),
			QStringLiteral("modulator.target_remove")};
		for (const QString& id : action)
		{
			const control::ReversibilityEntry* row = contractRow(id);
			QVERIFY2(row != nullptr, qPrintable(id + " has no contract row"));
			QCOMPARE(control::reversibilityClassName(row->cls), QStringLiteral("true_inverse"));
			QVERIFY(row->reversible);
			QVERIFY(!row->reason.isEmpty());
			QVERIFY(row->mechanism.contains(QStringLiteral("action checkpoint")));
		}
		for (const QString& id : {QStringLiteral("note.expression_set"),
				QStringLiteral("note.expression_clear")})
		{
			const control::ReversibilityEntry* row = contractRow(id);
			QVERIFY2(row != nullptr, qPrintable(id + " has no contract row"));
			QCOMPARE(control::reversibilityClassName(row->cls), QStringLiteral("true_inverse"));
			QVERIFY(row->mechanism.contains(QStringLiteral("MidiClip checkpoint")));
		}
		for (const QString& id : {QStringLiteral("modulator.get_state"),
				QStringLiteral("note.expression_get")})
		{
			const control::ReversibilityEntry* row = contractRow(id);
			QVERIFY(row != nullptr);
			QCOMPARE(control::reversibilityClassName(row->cls), QStringLiteral("not_mutating"));
		}

		QVERIFY(run(QStringLiteral("modulator.create"),
			{{QStringLiteral("name"), QStringLiteral("Stamped")}}).ok);
		const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
		QVERIFY(tx != nullptr);
		QCOMPARE(tx->cls, QStringLiteral("true_inverse"));
		QCOMPARE(tx->reversible, true);
		// The recorded inverse names a real command a reader can re-issue.
		QCOMPARE(tx->inverse.value(QStringLiteral("op")).toString(),
			QStringLiteral("modulator.remove"));
		QCOMPARE(tx->before.value(QStringLiteral("modulator_count")).toInt(), 0);
	}

};

QTEST_GUILESS_MAIN(ControlModulatorCommandsTest)
#include "ControlModulatorCommandsTest.moc"
