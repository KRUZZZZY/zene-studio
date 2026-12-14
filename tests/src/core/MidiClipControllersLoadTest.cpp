/*
 * MidiClipControllersLoadTest.cpp - 0.5.0 L07 (ED-130): a MIDI clip's controller lanes in the file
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
 * License along with this program. If not, see <http://www.gnu.org/licenses>.
 */

/*! What a lane's <p> elements carry into playback: a tick or a value that is not one is dropped
 *  (it used to convert to 0, landing the point at tick zero with value zero), the value stays
 *  inside the lane's range, and a well formed lane still round-trips through save/load.
 *
 *  cluster new-p17-94: the lanes are also CLIP content, so the clip edits that repeat its notes
 *  have to repeat them. MidiClip::cloneSteps() doubles a beat clip's step count and copies the step
 *  notes into the new second half; a lane that was not copied left that half holding the curve's
 *  last value instead of replaying it. Repeating a lane is a value contract, not a storage one:
 *  valueAt must answer exactly what it answered before for every tick of the first half, the second
 *  half must answer those same values one half further along, a point the lane already carries in
 *  the second half must survive, and no copied tick may be narrowed into int overflow. The cases
 *  below drive cloneSteps() on a real clip and check the played values, not only the points. */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QStringList>

#include <limits>

#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "MidiClipControllers.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

//! A <clip> element carrying \a points as one cc:7 lane: each pair the raw "t" and "v"
//! attribute text, so a malformed one reaches the loader as it would from a damaged file.
QDomElement clipWith(const QVector<QPair<QString, QString>>& points)
{
	QDomDocument doc;
	QDomElement clip = doc.createElement(QStringLiteral("clip"));
	QDomElement root = doc.createElement(QStringLiteral("controllers"));
	root.setAttribute(QStringLiteral("metadata"), 1);
	QDomElement lane = doc.createElement(QStringLiteral("lane"));
	lane.setAttribute(QStringLiteral("id"), QStringLiteral("cc:7"));
	for (const auto& point : points)
	{
		QDomElement p = doc.createElement(QStringLiteral("p"));
		p.setAttribute(QStringLiteral("t"), point.first);
		p.setAttribute(QStringLiteral("v"), point.second);
		lane.appendChild(p);
	}
	root.appendChild(lane);
	clip.appendChild(root);
	return clip;
}

//! One <p> element's attributes, as the loader will read them.
QPair<QString, QString> point(const QString& tick, const QString& value)
{
	return {tick, value};
}

//! A clip on its own instrument track in the song; both are owned by the song's track container, so
//! the engine's teardown frees them (the ClipSerialisationTest fixture idiom).
MidiClip* clipOnANewTrack()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	return track == nullptr ? nullptr : dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
}

//! One lane's points, copied; empty when the clip carries no such lane.
std::vector<ControllerPoint> pointsOf(const MidiClip* clip, ControllerKind kind, int controller = 0)
{
	const ControllerLane* lane = clip->controllers().lane(kind, controller);
	return lane == nullptr ? std::vector<ControllerPoint>() : lane->points;
}

//! A lane as "tick:value tick:value ...": ControllerPoint has no QTest printer, and a compared
//! string names the point that differs and both of its numbers.
QString describe(const std::vector<ControllerPoint>& points)
{
	QStringList parts;
	for (const ControllerPoint& point : points)
	{
		parts << QStringLiteral("%1:%2").arg(point.tick).arg(point.value);
	}
	return parts.join(QLatin1Char(' '));
}

//! The step count as the project file carries it - the public read of the clip's own m_steps.
int stepsOf(MidiClip* clip)
{
	QDomDocument doc;
	QDomElement parent = doc.createElement(QStringLiteral("track"));
	return clip->saveState(doc, parent).attribute(QStringLiteral("steps")).toInt();
}

//! What the clip PLAYS at @a ticks: ControllerLane::valueAt's answer, i.e. the interpolation and
//! the held ends, not the stored points - "<no lane>" when the clip carries no such lane.
QString valuesAt(const MidiClip* clip, ControllerKind kind, int controller, const QVector<tick_t>& ticks)
{
	const ControllerLane* lane = clip->controllers().lane(kind, controller);
	if (lane == nullptr) { return QStringLiteral("<no lane>"); }
	QStringList parts;
	for (tick_t tick : ticks)
	{
		parts << QStringLiteral("%1:%2").arg(tick).arg(lane->valueAt(tick));
	}
	return parts.join(QLatin1Char(' '));
}

//! The lane's played values at @a ticks, without their ticks - for comparing two tick sets that are
//! meant to hold one curve (the first half, and the half that repeats it).
QString valuesOnly(const MidiClip* clip, ControllerKind kind, int controller, const QVector<tick_t>& ticks)
{
	const ControllerLane* lane = clip->controllers().lane(kind, controller);
	if (lane == nullptr) { return QStringLiteral("<no lane>"); }
	QStringList parts;
	for (tick_t tick : ticks) { parts << QString::number(lane->valueAt(tick)); }
	return parts.join(QLatin1Char(' '));
}

//! The same ticks, every one moved by @a by.
QVector<tick_t> shifted(const QVector<tick_t>& ticks, tick_t by)
{
	QVector<tick_t> moved;
	moved.reserve(ticks.size());
	for (tick_t tick : ticks) { moved.append(tick + by); }
	return moved;
}

//! Where a one-bar clip's curve is sampled: its points, ticks between them, and both ends of the
//! first half, so a changed interpolation anywhere shows up.
QVector<tick_t> firstHalfSamples() { return {0, 1, 48, 95, 96, 144, 191}; }

//! The clip's element without its journal id: the id names the clip it was saved from, two objects
//! cannot share one (the journal says so on stderr), and the lanes are what this case is about.
QDomElement withoutJournalId(const QDomElement& element)
{
	QDomElement copy = element.cloneNode(true).toElement();
	const QDomElement journal = copy.firstChildElement(QStringLiteral("journallingObject"));
	if (!journal.isNull()) { copy.removeChild(journal); }
	return copy;
}

} // namespace

class MidiClipControllersLoadTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }

	void cleanupTestCase() { Engine::destroy(); }

	void aMalformedTickOrValueIsDroppedInsteadOfBecomingAPointAtZero()
	{
		MidiClipControllers controllers;
		controllers.load(clipWith({point(QStringLiteral("bad"), QStringLiteral("64")), point(QStringLiteral("96"), QStringLiteral("3"))}));
		QCOMPARE(controllers.lanes().size(), std::size_t{1});
		const ControllerLane* lane = controllers.lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{1});
		QCOMPARE(lane->points[0].tick, tick_t{96});
		QCOMPARE(lane->points[0].value, 3);

		// A value too large for an int, and a missing attribute, are dropped the same way.
		controllers.load(clipWith({point(QStringLiteral("48"), QStringLiteral("99999999999")), point(QStringLiteral("192"), QStringLiteral("64"))}));
		const ControllerLane* only = controllers.lane(ControllerKind::ControlChange, 7);
		QVERIFY(only != nullptr);
		QCOMPARE(only->points.size(), std::size_t{1});
		QCOMPARE(only->points[0].tick, tick_t{192});
	}

	void aGoodLaneRoundTripsAndTheValueStaysInRange()
	{
		MidiClipControllers written;
		written.setPoints(ControllerKind::ControlChange, 7, {{0, 0}, {96, 100}});
		QDomDocument doc;
		QDomElement clip = doc.createElement(QStringLiteral("clip"));
		written.save(doc, clip);

		MidiClipControllers read;
		read.load(clip);
		QCOMPARE(read.lanes().size(), std::size_t{1});
		const ControllerLane* lane = read.lane(ControllerKind::ControlChange, 7);
		QVERIFY(lane != nullptr);
		QCOMPARE(lane->points.size(), std::size_t{2});
		QCOMPARE(lane->points[1].tick, tick_t{96});
		QCOMPARE(lane->points[1].value, 100);

		// A CC value above 127 is clamped to it, as it always was.
		MidiClipControllers clamped;
		clamped.load(clipWith({point(QStringLiteral("0"), QStringLiteral("200"))}));
		QCOMPARE(clamped.lane(ControllerKind::ControlChange, 7)->points[0].value, 127);
	}

	//! cluster new-p17-94, normal path: a beat clip with a rising CC curve in its first half, cloned.
	//! The curve is stored again in the second half, with the boundary points that keep the first
	//! half's interpolation where it was.
	void clonedStepsRepeatTheControllerCurve()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		for (int step : {0, 1, 2, 3}) { clip->setStep(step, true); }
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 0}, {96, 100}});
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)), QStringLiteral("0:0 96:100"));

		clip->cloneSteps();

		// The contract that already held: the step notes are in the second half too.
		QCOMPARE(static_cast<int>(clip->notes().size()), 8);
		QCOMPARE(stepsOf(clip), 32);
		QCOMPARE(TimePos::stepPosition(16).getTicks(), tick_t{192});
		// 191 holds the value the first half's tail already played, 192 starts the repeat at the value
		// the first half holds at tick 0, and 288 is the curve's second point again.
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)),
			QStringLiteral("0:0 96:100 191:100 192:0 288:100"));
	}

	//! cluster new-p17-94: the first half plays exactly the values it played before the clone. The
	//! repeated points must not become an interpolation target for it - without the boundary pin,
	//! tick 144 dropped from 100 to 50.
	void theFirstHalfKeepsEveryValueItPlayed()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 0}, {96, 100}});
		const QString before = valuesAt(clip, ControllerKind::ControlChange, 7, firstHalfSamples());
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {144}), QStringLiteral("144:100"));

		clip->cloneSteps();

		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, firstHalfSamples()), before);
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {144}), QStringLiteral("144:100"));
	}

	//! cluster new-p17-94: and the second half plays those same values again, one half further along -
	//! the repeat is the curve, not a shifted copy of its stored points.
	void theSecondHalfReplaysTheFirstHalf()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 0}, {96, 100}});
		const QString played = valuesOnly(clip, ControllerKind::ControlChange, 7, firstHalfSamples());

		clip->cloneSteps();

		QCOMPARE(valuesOnly(clip, ControllerKind::ControlChange, 7, shifted(firstHalfSamples(), 192)), played);
	}

	//! cluster new-p17-94: a curve whose first point is after tick zero is held before it, and the
	//! repeat opens on that held value (otherwise the second half starts on the wrong one).
	void aLaneWhoseFirstPointIsAfterZeroRepeatsItsHeldValue()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{48, 10}, {96, 60}});
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {0, 48}), QStringLiteral("0:10 48:10"));

		clip->cloneSteps();

		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)),
			QStringLiteral("48:10 96:60 191:60 192:10 240:10 288:60"));
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {0, 48, 96, 144, 191}),
			QStringLiteral("0:10 48:10 96:60 144:60 191:60"));
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {192, 240, 288, 336, 383}),
			QStringLiteral("192:10 240:10 288:60 336:60 383:60"));
	}

	//! cluster new-p17-94, no data loss: a lane that already carries a point at or past the second
	//! half's start is left exactly as it is. Writing the repeat there would either overwrite that
	//! point or rewrite the tail the first half already interpolates toward it.
	void aPointInTheSecondHalfIsKeptAndItsLaneIsLeftAlone()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 0}, {192, 20}});
		const QString played = valuesAt(clip, ControllerKind::ControlChange, 7, {48, 100, 144, 192});

		clip->cloneSteps();

		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)), QStringLiteral("0:0 192:20"));
		QCOMPARE(valuesAt(clip, ControllerKind::ControlChange, 7, {48, 100, 144, 192}), played);
	}

	//! cluster new-p17-94: the repeat follows the clip's own step count, not one bar - a pattern grown
	//! by "Add steps" repeats at ITS half (32 steps = 384 ticks).
	void clonedStepsFollowTheClipsStepCount()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->addSteps();
		QCOMPARE(stepsOf(clip), 32);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{100, 5}, {300, 6}});

		clip->cloneSteps();

		QCOMPARE(stepsOf(clip), 64);
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)),
			QStringLiteral("100:5 300:6 383:6 384:5 484:5 684:6"));
	}

	//! cluster new-p17-94: every lane kind the clip carries repeats with its own identity (kind and CC
	//! number). A stepped lane (program change) repeats without a tail pin: it holds between its
	//! points instead of interpolating, so nothing between them can change.
	void everyLaneKindRepeats()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 1, {{0, 5}});
		clip->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 8192}, {96, 12000}});
		clip->setControllerPoints(ControllerKind::ProgramChange, 0, {{0, 3}, {96, 9}});
		const QString stepped = valuesAt(clip, ControllerKind::ProgramChange, 0, {0, 95, 96, 144, 191});

		clip->cloneSteps();

		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 1)), QStringLiteral("0:5 192:5"));
		QCOMPARE(describe(pointsOf(clip, ControllerKind::PitchBend)),
			QStringLiteral("0:8192 96:12000 191:12000 192:8192 288:12000"));
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ProgramChange)),
			QStringLiteral("0:3 96:9 192:3 288:9"));
		QCOMPARE(valuesAt(clip, ControllerKind::ProgramChange, 0, {0, 95, 96, 144, 191}), stepped);
		QCOMPARE(valuesAt(clip, ControllerKind::ProgramChange, 0, {192, 287, 288, 300}),
			QStringLiteral("192:3 287:3 288:9 300:9"));
	}

	//! cluster new-p17-94: what the clone wrote is the clip's content, so it is what the project file
	//! carries and what a load brings back.
	void theRepeatedCurveSurvivesASaveAndLoad()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 0}, {96, 100}});
		clip->cloneSteps();

		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		const QDomElement element = clip->saveState(doc, parent);

		MidiClip* reloaded = clipOnANewTrack();
		QVERIFY(reloaded != nullptr);
		reloaded->restoreState(withoutJournalId(element));

		QCOMPARE(stepsOf(reloaded), 32);
		QCOMPARE(describe(pointsOf(reloaded, ControllerKind::ControlChange, 7)),
			QStringLiteral("0:0 96:100 191:100 192:0 288:100"));
	}

	//! cluster new-p17-94: a clip with no lane clones exactly as it always did - the repeat is a
	//! no-op when there is nothing to repeat.
	void aClipWithNoLaneStillClonesItsNotes()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		for (int step : {0, 1, 2, 3}) { clip->setStep(step, true); }

		clip->cloneSteps();

		QCOMPARE(static_cast<int>(clip->notes().size()), 8);
		QVERIFY(clip->controllers().empty());
	}

	//! cluster new-p17-94, exhaustion: cloneSteps doubles the step count without a bound. The 24th
	//! clone's second half is still a storable tick (1,610,612,736), but the copy of the lane's only
	//! point is not (2,610,612,736 > INT_MAX), so the checked arithmetic leaves the lane alone instead
	//! of storing a wrapped tick.
	void aCopiedTickThatDoesNotFitLeavesTheLaneAlone()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{1000000000, 42}});

		// 16 steps doubled 24 times is 268,435,456; its second half starts at 134,217,728 steps.
		for (int clone = 0; clone < 24; ++clone) { clip->cloneSteps(); }

		// The premise, in wide arithmetic (the step product is what leaves int here, not the steps).
		const long long half = 134217728LL * TimePos::ticksPerBar() / TimePos::stepsPerBar();
		QVERIFY(half <= static_cast<long long>(std::numeric_limits<tick_t>::max()));
		QVERIFY(half + 1000000000LL > static_cast<long long>(std::numeric_limits<tick_t>::max()));

		QCOMPARE(stepsOf(clip), 268435456);
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)), QStringLiteral("1000000000:42"));
	}
};

QTEST_GUILESS_MAIN(MidiClipControllersLoadTest)
#include "MidiClipControllersLoadTest.moc"
