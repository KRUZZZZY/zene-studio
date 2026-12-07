/*
 * AutomationShapeCurveTest.cpp - ED-184: the curve a drawn shape writes on its own segments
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

/*! ED-184's own curve, split out of AutomationLanesTest.cpp (Gate 7 keeps that file at the 500
 *  code-line ratchet). A draw replaces the points in a range with samples of a shape, and a point's
 *  curve is the segment that starts at it: the segments a draw writes take the SHAPE's curve, not
 *  the clip's progression - which a new clip sets to Discrete, where a drawn sine, triangle or saw
 *  played as held steps. The points outside the range keep the clip's curve, a square and a random
 *  draw stay stepped, the curve survives a save, thinning still thins through the linear run a draw
 *  writes, and the point where that run changes to another curve keeps the segment after the shape
 *  discrete. Everything here drives AutomationClip::drawShape and thin() directly; the command
 *  surface over the same functions is AutomationLanesTest's. */

#include <QtTest>

#include <cmath>

#include <QDomDocument>

#include "AutomationClip.h"
#include "AutomationNode.h"
#include "AutomationTrack.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! A fresh automation clip of @a model on @a track at tick 0, four bars long: the clip a draw starts from.
AutomationClip* freshClip(AutomationTrack& track, AutomatableModel* model)
{
	auto* clip = dynamic_cast<AutomationClip*>(track.createClip(TimePos(0)));
	clip->addObject(model);
	clip->changeLength(TimePos(4 * 192));
	return clip;
}

//! The curve's value @a tick into @a clip, as playback and both views read it (valueAt()).
float levelAt(AutomationClip* clip, int tick) { return clip->valueAt(TimePos(tick)); }

//! Whether @a clip's node at @a tick carries @a curve.
bool carries(AutomationClip* clip, int tick, AutomationNode::Curve curve)
{
	return int(clip->getTimeMap().value(tick).curve()) == int(curve);
}

} // namespace

class AutomationShapeCurveTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	/*! ED-184 on the clip a person actually draws into: a new clip's progression is Discrete, and
	 *  a draw used to leave the generated segments with no curve of their own, so the sine it wrote
	 *  played as held steps between its samples. The draw must give its own segments an
	 *  interpolating curve, and it must NOT rewrite the clip's progression, which governs the
	 *  segments outside the range too.
	 *
	 *  Checked as sound: the sine's samples are 50, 100, 50 and 0 at ticks 0, 48, 96 and 144, so a
	 *  segment that interpolates reads the chord's value between them - 75 at tick 24 - where a
	 *  held one reads the first sample (50). */
	void aDrawnShapeInterpolatesBetweenItsSamples()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* clip = freshClip(track, &model);

		QCOMPARE(clip->progressionType(), AutomationClip::ProgressionType::Discrete);  // the default this bug is about
		clip->drawShape(0, 192, AutomationClip::Shape::Sine, 1, 0.f, 100.f, 48);
		QCOMPARE(static_cast<int>(clip->getTimeMap().size()), 5);
		QCOMPARE(clip->getTimeMap().value(0).getOutValue(), 50.f);
		QCOMPARE(clip->getTimeMap().value(48).getOutValue(), 100.f);

		QCOMPARE(clip->progressionType(), AutomationClip::ProgressionType::Discrete);  // the clip's own setting is untouched
		QVERIFY2(std::abs(levelAt(clip, 24) - 75.f) < 1e-4f, "the drawn sine held its first sample instead of ramping");
		QVERIFY2(std::abs(levelAt(clip, 36) - 87.5f) < 1e-4f, "the drawn sine held its first sample instead of ramping");
		QVERIFY2(std::abs(levelAt(clip, 120) - 25.f) < 1e-4f, "the drawn sine held its second sample instead of ramping");
		QVERIFY2(std::abs(levelAt(clip, 168) - 25.f) < 1e-4f, "the drawn sine held its trough instead of ramping");
	}

	/*! ED-184's other half: the curve belongs to the segments the draw WROTE. A point before the
	 *  range, a point after it, and the draw's own last point (whose segment leaves the range) keep
	 *  the clip's curve, so drawing over part of a stepped clip does not turn its other segments
	 *  into ramps. */
	void aDrawnShapeLeavesTheSegmentsOutsideItsRangeAlone()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* clip = freshClip(track, &model);

		clip->putValue(TimePos(0), 80.f, false, true);    // before the range
		clip->putValue(TimePos(384), 20.f, false, true);  // after it
		clip->drawShape(96, 288, AutomationClip::Shape::Triangle, 1, 0.f, 100.f, 48);

		QVERIFY(carries(clip, 0, AutomationNode::Curve::Clip));
		QVERIFY(carries(clip, 384, AutomationNode::Curve::Clip));
		QVERIFY(carries(clip, 288, AutomationNode::Curve::Clip));  // the last sample's own segment leaves the range
		QCOMPARE(levelAt(clip, 48), 80.f);  // still the step it was, not a ramp into the shape
		QCOMPARE(levelAt(clip, 336), 0.f);  // and the shape's end still holds out of the range
		QVERIFY2(std::abs(levelAt(clip, 120) - 25.f) < 1e-4f, "the drawn triangle held its first sample instead of ramping");
		QVERIFY2(std::abs(levelAt(clip, 216) - 75.f) < 1e-4f, "the drawn triangle held its peak instead of ramping down");
	}

	/*! ED-184's siblings: a square and a random draw ARE steps, so on a clip whose progression
	 *  interpolates their samples must hold rather than ramp - the shape's own contour, not the
	 *  clip's, decides what the drawn segments do. */
	void aDrawnSquareAndRandomStayStepped()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* square = freshClip(track, &model);
		square->setProgressionType(AutomationClip::ProgressionType::Linear);
		square->drawShape(0, 192, AutomationClip::Shape::Square, 1, 0.f, 100.f, 48);
		QCOMPARE(square->getTimeMap().value(48).getOutValue(), 100.f);
		QCOMPARE(square->getTimeMap().value(96).getOutValue(), 0.f);
		QCOMPARE(levelAt(square, 72), 100.f);  // the jump is AT 96, not a ramp across 48..96
		QCOMPARE(levelAt(square, 168), 0.f);   // and back up AT 192

		AutomationClip* random = freshClip(track, &model);
		random->setProgressionType(AutomationClip::ProgressionType::Linear);
		random->drawShape(0, 192, AutomationClip::Shape::Random, 1, 0.f, 100.f, 48, 7);
		QVERIFY(random->getTimeMap().value(0).getOutValue() != random->getTimeMap().value(48).getOutValue());
		QCOMPARE(levelAt(random, 24), random->getTimeMap().value(0).getOutValue());
		QCOMPARE(levelAt(random, 72), random->getTimeMap().value(48).getOutValue());
	}

	/*! ED-184/185: the curve a draw writes is the point's own, so it must survive a save and a load
	 *  - and a second draw over the same range must replace it, not leave the first one. */
	void aDrawnShapeKeepsItsCurveThroughSaveAndRedraw()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* clip = freshClip(track, &model);

		clip->drawShape(0, 192, AutomationClip::Shape::Saw, 1, 0.f, 100.f, 48);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement saved = clip->saveState(doc, root);
		AutomationClip* loaded = freshClip(track, &model);
		loaded->restoreState(saved);
		QVERIFY2(std::abs(levelAt(loaded, 72) - 37.5f) < 1e-4f, "the loaded saw held its sample instead of ramping");

		// A square drawn over the same range replaces the saw's linear segments with holds.
		clip->drawShape(0, 192, AutomationClip::Shape::Square, 1, 0.f, 100.f, 48);
		QVERIFY(carries(clip, 48, AutomationNode::Curve::Hold));
		QCOMPARE(levelAt(clip, 72), 100.f);
	}

	/*! ED-187 beside ED-184: a drawn run of linear segments is a curve thinning exists for, so
	 *  thin() must still drop its collinear samples - and the segments that remain must still be
	 *  the straight lines the draw wrote. */
	void thinningStillThinsADrawnShape()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* clip = freshClip(track, &model);

		clip->drawShape(0, 192, AutomationClip::Shape::Triangle, 1, 0.f, 100.f, 48);
		QCOMPARE(clip->thin(0.01f), 2);  // the two mid-slope samples are on the chord through their neighbours
		QCOMPARE(static_cast<int>(clip->getTimeMap().size()), 3);
		QVERIFY(clip->getTimeMap().contains(96));  // the peak stays
		QVERIFY2(std::abs(levelAt(clip, 48) - 50.f) < 1e-4f, "the thinned triangle holds instead of ramping");
	}

	/*! ED-187 beside ED-184, round 2: the point where a drawn linear run changes to another curve
	 *  STARTS the next segment, so thinning must keep it. A sine's last sample (tick 192 here) sits
	 *  exactly on the straight line from the sample before it (144, value 0) to the point after the
	 *  shape (240, value 100), so without that boundary the simplifier removes it and the discrete
	 *  segment after the shape - a hold at 50 - becomes part of the ramp: 75 at tick 216 instead of
	 *  50. The value of the following segment is the assertion that matters. */
	void thinningPreservesTheSegmentAfterADrawnShape()
	{
		FloatModel model{50.f, 0.f, 100.f, 1.f};
		AutomationTrack track(Engine::getSong());
		AutomationClip* clip = freshClip(track, &model);
		clip->putValue(TimePos(240), 100.f, false, true);
		clip->drawShape(0, 192, AutomationClip::Shape::Sine, 1, 0.f, 100.f, 48);
		QCOMPARE(levelAt(clip, 216), 50.f);  // the shape's last sample holds, out of the drawn range

		clip->thin(0.01f);
		QCOMPARE(levelAt(clip, 216), 50.f);  // the segment after the shape still holds at its last sample
		QCOMPARE(levelAt(clip, 232), 50.f);  // all the way to the point that follows it
		QVERIFY2(clip->getTimeMap().contains(192), "thinning removed the point where the drawn run changes curve");
		QVERIFY(carries(clip, 192, AutomationNode::Curve::Clip));  // still the clip's progression, not the run's ramp
	}
};

QTEST_MAIN(AutomationShapeCurveTest)

#include "AutomationShapeCurveTest.moc"
