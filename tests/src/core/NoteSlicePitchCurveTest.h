/*
 * NoteSlicePitchCurveTest.h - the pitch curve of a sliced note (cluster new-p15-21)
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

/*! Cluster new-p15-21: a pitch-curve point is a tick from ITS OWN note's start, so the two halves of a
 *  sliced note cannot carry one curve. The right half used to be a verbatim copy of the whole note's
 *  curve, so it replayed it from the original start - a note ramping 0 -> +6 semitones over 48 ticks,
 *  cut at 24, restarted at 0 instead of carrying on from +3.
 *
 *  Two paths reach the edit and both are asserted: the note.slice command (the note editor) and
 *  MidiClip::splitNotesAlongLine (the piano roll's knife). No clock, no sleep, no second thread: the
 *  fixture builds the clip, the curve is written through note.pitch_curve_set and every assertion reads
 *  it back through note.pitch_curve_get, on the ids the commands themselves returned.
 *
 *  Definitions split from NoteEditingCommandsTest.cpp, which is at 497 of the 500-code-line file-length
 *  ratchet (Gate 7): the slots are declared there, defined here, and the .cpp includes this header
 *  before QTEST_MAIN - the companion-file shape cluster new-p12-223 used for the same reason.
 */

#include <cmath>
#include <vector>

#include "AutomationClip.h"
#include "DetuningHelper.h"

namespace slicecurve
{

//! The value @a note's pitch curve reads at @a tick of its own start - what playback reads (the play
//! handle asks the same AutomationClip::valueAt).
inline float valueAt(const Note* note, int tick)
{
	return note->detuning()->automationClip()->valueAt(TimePos(tick));
}

//! @a note's pitch curve at every tick of [0, @a length) - the shape, not just its points.
inline std::vector<float> samples(const Note* note, int length)
{
	std::vector<float> out;
	out.reserve(static_cast<std::size_t>(length));
	for (int tick = 0; tick < length; ++tick) { out.push_back(valueAt(note, tick)); }
	return out;
}

/*! @a note's curve at its own tick 0..@a count-1 must match what the whole note read from @a from on.
 *  Every tick is compared, not just the points, so a ramp where the curve held - or a hold where it
 *  ramped - cannot pass: that is exactly what a slice used to do to the segment it cut through. */
inline void checkCurve(const char* what, const Note* note, int from, int count, const std::vector<float>& reference)
{
	for (int tick = 0; tick < count; ++tick)
	{
		const float expected = reference[static_cast<std::size_t>(from + tick)];
		const float actual = valueAt(note, tick);
		QVERIFY2(std::abs(actual - expected) < 1e-3f, qPrintable(QStringLiteral("%1 reads %2 at its tick %3, the "
			"whole note read %4 there").arg(QLatin1String(what)).arg(actual).arg(tick).arg(expected)));
	}
}

//! Give @a note the pitch curve @a points (tick from its start, semitones), through the command.
inline void setCurve(MidiClip* clip, Note* note, std::initializer_list<std::pair<int, double>> points)
{
	QJsonArray json;
	for (const auto& point : points)
	{
		json.append(QJsonObject{{QStringLiteral("tick"), point.first}, {QStringLiteral("semitones"), point.second}});
	}
	const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("note.pitch_curve_set"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("note"), control::noteIdOf(note)},
		{QStringLiteral("points"), json}});
	if (!result.ok) { qWarning("note.pitch_curve_set refused: %s", qPrintable(result.errorMessage)); }
}

//! @a note's pitch curve as "tick@value" (three decimals), as `note.pitch_curve_get` reports it.
inline QStringList curveOf(MidiClip* clip, const Note* note)
{
	const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("note.pitch_curve_get"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("note"), control::noteIdOf(note)}});
	if (!result.ok) { qWarning("note.pitch_curve_get refused: %s", qPrintable(result.errorMessage)); return {}; }
	QStringList out;
	for (const QJsonValue& value : result.result.value(QStringLiteral("points")).toArray())
	{
		const QJsonObject point = value.toObject();
		out << QStringLiteral("%1@%2").arg(point.value(QStringLiteral("tick")).toInt())
			.arg(point.value(QStringLiteral("semitones")).toDouble(), 0, 'f', 3);
	}
	return out;
}

//! The note of @a clip that starts at @a tick, or nullptr.
inline const Note* noteStartingAt(MidiClip* clip, int tick)
{
	for (const Note* note : clip->notes()) { if (note->pos().getTicks() == tick) { return note; } }
	return nullptr;
}

//! Give the point at @a tick of @a note's curve its own @a curve (and @a bend) to the next point.
inline void setNodeCurve(Note* note, int tick, AutomationNode::Curve curve, float bend = 0.f)
{
	note->detuning()->automationClip()->getTimeMap().find(tick).value().setCurve(curve, bend);
}

//! Slice the note of @a clip that starts at 0 at @a at (through note.slice), then check that both halves
//! read every tick as the whole note, @a length ticks long, did.
inline void sliceAndCompare(MidiClip* clip, int at, int length)
{
	const Note* whole = noteStartingAt(clip, 0);
	QVERIFY(whole != nullptr);
	const std::vector<float> before = samples(whole, length);
	const ControlResult result = ControlRegistry::instance()->invoke(QStringLiteral("note.slice"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("at"), at},
		{QStringLiteral("notes"), QJsonArray{control::noteIdOf(whole)}}});
	QVERIFY2(result.ok, qPrintable(result.errorMessage));
	const Note* right = noteStartingAt(clip, at);
	QVERIFY2(right != nullptr, qPrintable(QStringLiteral("no right half at %1").arg(at)));
	checkCurve("the left half", noteStartingAt(clip, 0), 0, at, before);
	checkCurve("the right half", right, at, length - at, before);
}

} // namespace slicecurve

void NoteEditingCommandsTest::sliceCutsThePitchCurveAtTheCut()
{
	freshClip({Note(TimePos(48), TimePos(0), 60)});
	Note* whole = m_clip->notes().front();
	slicecurve::setCurve(m_clip, whole, {{0, 0.0}, {48, 6.0}});
	QCOMPARE(slicecurve::curveOf(m_clip, whole),
		(QStringList{QStringLiteral("0@0.000"), QStringLiteral("48@6.000")}));
	const QString leftId = control::noteIdOf(whole);
	const QJsonObject sliced = ok(QStringLiteral("note.slice"), {{QStringLiteral("clip"), clip()},
		{QStringLiteral("at"), 24}, {QStringLiteral("notes"), QJsonArray{leftId}}});
	QCOMPARE(control::noteIdOf(noteAtStart(0, 60)), leftId);  // the left half keeps the note's id
	QCOMPARE(control::noteIdOf(noteAtStart(24, 60)),
		sliced.value(QStringLiteral("notes")).toArray().first().toString());
	// 0 -> +6 semitones over 48 ticks, cut at 24: each half plays the part inside it, so the cut value
	// (+3) ends the left curve and starts the right one.
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(0, 60)),
		(QStringList{QStringLiteral("0@0.000"), QStringLiteral("24@3.000")}));
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(24, 60)),
		(QStringList{QStringLiteral("0@3.000"), QStringLiteral("24@6.000")}));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // ONE step brings the whole note back
	QCOMPARE(m_clip->notes().size(), std::size_t{1});
	QCOMPARE(slicecurve::curveOf(m_clip, m_clip->notes().front()),
		(QStringList{QStringLiteral("0@0.000"), QStringLiteral("48@6.000")}));

	// A cut past the curve's last point: the whole note held +6 there, so the right half carries that
	// value alone and the left half keeps exactly the points it already had.
	freshClip({Note(TimePos(48), TimePos(0), 60)});
	whole = m_clip->notes().front();
	slicecurve::setCurve(m_clip, whole, {{0, 0.0}, {24, 6.0}});
	ok(QStringLiteral("note.slice"), {{QStringLiteral("clip"), clip()}, {QStringLiteral("at"), 36},
		{QStringLiteral("notes"), QJsonArray{control::noteIdOf(whole)}}});
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(0, 60)),
		(QStringList{QStringLiteral("0@0.000"), QStringLiteral("24@6.000")}));
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(36, 60)), (QStringList{QStringLiteral("0@6.000")}));
}

void NoteEditingCommandsTest::theKnifeCutSplitsThePitchCurveToo()
{
	// The piano roll's knife reaches the same edit through MidiClip::splitNotesAlongLine.
	freshClip({Note(TimePos(96), TimePos(0), 61)});
	slicecurve::setCurve(m_clip, m_clip->notes().front(), {{0, 0.0}, {96, 8.0}});
	// The line from key 60 at tick 0 to key 61 at tick 48 crosses key 61 at tick 24.
	m_clip->splitNotesAlongLine(m_clip->notes(), TimePos(0), 60, TimePos(48), 61, false);
	QCOMPARE(m_clip->notes().size(), std::size_t{2});
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(0, 61)),
		(QStringList{QStringLiteral("0@0.000"), QStringLiteral("24@2.000")}));
	QCOMPARE(slicecurve::curveOf(m_clip, noteAtStart(24, 61)),
		(QStringList{QStringLiteral("0@2.000"), QStringLiteral("72@8.000")}));
}

/*! A cut BEFORE the curve's first point: the whole note held the initial value (0) until its first point
 *  and then stepped to it, so the half that starts at the cut must hold it too. A point put at its tick 0
 *  with that value - the round-1 shape of this fix - ramps up to the first point instead. */
void NoteEditingCommandsTest::aCutBeforeTheCurveStartsHoldsTheInitialValue()
{
	freshClip({Note(TimePos(96), TimePos(0), 60)});
	Note* whole = m_clip->notes().front();
	slicecurve::setCurve(m_clip, whole, {{24, 6.0}, {72, 3.0}});
	// A curve loaded from a project can begin at any tick: drop the point addObject() seeds at tick 0, so
	// the curve's first point really is the one at 24.
	whole->detuning()->automationClip()->removeNode(TimePos(0));
	const std::vector<float> before = slicecurve::samples(whole, 96);
	QCOMPARE(before[0], before[23]);    // held, not ramping, right up to the first point
	QVERIFY(before[24] != before[23]);  // and stepped to it
	ok(QStringLiteral("note.slice"), {{QStringLiteral("clip"), clip()}, {QStringLiteral("at"), 12},
		{QStringLiteral("notes"), QJsonArray{control::noteIdOf(whole)}}});
	slicecurve::checkCurve("the left half", noteAtStart(0, 60), 0, 12, before);
	slicecurve::checkCurve("the right half", noteAtStart(12, 60), 12, 84, before);
}

/*! A Hold (Discrete) curve keeps its value until the next point. Both halves must stay Discrete: the cut
 *  puts a linear point at the cut and a fresh right curve defaults to Linear, so a slice used to turn a
 *  held 4 into a ramp towards 6. */
void NoteEditingCommandsTest::aHoldCurveKeepsHoldingOnBothSidesOfTheCut()
{
	freshClip({Note(TimePos(96), TimePos(0), 60)});
	Note* whole = m_clip->notes().front();
	slicecurve::setCurve(m_clip, whole, {{0, 4.0}, {48, 6.0}});
	whole->detuning()->automationClip()->setProgressionType(AutomationClip::ProgressionType::Discrete);
	const std::vector<float> before = slicecurve::samples(whole, 96);
	QCOMPARE(before[0], 4.f);
	QCOMPARE(before[47], 4.f);
	QCOMPARE(before[48], 6.f);
	ok(QStringLiteral("note.slice"), {{QStringLiteral("clip"), clip()}, {QStringLiteral("at"), 24},
		{QStringLiteral("notes"), QJsonArray{control::noteIdOf(whole)}}});
	slicecurve::checkCurve("the left half", noteAtStart(0, 60), 0, 24, before);
	slicecurve::checkCurve("the right half", noteAtStart(24, 60), 24, 72, before);
}

/*! A cubic Hermite curve is a spline, so cutting through a segment has to re-anchor that segment's shape:
 *  the value AND the rate at the cut, on both halves, keeping the cubic progression. A fresh Linear right
 *  curve, and a cut point with no tangent, both bend the notes audibly away from what the whole note read. */
void NoteEditingCommandsTest::aCubicCurveKeepsItsShapeOnBothSidesOfTheCut()
{
	freshClip({Note(TimePos(96), TimePos(0), 60)});
	Note* whole = m_clip->notes().front();
	slicecurve::setCurve(m_clip, whole, {{0, 0.0}, {24, 6.0}, {48, 0.0}, {72, 4.0}});
	whole->detuning()->automationClip()->setProgressionType(AutomationClip::ProgressionType::CubicHermite);
	const std::vector<float> before = slicecurve::samples(whole, 96);
	QVERIFY2(before[12] > before[6], "the fixture is not a curve");  // a spline, not a straight line
	ok(QStringLiteral("note.slice"), {{QStringLiteral("clip"), clip()}, {QStringLiteral("at"), 12},
		{QStringLiteral("notes"), QJsonArray{control::noteIdOf(whole)}}});
	slicecurve::checkCurve("the left half", noteAtStart(0, 60), 0, 12, before);
	slicecurve::checkCurve("the right half", noteAtStart(12, 60), 12, 84, before);
}

/*! A Bend segment is shaped over ITS OWN span (shaped(t), t = 0..1 between its two points), so moving a
 *  cut's end points re-shapes it: the half that keeps a Bend point over a shorter span bends differently.
 *  Both signs of bend, every kind of cut: inside either segment, one tick from its ends, ON a point, and
 *  past the last point (where the curve holds). */
void NoteEditingCommandsTest::aBendCurveKeepsItsShapeOnBothSidesOfTheCut()
{
	for (const int at : {1, 10, 25, 40, 60, 79, 90})
	{
		freshClip({Note(TimePos(96), TimePos(0), 60)});
		Note* whole = m_clip->notes().front();
		slicecurve::setCurve(m_clip, whole, {{0, 0.0}, {40, 6.0}, {80, 2.0}});
		slicecurve::setNodeCurve(whole, 0, AutomationNode::Curve::Bend, 0.6f);
		slicecurve::setNodeCurve(whole, 40, AutomationNode::Curve::Bend, -0.6f);
		QVERIFY2(slicecurve::valueAt(whole, 20) < 3.f, "the fixture is not a positive bend");
		QVERIFY2(slicecurve::valueAt(whole, 60) < 3.5f, "the fixture is not a negative bend");  // 6 -> 2: linear reads 4
		slicecurve::sliceAndCompare(m_clip, at, 96);
	}
}

/*! A cubic curve with tension 0 has no tangents in the spline (valueAt(): m1 = tangent * span * tension),
 *  so a smoothstep through the points cannot be re-anchored with a slope at the cut: it must be baked. */
void NoteEditingCommandsTest::aCubicCurveWithoutTensionKeepsItsShapeOnBothSidesOfTheCut()
{
	for (const int at : {1, 12, 23, 24, 36, 48, 60, 80})
	{
		freshClip({Note(TimePos(96), TimePos(0), 60)});
		Note* whole = m_clip->notes().front();
		slicecurve::setCurve(m_clip, whole, {{0, 0.0}, {24, 6.0}, {48, 0.0}, {72, 4.0}});
		AutomationClip* curve = whole->detuning()->automationClip();
		curve->setProgressionType(AutomationClip::ProgressionType::CubicHermite);
		curve->setTension(QStringLiteral("0"));
		QVERIFY2(std::abs(slicecurve::valueAt(whole, 6) - 1.5f) > 0.1f, "the fixture is a straight line");
		slicecurve::sliceAndCompare(m_clip, at, 96);
	}
}

/*! One cubic clip whose points choose their own curve - Hold, the clip's cubic, Linear, then a Bend - cut in
 *  every one of them, so each segment is carried (or baked) by its own rule and the segments around the cut
 *  stay untouched. */
void NoteEditingCommandsTest::aMixedPerPointCurveKeepsItsShapeOnBothSidesOfTheCut()
{
	for (const int at : {10, 20, 30, 40, 50, 60, 70, 95})
	{
		freshClip({Note(TimePos(96), TimePos(0), 60)});
		Note* whole = m_clip->notes().front();
		slicecurve::setCurve(m_clip, whole, {{0, 1.0}, {20, 6.0}, {40, 2.0}, {60, 5.0}, {80, 1.0}});
		whole->detuning()->automationClip()->setProgressionType(AutomationClip::ProgressionType::CubicHermite);
		slicecurve::setNodeCurve(whole, 0, AutomationNode::Curve::Hold);
		slicecurve::setNodeCurve(whole, 40, AutomationNode::Curve::Linear);
		slicecurve::setNodeCurve(whole, 60, AutomationNode::Curve::Bend, -0.4f);
		slicecurve::sliceAndCompare(m_clip, at, 96);
	}
}
