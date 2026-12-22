/*
 * ModulationLayerValueTest.cpp - the #602 modulation layer's PURE half: the LFO arithmetic, the source
 * validation and the layer's own bounds. No Engine, no Mixer, no registry -
 * values only, so a change to the arithmetic fails here and nowhere else.
 *
 * Splitting of the #602 modulation layer's tests for the file-length ratchet:
 * the helpers these files share are in tests/src/core/ModulationTestSupport.h
 * and the shared fixture in tests/src/core/RackTestSupport.h.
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
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include "ControlModulationSupport.h"
#include "ModulationTestSupport.h"

using namespace modtest;

namespace
{

//! A Steps source whose stepCount names more values than the fixed array holds
//! (cluster new-p16-42). steps[1] = -0.5 is the value a correctly bounded
//! outputAt(17.5) must return: cycle 17 mod the clamped count 16 is step 1.
ModulatorSource oversizedStepsSource()
{
	ModulatorSource source;
	source.shape = ModulationShape::Steps;
	source.rateHz = 1.0f;
	source.phase = 0.0f;
	for (int i = 0; i < ModulatorSource::MaxSteps; ++i) { source.steps[static_cast<std::size_t>(i)] = 0.0f; }
	source.steps[0] = 1.0f;
	source.steps[1] = -0.5f;
	source.stepCount = ModulatorSource::MaxSteps + 5;
	return source;
}

//! The saved <modulator> steps attribute of a one-modulator layer holding @a source.
QString savedStepsAttribute(const ModulatorSource& source)
{
	ModulationLayer layer;
	layer.addModulator(QStringLiteral("seq"), source);
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	doc.appendChild(root);
	layer.saveSettings(doc, root);
	return root.firstChildElement(QStringLiteral("modulation-layer"))
		.firstChildElement(QStringLiteral("modulator"))
		.attribute(QStringLiteral("steps"));
}

} // namespace

// This file deliberately starts no Engine: every assertion here is over a
// VALUE (the LFO's output for a source, a source's validity, the layer's own
// bounds), which is what makes a change to the arithmetic fail here and
// nowhere else. The engine half is ModulationLayerTest.cpp.


class ModulationLayerValueTest : public QObject
{
	Q_OBJECT
private slots:

	//! The four shapes, their phase offsets, and what unipolar does to them.
	//! Stated as exact values because the whole layer is arithmetic: a route's
	//! depth has to mean the same thing on every shape.
	void lfoShapesAndPolarity()
	{
		// Sine: 0 at phase 0, +1 at a quarter cycle, -1 at three quarters.
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.0f, false), 0.0)), 0.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.0f, false), 0.25)), 1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.0f, false), 0.75)), -1.0);
		// A rate of 2 Hz reaches the same phase in half the time.
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(2.0f, 0.0f, false), 0.125)), 1.0);
		// A phase offset is where in the cycle the modulator starts.
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.25f, false), 0.0)), 1.0);

		// Triangle starts at 0 and rises: +1 at a quarter cycle, back to 0 at
		// half, -1 at three quarters. It is linear where sine is not.
		ModulatorSource triangle = sineAt(1.0f, 0.0f, false);
		triangle.shape = ModulationShape::Triangle;
		QCOMPARE(rounded(ModulationLayer::outputAt(triangle, 0.0)), 0.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(triangle, 0.125)), 0.5);
		QCOMPARE(rounded(ModulationLayer::outputAt(triangle, 0.25)), 1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(triangle, 0.5)), 0.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(triangle, 0.75)), -1.0);

		// Saw starts at -1 and rises to +1; square starts at +1 and drops.
		ModulatorSource saw = sineAt(1.0f, 0.0f, false);
		saw.shape = ModulationShape::Saw;
		QCOMPARE(rounded(ModulationLayer::outputAt(saw, 0.0)), -1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(saw, 0.5)), 0.0);
		ModulatorSource square = sineAt(1.0f, 0.0f, false);
		square.shape = ModulationShape::Square;
		QCOMPARE(rounded(ModulationLayer::outputAt(square, 0.0)), 1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(square, 0.6)), -1.0);

		// Unipolar maps -1..1 onto 0..1, which is what makes a modulator an
		// offset-only source when that is what a caller wants.
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.0f, true), 0.75)), 0.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(sineAt(1.0f, 0.0f, true), 0.25)), 1.0);
		evidence("lfo-shapes", QStringLiteral("4 shapes, phase offsets, unipolar"));
	}

	//! A source outside the layer's own bounds is refused rather than clamped:
	//! a rate of 0 or a phase of 3 would run something nobody authored.
	void sourcesAreValidated()
	{
		ModulationLayer layer;
		QString why;
		QVERIFY(layer.validSource(sineAt(1.0f, 0.0f, false), &why));
		QVERIFY(!layer.validSource(sineAt(0.0f, 0.0f, false), &why));
		QVERIFY(why.contains(QStringLiteral("rate")));
		QVERIFY(!layer.validSource(sineAt(1000.0f, 0.0f, false), &why));
		QVERIFY(!layer.validSource(sineAt(1.0f, 1.0f, false), &why));
		QVERIFY(why.contains(QStringLiteral("phase")));
		QVERIFY(layer.validSource(sineAt(ModulationLayer::MaxRateHz, 0.99f, true), &why));
	}

	//! The layer is bounded, so a project file can never make it unbounded.
	void modulatorsAndRoutesAreBounded()
	{
		ModulationLayer layer;
		for (int i = 0; i < ModulationLayer::MaxModulators; ++i)
		{
			QCOMPARE(layer.addModulator(QStringLiteral("m%1").arg(i), sineAt(1.0f, 0.0f, false)), i);
		}
		QCOMPARE(layer.addModulator(QStringLiteral("one-too-many"), sineAt(1.0f, 0.0f, false)), -1);
		for (int i = 0; i < ModulationLayer::MaxRoutesPerModulator; ++i)
		{
			QCOMPARE(layer.addRoute(0, routeOf("Gain", 0.5f)), i);
		}
		QCOMPARE(layer.addRoute(0, routeOf("Gain", 0.5f)), -1);
		// Removal is by index, and the index a caller gets is the list position.
		QVERIFY(layer.removeRoute(0, 0));
		QCOMPARE(layer.modulator(0)->routeCount(), ModulationLayer::MaxRoutesPerModulator - 1);
		QVERIFY(layer.removeModulator(0));
		QCOMPARE(layer.modulatorCount(), ModulationLayer::MaxModulators - 1);
		// The same address twice is what findRoute is for; the LAYER does not
		// enforce it (the command does, with a typed refusal).
		QVERIFY(layer.findRoute(routeOf("Gain", 0.1f)) == nullptr);
		QVERIFY(layer.findRoute(routeOf("Panning", 0.1f)) == nullptr);
	}

	//! Cluster new-p14-199: an INSERTED modulator is bounded like every other
	//! one. insertModulator() checked the layer's modulator count but neither the
	//! incoming modulator's own route count nor its source, so a modulator with
	//! nine routes could be inserted and saved - and the reload, which appends at
	//! most eight routes per modulator, silently dropped the ninth.
	void anInsertedModulatorIsBoundedLikeEveryOtherOne()
	{
		ModulationLayer layer;
		QCOMPARE(layer.addModulator(QStringLiteral("Host"), sineAt(1.0f, 0.0f, false)), 0);
		Modulator captured = *layer.modulator(0);
		for (int i = 0; i < ModulationLayer::MaxRoutesPerModulator; ++i)
		{
			captured.routes.push_back(routeOf("Gain", 0.5f));
		}
		QCOMPARE(captured.routeCount(), ModulationLayer::MaxRoutesPerModulator);

		// One route over the bound: the insertion is refused and the layer is
		// left exactly as it was.
		Modulator tooMany = captured;
		tooMany.routes.push_back(routeOf("Panning", 0.5f));
		QVERIFY(!layer.insertModulator(1, tooMany));
		QCOMPARE(layer.modulatorCount(), 1);

		// A source the layer would refuse is refused here too: an inserted
		// modulator has to be one the layer could have authored itself.
		Modulator invalid = captured;
		invalid.source.rateHz = 0.0f;  // below MinRateHz
		QVERIFY(!layer.insertModulator(1, invalid));
		QCOMPARE(layer.modulatorCount(), 1);

		// AT the bound the insertion goes through, with every route, and the
		// round trip keeps them all: the check is the bound, not a smaller one.
		QVERIFY(layer.insertModulator(1, captured));
		QCOMPARE(layer.modulatorCount(), 2);
		QCOMPARE(layer.modulator(1)->routeCount(), ModulationLayer::MaxRoutesPerModulator);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		doc.appendChild(root);
		QVERIFY(layer.saveSettings(doc, root));
		ModulationLayer reloaded;
		QVERIFY(reloaded.loadSettings(root.firstChildElement(QStringLiteral("modulation-layer"))));
		QCOMPARE(reloaded.modulatorCount(), 2);
		QCOMPARE(reloaded.modulator(1)->routeCount(), ModulationLayer::MaxRoutesPerModulator);
	}

	//! 0.5.0 MX-117: random holds a value a cycle and repeats it (no audio-thread state), smooth random
	//! glides from one to the next, steps play their values a cycle each, the envelope rises over its
	//! attack and decays; the step values and the attack are saved only for the shapes that read them.
	void randomStepsAndEnvelope()
	{
		ModulatorSource random = sineAt(1.0f, 0.0f, false);
		random.shape = ModulationShape::Random;
		QCOMPARE(ModulationLayer::outputAt(random, 0.1), ModulationLayer::outputAt(random, 0.9));
		QVERIFY(ModulationLayer::outputAt(random, 0.5) != ModulationLayer::outputAt(random, 1.5));
		QCOMPARE(ModulationLayer::outputAt(random, 2.25), ModulationLayer::outputAt(random, 2.25));
		ModulatorSource smooth = random;
		smooth.shape = ModulationShape::SmoothRandom;
		QCOMPARE(rounded(ModulationLayer::outputAt(smooth, 1.0)), rounded(ModulationLayer::outputAt(random, 1.0)));
		ModulatorSource steps = random;
		steps.shape = ModulationShape::Steps;
		steps.stepCount = 3;
		steps.steps = {1.f, -0.5f, 0.25f};
		QCOMPARE(rounded(ModulationLayer::outputAt(steps, 0.5)), 1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(steps, 1.5)), -0.5);
		QCOMPARE(rounded(ModulationLayer::outputAt(steps, 3.5)), 1.0);  // wraps
		ModulatorSource envelope = random;
		envelope.shape = ModulationShape::Envelope;
		envelope.attack = 0.5f;
		QCOMPARE(rounded(ModulationLayer::outputAt(envelope, 0.0)), -1.0);
		QCOMPARE(rounded(ModulationLayer::outputAt(envelope, 0.5)), 1.0);
		QVERIFY(ModulationLayer::outputAt(envelope, 0.9) < 0.0);
		ModulatorSource parsed;
		QVERIFY(modulationShapeFromName(QStringLiteral("smooth_random"), &parsed.shape));
		QCOMPARE(parsed.shape, ModulationShape::SmoothRandom);
		QCOMPARE(modulationShapeNames().size(), 9);  // + formula (W3 L10, MX-118)
		ModulationLayer layer;
		QCOMPARE(layer.addModulator(QStringLiteral("seq"), steps), 0);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		QVERIFY(layer.saveSettings(doc, root));
		ModulationLayer back;
		back.loadSettings(root.firstChildElement());
		QCOMPARE(back.modulator(0)->source.stepCount, 3);
		QCOMPARE(back.modulator(0)->source.steps[1], -0.5f);
	}

	//! Cluster new-p16-42: a stepCount past the fixed steps array must not be
	//! indexed - in the validation gate, in either serializer (the JSON state
	//! reply and the project file), or in the audio-thread outputAt, whose
	//! modulo would land past the array just the same. The XML loader already
	//! clamped its derived count (readSource); that guard is pinned here too.
	void anOversizedStepCountCannotIndexPastTheStepsArray()
	{
		const ModulatorSource oversized = oversizedStepsSource();
		ModulationLayer layer;
		QString why;
		QVERIFY(!layer.validSource(oversized, &why));
		QVERIFY(why.contains(QStringLiteral("step")));
		ModulatorSource negative = oversized;
		negative.stepCount = -3;
		QVERIFY(!layer.validSource(negative, &why));

		const QJsonArray jsonSteps = modulationSourceJson(oversized).value(QStringLiteral("steps")).toArray();
		QCOMPARE(jsonSteps.size(), ModulatorSource::MaxSteps);
		QCOMPARE(jsonSteps.at(0).toDouble(), 1.0);
		QCOMPARE(jsonSteps.at(1).toDouble(), -0.5);

		const QStringList saved = savedStepsAttribute(oversized).split(QLatin1Char(','), Qt::SkipEmptyParts);
		QCOMPARE(saved.size(), ModulatorSource::MaxSteps);

		// Cycle 17: unbounded it is steps[17] (past the array); bounded to the
		// array's own 16 it wraps to steps[1].
		QCOMPARE(rounded(ModulationLayer::outputAt(oversized, 17.5)), -0.5);

		// A malformed project spelling out 20 step values loads clamped to the
		// array, exactly as before this fix.
		QDomDocument doc;
		QVERIFY(doc.setContent(QStringLiteral(
			"<modulation-layer><modulator name=\"x\" shape=\"steps\" rate=\"1\" phase=\"0\" "
			"unipolar=\"0\" active=\"1\" steps=\"0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1,"
			"0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1,0.1\"/></modulation-layer>")));
		ModulationLayer loaded;
		QVERIFY(loaded.loadSettings(doc.documentElement()));
		QCOMPARE(loaded.modulator(0)->source.stepCount, ModulatorSource::MaxSteps);

		// The normal path is untouched: in-range counts validate, serialize
		// and play exactly as their values say.
		ModulatorSource normal = oversized;
		normal.stepCount = 3;
		QVERIFY(layer.validSource(normal, &why));
		QCOMPARE(modulationSourceJson(normal).value(QStringLiteral("steps")).toArray().size(), 3);
		QCOMPARE(rounded(ModulationLayer::outputAt(normal, 3.5)), 1.0);
		evidence("oversized-step-count", QStringLiteral("validation, JSON, save and outputAt all bound to MaxSteps"));
	}

};

QTEST_GUILESS_MAIN(ModulationLayerValueTest)
#include "ModulationLayerValueTest.moc"
