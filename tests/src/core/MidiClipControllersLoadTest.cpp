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
 *  last value instead of replaying it. The cases below drive cloneSteps() on a real clip. */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QStringList>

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
		// And the curve goes with them, one half (16 steps = 192 ticks) further along, instead of
		// holding 100 for ever.
		QCOMPARE(TimePos::stepPosition(16).getTicks(), tick_t{192});
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)),
			QStringLiteral("0:0 96:100 192:0 288:100"));
	}

	//! cluster new-p17-94, boundary: a point at or past the first half's end belongs to the half
	//! being repeated's tail, so it is neither moved nor copied past the clip's new end.
	void aPointAlreadyInTheSecondHalfStaysPut()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{48, 10}, {192, 20}, {200, 30}});

		clip->cloneSteps();

		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)),
			QStringLiteral("48:10 192:20 200:30 240:10"));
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
			QStringLiteral("100:5 300:6 484:5 684:6"));
	}

	//! cluster new-p17-94: every lane kind the clip carries repeats, each keeping its own identity
	//! (kind and CC number).
	void everyLaneKindRepeats()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		clip->setControllerPoints(ControllerKind::ControlChange, 1, {{0, 5}});
		clip->setControllerPoints(ControllerKind::PitchBend, 0, {{0, 8192}, {96, 12000}});
		clip->setControllerPoints(ControllerKind::ProgramChange, 0, {{0, 3}});

		clip->cloneSteps();

		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 1)), QStringLiteral("0:5 192:5"));
		QCOMPARE(describe(pointsOf(clip, ControllerKind::PitchBend)),
			QStringLiteral("0:8192 96:12000 192:8192 288:12000"));
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ProgramChange)), QStringLiteral("0:3 192:3"));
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
			QStringLiteral("0:0 96:100 192:0 288:100"));
	}

	//! cluster new-p17-94, exhaustion: cloneSteps doubles the step count without a bound, and past
	//! the point where the second half's tick is storable there is nowhere a lane point could be
	//! moved to, so the lanes are left exactly as they are - never written at a wrapped tick.
	void anOffsetNoTickCanHoldLeavesTheLanesAlone()
	{
		MidiClip* clip = clipOnANewTrack();
		QVERIFY(clip != nullptr);
		// Far beyond every tick the clones below reach, so no clone ever duplicates it: the lane can
		// only change if a clone writes a point at an offset that does not fit.
		clip->setControllerPoints(ControllerKind::ControlChange, 7, {{2000000000, 42}});

		// 16 steps doubling to 536,870,912: the 25th clone's second half starts past INT_MAX.
		for (int clone = 0; clone < 25; ++clone) { clip->cloneSteps(); }

		QCOMPARE(stepsOf(clip), 536870912);
		QCOMPARE(describe(pointsOf(clip, ControllerKind::ControlChange, 7)), QStringLiteral("2000000000:42"));
	}
};

QTEST_GUILESS_MAIN(MidiClipControllersLoadTest)
#include "MidiClipControllersLoadTest.moc"