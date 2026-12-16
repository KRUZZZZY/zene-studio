/*
 *  * TakeLaneCompTest.cpp - the composite (task #600): what a selection paints,
 *                        how it resolves, and the comp.* command surface that
 *                        drives it - including its A16 undo contract.
 *
 * The other half of the feature, the take lanes themselves and the
 * non-destructive property of the audio they hold, is TakeLaneTest.cpp; the
 * fixtures both halves build a take lane with are in TakeLaneTestSupport.h, so
 * there is ONE definition of "a take track".
 *
 * The composite's own claims, in the shortest true form (docs/COMPING.md,
 * design §2.3):
 *   I6  a composite is ordered and gapless over its span, and every segment
 *       names a lane the track has - including after a lane is removed;
 *   and the surface holds the A16 contract: every comp.* mutation is ONE
 *       undoable step through the Track's or the Clip's own ProjectJournal
 *       checkpoint, and every comp.* id has a row of the right class.
 *
 * A selection that would leave a hole, or a lane the track does not have, is
 * REFUSED and writes nothing: the model has no partial state, so a refusal and
 * a no-op are distinguishable.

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

#include <QCryptographicHash>
#include <QDomDocument>

#include "ControlEdit.h"
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QVector>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "Clip.h"
#include "ControlCompSupport.h"   // takeClipId(), the comp.* helpers
#include "ControlRegistry.h"
#include "ControlReversibility.h"  // the A16 table this test holds to account
#include "Engine.h"
#include "ReversibilityTestSupport.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLane.h"
#include "TakeLaneTestSupport.h"   // the two halves' shared take-lane fixtures
#include "TimePos.h"
#include "Track.h"
#include "TrackContainer.h"

using namespace lmms;
using namespace taketest;

class TakeLaneCompTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY(m_dir.isValid());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Refusals write nothing: the model has no partial state, and the rule
	//! `canSelect` exposes is the one `selectSegment` enforces.
	void anInvalidSelectionIsRefusedAndWritesNothing()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		const int lanesBefore = model.laneCount();

		QVERIFY(model.hasLane(0));
		QVERIFY(!model.canSelect(0, 0, 0));          // empty range
		QVERIFY(!model.canSelect(50, 10, 0));        // reversed
		QVERIFY(!model.canSelect(-1, 10, 0));        // negative start
		QVERIFY(!model.canSelect(0, 10, 0, -1));     // negative slip
		QVERIFY(!model.canSelect(0, 10, 7));         // no such lane
		QVERIFY(!model.selectSegment(0, 10, 7));
		QVERIFY(model.segments().empty());
		QCOMPARE(model.laneCount(), lanesBefore);
	}

	//! Comp segment fields are a strict load shape: required range/lane values
	//! and an optional slip must parse as non-negative integers.
	void malformedCompAttributesAreDropped()
	{
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
		lane.setAttribute(QStringLiteral("id"), 1);
		lane.setAttribute(QStringLiteral("index"), 0);
		element.appendChild(lane);
		QDomElement segment = doc.createElement(QStringLiteral("z:segment"));
		segment.setAttribute(QStringLiteral("begin"), 0);
		segment.setAttribute(QStringLiteral("end"), 100);
		segment.setAttribute(QStringLiteral("lane"), 0);
		element.appendChild(segment);

		TakeLaneModel model;
		model.loadSettings(element);
		QCOMPARE(static_cast<int>(model.segments().size()), 1);

		const auto assertDropped = [&model, &element]() {
			model.loadSettings(element);
			QVERIFY(model.segments().empty());
		};
		segment.setAttribute(QStringLiteral("lane"), -1);
		assertDropped();
		segment.setAttribute(QStringLiteral("lane"), QStringLiteral("oops"));
		assertDropped();
		segment.removeAttribute(QStringLiteral("lane"));
		assertDropped();
		segment.setAttribute(QStringLiteral("lane"), 0);
		segment.setAttribute(QStringLiteral("slip"), -1);
		assertDropped();
		segment.setAttribute(QStringLiteral("slip"), QStringLiteral("oops"));
		assertDropped();
		segment.removeAttribute(QStringLiteral("slip"));
		segment.setAttribute(QStringLiteral("begin"), QStringLiteral("oops"));
		assertDropped();
		segment.setAttribute(QStringLiteral("begin"), -1);
		assertDropped();
		segment.setAttribute(QStringLiteral("begin"), 0);
		segment.setAttribute(QStringLiteral("end"), QStringLiteral("oops"));
		assertDropped();
		segment.removeAttribute(QStringLiteral("end"));
		assertDropped();
		segment.setAttribute(QStringLiteral("end"), 100);
		segment.removeAttribute(QStringLiteral("begin"));
		assertDropped();
	}

	// ------------------------------------------------------------------ composite

	//! A selection paints: the range is cut out of every existing segment, the
	//! new choice is inserted, and the composite stays ordered and gapless.
	void aSelectionSplitsWhatItOverwritesAndStaysGapless()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane(QStringLiteral("base"));
		model.addLane(QStringLiteral("take 2"));
		model.addLane(QStringLiteral("take 3"));

		QVERIFY(model.selectSegment(0, 100, 1));
		QCOMPARE(static_cast<int>(model.segments().size()), 1);
		QVERIFY(model.selectSegment(50, 150, 2));
		QCOMPARE(static_cast<int>(model.segments().size()), 2);
		QCOMPARE(segmentBegins(model), (QVector<int>{0, 50}));
		QCOMPARE(model.segments().front().laneIndex, 1);
		QCOMPARE(model.segments().back().laneIndex, 2);
		QCOMPARE(model.segments().front().endTick, model.segments().back().beginTick);

		// A span the composite does not reach yet is FILLED with the base lane,
		// so the composite is total over the span the caller names.
		QCOMPARE(model.rebuild(0, 200), 3);
		QCOMPARE(segmentBegins(model), (QVector<int>{0, 50, 150}));
		QCOMPARE(model.segments().back().laneIndex, 0);
		QCOMPARE(model.segments().back().endTick, 200);
		int begin = 0;
		int end = 0;
		QVERIFY(model.span(&begin, &end));
		QCOMPARE(begin, 0);
		QCOMPARE(end, 200);
		// Idempotent: a second rebuild of the same span changes nothing.
		QCOMPARE(model.rebuild(0, 200), 3);
		QCOMPARE(model.rebuild(), 3);
	}

	//! Removing a lane re-points the range it supplied to the base lane instead
	//! of leaving a hole, and removing the last lane clears the composite.
	//! 0.5.0 E2: two plain selections of one lane are ONE continuous read (a slip
	//! of 0 is the take at its own place on both sides) and merge; a selection
	//! that JUMPS in the take - a different slip - is not merged, because a merge
	//! would silently change what each tick reads.
	void removingALaneRepointsItsSegmentsToTheBaseLane()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		model.addLane();
		QVERIFY(model.selectSegment(0, 200, 1));
		QCOMPARE(static_cast<int>(model.segments().size()), 1);

		QVERIFY(model.removeLane(1));
		QCOMPARE(static_cast<int>(model.segments().size()), 1);
		QCOMPARE(model.segments().front().laneIndex, 0);
		QCOMPARE(model.segments().front().beginTick, 0);
		QCOMPARE(model.segments().front().endTick, 200);

		// Continuous: the same lane at the same slip on both sides is one read.
		QVERIFY(model.selectSegment(0, 100, 0));
		QVERIFY(model.selectSegment(100, 200, 0));
		QCOMPARE(static_cast<int>(model.segments().size()), 1);
		QCOMPARE(model.segments().back().sourceOffset, 0);
		// The jump shape: the second half slipped is a deliberate seam, kept.
		QVERIFY(model.selectSegment(100, 200, 0, 30));
		QCOMPARE(static_cast<int>(model.segments().size()), 2);
		QCOMPARE(model.segments().back().sourceOffset, 30);

		// Removing the LAST lane clears the composite: with no lane left there
		// is nothing that could supply a tick, and a comp of nothing is nothing.
		QVERIFY(model.removeLane(0));
		QVERIFY(model.segments().empty());
		QVERIFY(model.isEmpty());
	}

	//! Resolution is a pure function of the composite: the same tick answers
	//! differently once a selection changes, and a tick outside the span has no
	//! answer at all rather than a default one.
	void resolutionFollowsTheSelection()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		model.addLane();
		QVERIFY(model.selectSegment(0, 100, 1));

		int lane = -1;
		int offset = -1;
		QVERIFY(model.resolve(40, &lane, &offset));
		QCOMPARE(lane, 1);
		QCOMPARE(offset, 0);  // 0.5.0 E2: the SLIP, constant across the segment - not a position growing with the tick
		QVERIFY(!model.resolve(4000, &lane, &offset));
		QVERIFY(model.selectSegment(50, 100, 1, 12));
		QVERIFY(model.resolve(60, &lane, &offset));
		QCOMPARE(offset, 12);
		QVERIFY(model.resolve(99, &lane, &offset));
		QCOMPARE(offset, 12);

		QVERIFY(model.selectSegment(0, 100, 0));
		QVERIFY(model.resolve(40, &lane, &offset));
		QCOMPARE(lane, 0);
	}

	//! Cluster new-p8-235: the composite's tick lookup runs on the audio thread, so
	//! its cost is bounded by the segment count's logarithm (twice the bit width
	//! plus one), not by the count: 512 segments - 256 per lane, the per-lane
	//! budget - must answer every tick inside that bound, the late ones included.
	void compositeLookupStaysLogarithmic()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		model.addLane();
		for (int i = 0; i < 512; ++i) { QVERIFY(model.selectSegment(i * 10, i * 10 + 10, i % 2)); }
		QCOMPARE(model.segments().size(), std::size_t{512});

		const int bound = 2 * (static_cast<int>(std::bit_width(std::size_t{512})) + 1);
		for (int i = 0; i < 512; ++i)
		{
			const int tick = i * 10 + 5;
			int probes = -1;
			QCOMPARE(model.segmentIndexAt(tick, &probes), i);
			QVERIFY2(probes <= bound, qPrintable(QStringLiteral("tick %1 took %2 steps, bound %3")
				.arg(tick).arg(probes).arg(bound)));
			int lane = -1;
			int offset = -1;
			QVERIFY(model.resolve(tick, &lane, &offset));
			QCOMPARE(lane, i % 2);
		}
		for (const int tick : {5120, -1})
		{
			int probes = -1;
			QCOMPARE(model.segmentIndexAt(tick, &probes), -1);
			QVERIFY2(probes <= bound, qPrintable(QStringLiteral("tick %1 took %2 steps, bound %3")
				.arg(tick).arg(probes).arg(bound)));
		}
	}

	//! Cluster new-p8-235: behaviour preservation. Whatever the lookup's strategy,
	//! it must answer every tick exactly as the ordered scan does - first segment
	//! that starts at or before the tick and ends after it - through every edit
	//! that rewrites the composite, including a loaded one with overlapping segments.
	void compositeLookupMatchesTheOrderedScan()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		model.addLane();

		const auto reference = [](const TakeLaneModel& m, int tick) {
			const std::vector<TakeLaneSegment>& segs = m.segments();
			for (std::size_t i = 0; i < segs.size(); ++i)
			{
				if (tick < segs[i].beginTick) { break; }
				if (tick >= segs[i].endTick) { continue; }
				return static_cast<int>(i);
			}
			return -1;
		};
		const auto check = [&model, &reference](const char* label) {
			int maxEnd = 0;
			for (const TakeLaneSegment& seg : model.segments()) { maxEnd = std::max(maxEnd, seg.endTick); }
			for (int tick = -5; tick <= maxEnd + 5; ++tick)
			{
				const int expected = reference(model, tick);
				const int actual = model.segmentIndexAt(tick);
				if (actual != expected)
				{
					qWarning("%s: tick %d: segmentIndexAt %d, ordered scan %d", label, tick, actual, expected);
					return false;
				}
				int lane = -1;
				int offset = -1;
				if (model.resolve(tick, &lane, &offset) != (expected >= 0))
				{
					qWarning("%s: tick %d: resolve disagrees about coverage", label, tick);
					return false;
				}
				if (expected >= 0)
				{
					const TakeLaneSegment& seg = model.segments()[static_cast<std::size_t>(expected)];
					if (lane != seg.laneIndex || offset != seg.sourceOffset)
					{
						qWarning("%s: tick %d: resolve gave lane %d slip %d, segment has lane %d slip %d",
							label, tick, lane, offset, seg.laneIndex, seg.sourceOffset);
						return false;
					}
				}
			}
			return true;
		};

		QVERIFY(model.selectSegment(0, 400, 0));
		QVERIFY2(check("selectSegment 1"), "selectSegment 1");
		QVERIFY(model.selectSegment(100, 200, 1, 7));
		QVERIFY2(check("selectSegment 2"), "selectSegment 2");
		QVERIFY(model.selectSegment(150, 300, 0, 3));
		QVERIFY2(check("selectSegment 3"), "selectSegment 3");
		QVERIFY(model.selectSegment(50, 60, 1));
		QVERIFY2(check("selectSegment 4"), "selectSegment 4");

		model.rebuild(0, 500);
		QVERIFY2(check("rebuild(0, 500)"), "rebuild(0, 500)");
		model.rebuild();
		QVERIFY2(check("rebuild()"), "rebuild()");
		model.canRebuild(0, 50);
		QVERIFY2(check("canRebuild"), "canRebuild");
		QVERIFY(model.removeLane(1));
		QVERIFY2(check("removeLane"), "removeLane");

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		const auto addLaneElement = [&doc, &element](int id, int index) {
			QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
			lane.setAttribute(QStringLiteral("id"), id);
			lane.setAttribute(QStringLiteral("index"), index);
			element.appendChild(lane);
		};
		const auto addSegmentElement = [&doc, &element](int begin, int end, int lane) {
			QDomElement seg = doc.createElement(QStringLiteral("z:segment"));
			seg.setAttribute(QStringLiteral("begin"), begin);
			seg.setAttribute(QStringLiteral("end"), end);
			seg.setAttribute(QStringLiteral("lane"), lane);
			element.appendChild(seg);
		};
		addLaneElement(9001, 0);
		addLaneElement(9002, 1);
		addSegmentElement(0, 100, 0);
		addSegmentElement(10, 20, 1);
		addSegmentElement(50, 60, 1);
		addSegmentElement(200, 300, 0);
		model.loadSettings(element);
		QVERIFY(model.segments().size() >= 3);
		QVERIFY2(check("loadSettings overlapping"), "loadSettings overlapping");

		model.clear();
		QVERIFY2(check("clear"), "clear");
	}

	//! 0.5.0 E2: a slip is the segment's own - painting over part of a segment,
	//! or clamping it to a span, keeps it on what is left; the same slip next to
	//! it joins it; and it travels in the file as `slip`. A pre-0.5.0 `srcpos`
	//! held the old, contradictory reading and nothing ever played it, so a load
	//! ignores it (an old project sounds as it always did).
	void aSlipIsKeptBySplitsAndClampsAndTravelsAsSlip()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		model.addLane();
		model.addLane();
		QVERIFY(model.selectSegment(0, 200, 1, 30));
		QVERIFY(model.selectSegment(80, 120, 2));
		QCOMPARE(segmentBegins(model), (QVector<int>{0, 80, 120}));
		QCOMPARE(model.segments().front().sourceOffset, 30);
		QCOMPARE(model.segments().back().sourceOffset, 30);  // the right part keeps the slip
		QCOMPARE(model.rebuild(50, 180), 3);
		QCOMPARE(model.segments().front().beginTick, 50);
		QCOMPARE(model.segments().front().sourceOffset, 30);  // clamped, slip kept
		QVERIFY(model.selectSegment(80, 120, 1, 30));          // the same slip between them: one read again
		QCOMPARE(static_cast<int>(model.segments().size()), 1);

		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		model.saveSettings(doc, element);
		const QDomElement seg = element.firstChildElement(QStringLiteral("z:segment"));
		QCOMPARE(seg.attribute(QStringLiteral("slip")), QStringLiteral("30"));
		QVERIFY(!seg.hasAttribute(QStringLiteral("srcpos")));
		TakeLaneModel back;
		back.loadSettings(element);
		QCOMPARE(back.segments().front().sourceOffset, 30);

		QDomElement legacy = element.cloneNode(true).toElement();
		QDomElement legacySeg = legacy.firstChildElement(QStringLiteral("z:segment"));
		legacySeg.removeAttribute(QStringLiteral("slip"));
		legacySeg.setAttribute(QStringLiteral("srcpos"), 40);
		TakeLaneModel old;
		old.loadSettings(legacy);
		QCOMPARE(static_cast<int>(old.segments().size()), 1);
		QCOMPARE(old.segments().front().sourceOffset, 0);
	}

	//! 0.5.0 E2: the take that supplies a slipped tick must reach the slipped
	//! tick too, and the frame reported is the slipped one.
	void aSlippedTickResolvesToTheSlippedFrame()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		model.addLane();
		const int length = clips[0]->length().getTicks();
		QVERIFY(length > 100);
		QVERIFY(model.selectSegment(0, length, 0, 40));
		f_cnt_t frame = 0;
		int lane = -1;
		QVERIFY(model.resolveSource(track->getClips(), 10, &frame, &lane));
		QCOMPARE(frame, clips[0]->sourceFrameAt(TimePos(50)));
		// Near the end the slipped read runs off the take: unresolved, not guessed at.
		QVERIFY(model.takeAt(track->getClips(), length - 20) == nullptr);
		QVERIFY(!model.resolveSource(track->getClips(), length - 20, &frame, &lane));
	}

	//! Cluster new-p9-72: the state report must not add a segment's slip to its tick in int.
	//! A loaded composite may overlap (loadSettings() keeps overlapping segments apart, and
	//! no authoring path can paint one), so the take a segment's first tick resolves to can
	//! be ANOTHER segment's, carrying that segment's slip - a non-negative int from 0 to
	//! INT_MAX (readNonNegativeInt). The frame reported is the one the engine reads at that
	//! tick; adding beginTick + sourceOffset here overflowed int for the overlapping
	//! segment's INT_MAX slip and reported a negative tick's frame instead.
	void theStateReportDoesNotOverflowALoadedSlipsTick()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		const int length = clips[0]->length().getTicks();
		QVERIFY(length > 100);

		QDomDocument doc;
		QDomElement lanes = doc.createElement(QStringLiteral("takelanes"));
		const auto addLane = [&doc, &lanes](int id, int index) {
			QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
			lane.setAttribute(QStringLiteral("id"), id);
			lane.setAttribute(QStringLiteral("index"), index);
			lanes.appendChild(lane);
		};
		const auto addSegment = [&doc, &lanes](int begin, int end, int lane, int slip) {
			QDomElement seg = doc.createElement(QStringLiteral("z:segment"));
			seg.setAttribute(QStringLiteral("begin"), begin);
			seg.setAttribute(QStringLiteral("end"), end);
			seg.setAttribute(QStringLiteral("lane"), lane);
			seg.setAttribute(QStringLiteral("slip"), slip);
			lanes.appendChild(seg);
		};
		addLane(9101, 0);
		addLane(9102, 1);
		addSegment(0, length, 0, 0);
		addSegment(length / 2, length / 2 + 10, 1, std::numeric_limits<int>::max());
		model.loadSettings(lanes);
		QCOMPARE(model.segments().size(), std::size_t{2});
		QCOMPARE(model.segments()[1].sourceOffset, std::numeric_limits<int>::max());

		// The overlap's first tick resolves to lane 0 at slip 0 (the first segment covering
		// it), so that take, unslipped, is what plays there - and what the report must say.
		const int begin = model.segments()[1].beginTick;
		f_cnt_t played = 0;
		QVERIFY(model.resolveSource(track->getClips(), begin, &played, nullptr));
		QCOMPARE(played, clips[0]->sourceFrameAt(TimePos(begin)));
		QVERIFY(played > 0);

		const QJsonArray resolved = control::resolvedState(track);
		QCOMPARE(static_cast<int>(resolved.size()), 2);
		for (const QJsonValue& entry : resolved)
		{
			QCOMPARE(entry.toObject().value(QStringLiteral("status")).toString(), QStringLiteral("bound"));
			QCOMPARE(entry.toObject().value(QStringLiteral("clip")).toString(), control::takeClipId(clips[0]));
		}
		QVERIFY(!control::takeClipId(clips[0]).isEmpty());
		QCOMPARE(resolved[1].toObject().value(QStringLiteral("frame")).toDouble(), static_cast<double>(played));
	}

	//! 0.5.0 E2: a MIDI take is gated per note and has no slipped read, so a
	//! non-zero slip on an instrument track is refused rather than stored unheard.
	void aSlipOnAnInstrumentTrackIsRefused()
	{
		const ControlResult track = revtest::run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY(track.ok);
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), trackId}}).ok);
		const QJsonObject select{{QStringLiteral("track"), trackId}, {QStringLiteral("begin"), 0}, {QStringLiteral("end"), 96},
			{QStringLiteral("lane"), 0}, {QStringLiteral("srcpos"), 10}};
		QCOMPARE(revtest::run(QStringLiteral("comp.select"), select).errorKind, ControlErrorKind::Refused);
		QJsonObject plain = select;
		plain.insert(QStringLiteral("srcpos"), 0);
		QVERIFY(revtest::run(QStringLiteral("comp.select"), plain).ok);
	}

	//! Cluster new-p22-92: the slip rule is about an AUDIO track's read, so a
	//! request that names no track cannot satisfy it either. The helper used to
	//! skip its check when the track was null and answer "accepted" for a slip
	//! nothing could play - a wrong answer to its own question. A zero slip asks
	//! for no slip and stays accepted, and a real sample track keeps accepting a
	//! slip (the guard must not reject the caller it exists for).
	void aSlipWithoutATrackIsRefusedAndASampleTrackStillTakesOne()
	{
		ControlResult error;
		QVERIFY2(!control::slipAccepted(nullptr, 10, &error), "a slip was accepted with no track to play it");
		QCOMPARE(error.errorKind, ControlErrorKind::Refused);
		QVERIFY(!error.errorMessage.isEmpty());

		// Nothing asked for, nothing to check: 0 is not a slip.
		ControlResult noSlip;
		QVERIFY(control::slipAccepted(nullptr, 0, &noSlip));

		// The caller the rule exists for is unchanged: a slip on an audio track.
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		ControlResult onAudio;
		QVERIFY(control::slipAccepted(track, 10, &onAudio));
		QCOMPARE(onAudio.errorKind, ControlErrorKind::None);
	}

	// ------------------------------------------------------------------ the surface

	//! The command group, driven the way an agent drives it: lanes, assignment,
	//! selection, rebuild and the state query, each with a typed refusal where
	//! the request is one the model cannot honour.
	//! R3.3: a MIDI clip is a take too - comp.assign tags it, and the tag survives the
	//! clip's own save/load (MidiClip writes Clip::saveClipEdits' `lane`).
	void aMidiClipIsAssignedToALane()
	{
		const ControlResult track = revtest::run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}});
		QVERIFY(track.ok);
		const QString trackId = track.result.value(QStringLiteral("track")).toString();
		const ControlResult clip = revtest::run(QStringLiteral("clip.add"),
			{{QStringLiteral("track"), trackId}, {QStringLiteral("position"), 0}});
		QVERIFY(clip.ok);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), trackId}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), trackId}}).ok);
		const ControlResult assigned = revtest::run(QStringLiteral("comp.assign"),
			{{QStringLiteral("clip"), clip.result.value(QStringLiteral("clip"))}, {QStringLiteral("lane"), 1}});
		QVERIFY2(assigned.ok, qPrintable(assigned.errorMessage));
		control::ClipRef ref;
		ControlResult error;
		QVERIFY(control::resolveClip(clip.result.value(QStringLiteral("clip")).toString(), &ref, &error));
		QCOMPARE(ref.clip->laneIndex(), 1);
		QDomDocument document;
		QDomElement parent = document.createElement(QStringLiteral("track"));
		const QDomElement saved = ref.clip->saveState(document, parent);
		ref.clip->setLaneIndex(0);
		ref.clip->restoreState(saved);
		QCOMPARE(ref.clip->laneIndex(), 1);
	}

	//! R3.1: comp.audition sets a lane aside as monitoring state and back, touching no
	//! composite and no journal (TakeLaneCompPlaybackTest holds what it does to the sound).
	void auditionIsMonitoringStateOnTheModel()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 2, &clips);
		QVERIFY(track != nullptr);
		const QString id = control::trackIdOf(track);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		const ControlResult on = revtest::run(QStringLiteral("comp.audition"),
			{{QStringLiteral("track"), id}, {QStringLiteral("lane"), 0}});
		QVERIFY2(on.ok, qPrintable(on.errorMessage));
		QCOMPARE(on.result.value(QStringLiteral("auditioning")).toInt(), 0);
		QVERIFY(on.result.value(QStringLiteral("previous")).isNull());
		QCOMPARE(track->takeLanes().auditionLane(), 0);
		QCOMPARE(revtest::run(QStringLiteral("comp.audition"), {{QStringLiteral("track"), id},
			{QStringLiteral("lane"), 7}}).errorKind, ControlErrorKind::NotFound);
		const ControlResult off = revtest::run(QStringLiteral("comp.audition"), {{QStringLiteral("track"), id}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		QVERIFY(off.result.value(QStringLiteral("auditioning")).isNull());
		QCOMPARE(track->takeLanes().auditionLane(), -1);
	}

	void theCommandGroupAddsSelectsRebuildsAndReports()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 2, &clips);
		QVERIFY(track != nullptr);
		const QString id = control::trackIdOf(track);

		ControlResult added = revtest::run(QStringLiteral("comp.lane_add"),
			{{QStringLiteral("track"), id}, {QStringLiteral("name"), QStringLiteral("take 1")}});
		QVERIFY2(added.ok, qPrintable(added.errorMessage));
		QCOMPARE(added.result.value(QStringLiteral("lane")).toInt(), 0);
		QVERIFY2(revtest::run(QStringLiteral("comp.lane_add"),
			{{QStringLiteral("track"), id}}).ok, "second lane_add");

		ControlResult assigned = revtest::run(QStringLiteral("comp.assign"),
			{{QStringLiteral("clip"), control::takeClipId(clips[1])},
				{QStringLiteral("lane"), 1}});
		QVERIFY2(assigned.ok, qPrintable(assigned.errorMessage));
		QCOMPARE(assigned.result.value(QStringLiteral("previous_lane")).toInt(), 0);
		QCOMPARE(clips[1]->laneIndex(), 1);

		const int length = clips[0]->length().getTicks();
		ControlResult selected = revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length}, {QStringLiteral("lane"), 1}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QJsonObject composite = selected.result.value(QStringLiteral("composite")).toObject();
		QCOMPARE(composite.value(QStringLiteral("segments")).toArray().size(), 1);
		QCOMPARE(composite.value(QStringLiteral("resolved")).toArray()
			.first().toObject().value(QStringLiteral("clip")).toString(),
			control::takeClipId(clips[1]));

		ControlResult rebuilt = revtest::run(QStringLiteral("comp.rebuild"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length * 2}});
		QVERIFY2(rebuilt.ok, qPrintable(rebuilt.errorMessage));
		QCOMPARE(rebuilt.result.value(QStringLiteral("segments_after")).toInt(), 2);

		ControlResult state = revtest::run(QStringLiteral("comp.get_state"),
			{{QStringLiteral("track"), id}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		QCOMPARE(state.result.value(QStringLiteral("lane_count")).toInt(), 2);
		// Two takes: the clip nobody assigned is on the base lane (0), the one
		// comp.assign moved is on lane 1. Which lane holds which is the point.
		QCOMPARE(state.result.value(QStringLiteral("take_count")).toInt(), 2);
		const QJsonArray lanes = state.result.value(QStringLiteral("lanes")).toArray();
		QCOMPARE(lanes.at(0).toObject().value(QStringLiteral("takes")).toArray()
			.first().toString(), control::takeClipId(clips[0]));
		QCOMPARE(lanes.at(1).toObject().value(QStringLiteral("takes")).toArray()
			.first().toString(), control::takeClipId(clips[1]));
		QVERIFY(!state.result.value(QStringLiteral("composite")).toObject()
			.value(QStringLiteral("segments")).toArray().isEmpty());

		ControlResult listed = revtest::run(QStringLiteral("comp.lane_list"), {});
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QVERIFY(listed.result.value(QStringLiteral("count")).toInt() >= 1);

		// Typed refusals: a lane the track does not have, a reversed range, a
		// track that does not exist.
		QCOMPARE(revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 10},
				{QStringLiteral("end"), 5}, {QStringLiteral("lane"), 0}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QCOMPARE(revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), 10}, {QStringLiteral("lane"), 9}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(revtest::run(QStringLiteral("comp.lane_remove"),
			{{QStringLiteral("track"), id}, {QStringLiteral("lane"), 9}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(revtest::run(QStringLiteral("comp.get_state"),
			{{QStringLiteral("track"), QStringLiteral("trk-9999")}}).errorKind,
			ControlErrorKind::NotFound);
	}

	//! BUG 8 (cluster new-p11-24): a composite change is a project change. The
	//! composite is a field of the Track's saved <takelanes> element, so
	//! comp.select and comp.rebuild must mark the song modified the way their
	//! composite siblings comp.move_edge and comp.select_group do; both used to
	//! write it and leave Song::isModified() false, so closing the project would
	//! not offer to save the edit. A request that leaves the composite exactly as
	//! it was - the same choice painted twice, a spanless rebuild of a composite
	//! that is already well formed - changes no saved field and must not dirty a
	//! clean project, and neither may a refusal, which writes nothing.
	void aCompositeChangeMarksTheProjectModified()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 2, &clips);
		QVERIFY(track != nullptr);
		const QString id = control::trackIdOf(track);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.assign"),
			{{QStringLiteral("clip"), control::takeClipId(clips[1])},
				{QStringLiteral("lane"), 1}}).ok);
		Song* song = Engine::getSong();
		const int length = clips[0]->length().getTicks();
		QVERIFY(length > 100);
		const QJsonObject choose{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
			{QStringLiteral("end"), length}, {QStringLiteral("lane"), 1}};

		// A refusal writes nothing (the model is asked before the checkpoint), so a
		// clean project stays clean.
		QJsonObject refused = choose;
		refused.insert(QStringLiteral("lane"), 9);
		song->noteProjectSaved(QString());
		QVERIFY(!song->isModified());
		QCOMPARE(revtest::run(QStringLiteral("comp.select"), refused).errorKind,
			ControlErrorKind::NotFound);
		QVERIFY2(!song->isModified(), "a refused comp.select marked the project modified");

		// The normal path: the composite changed, so the project did.
		song->noteProjectSaved(QString());
		QVERIFY(!song->isModified());
		QVERIFY2(revtest::run(QStringLiteral("comp.select"), choose).ok,
			"comp.select on a lane the track has");
		QVERIFY2(song->isModified(), "comp.select left the project clean");

		// The same choice again paints the same segments: nothing changed.
		song->noteProjectSaved(QString());
		QVERIFY(!song->isModified());
		QVERIFY(revtest::run(QStringLiteral("comp.select"), choose).ok);
		QVERIFY2(!song->isModified(), "an unchanged comp.select marked the project modified");

		// A rebuild over a span pads the composite out to the span's end: a change.
		song->noteProjectSaved(QString());
		QVERIFY(!song->isModified());
		const ControlResult rebuilt = revtest::run(QStringLiteral("comp.rebuild"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length * 2}});
		QVERIFY2(rebuilt.ok, qPrintable(rebuilt.errorMessage));
		QCOMPARE(rebuilt.result.value(QStringLiteral("segments_after")).toInt(), 2);
		QVERIFY2(song->isModified(), "comp.rebuild left the project clean");

		// A spanless rebuild of a composite that is already well formed normalises
		// nothing, so the project stays clean.
		song->noteProjectSaved(QString());
		QVERIFY(!song->isModified());
		const ControlResult normalised = revtest::run(QStringLiteral("comp.rebuild"),
			{{QStringLiteral("track"), id}});
		QVERIFY2(normalised.ok, qPrintable(normalised.errorMessage));
		QCOMPARE(normalised.result.value(QStringLiteral("segments_before")).toInt(),
			normalised.result.value(QStringLiteral("segments_after")).toInt());
		QVERIFY2(!song->isModified(), "an idempotent comp.rebuild marked the project modified");
	}

	//! SPEC A16: a comp.* mutation is one undoable step, and control.undo takes
	//! the model - lanes, composite and all - back through the Track checkpoint.
	void aCompMutationIsUndoneByControlUndo()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 1, &clips);
		QVERIFY(track != nullptr);
		const QString id = control::trackIdOf(track);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		const int length = clips[0]->length().getTicks();

		QVERIFY(revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length}, {QStringLiteral("lane"), 1}}).ok);
		QCOMPARE(static_cast<int>(track->takeLanes().segments().size()), 1);
		QCOMPARE(track->takeLanes().segments().front().laneIndex, 1);
		REV_UNDO_OR_FAIL();
		QVERIFY(track->takeLanes().segments().empty());

		// A lane removal is one step too, including the segments it re-pointed.
		QVERIFY(revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length}, {QStringLiteral("lane"), 1}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.rebuild"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length}}).ok);
		const int before = static_cast<int>(track->takeLanes().segments().size());
		QVERIFY(revtest::run(QStringLiteral("comp.lane_remove"),
			{{QStringLiteral("track"), id}, {QStringLiteral("lane"), 1}}).ok);
		QVERIFY(!track->takeLanes().hasLane(1));
		REV_UNDO_OR_FAIL();
		QVERIFY(track->takeLanes().hasLane(1));
		QCOMPARE(static_cast<int>(track->takeLanes().segments().size()), before);
	}

	//! R3.1 + A16: the audition is monitoring state, never carried by a file or a
	//! checkpoint (TakeLane.h), so undoing a comp edit leaves it exactly as it
	//! was; an undo that takes the auditioned lane away ends it with the lane.
	void undoingACompEditKeepsTheAuditionedLane()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 2, &clips);
		QVERIFY(track != nullptr);
		const QString id = control::trackIdOf(track);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		QVERIFY(revtest::run(QStringLiteral("comp.lane_add"), {{QStringLiteral("track"), id}}).ok);
		const ControlResult audition = revtest::run(QStringLiteral("comp.audition"),
			{{QStringLiteral("track"), id}, {QStringLiteral("lane"), 1}});
		QVERIFY2(audition.ok, qPrintable(audition.errorMessage));
		QCOMPARE(track->takeLanes().auditionLane(), 1);

		const int length = clips[0]->length().getTicks();
		QVERIFY(revtest::run(QStringLiteral("comp.select"),
			{{QStringLiteral("track"), id}, {QStringLiteral("begin"), 0},
				{QStringLiteral("end"), length}, {QStringLiteral("lane"), 0}}).ok);
		QVERIFY(!track->takeLanes().segments().empty());
		REV_UNDO_OR_FAIL();
		QVERIFY(track->takeLanes().segments().empty());
		QCOMPARE(track->takeLanes().auditionLane(), 1);

		// The lane's own creation is the next step down: undoing it removes the
		// lane, so the audition that named it cannot outlive it.
		REV_UNDO_OR_FAIL();
		QVERIFY(!track->takeLanes().hasLane(1));
		QCOMPARE(track->takeLanes().auditionLane(), -1);
	}

	//! Active take choices and the play-all switch are track checkpoints with undo and redo.
	void takeChoiceAndPlayAllAreUndoable()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 2, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		QCOMPARE(model.addLane(), 0);
		QCOMPARE(model.addLane(), 1);
		clips[0]->setLaneIndex(0);
		clips[1]->setLaneIndex(1);
		const int groupId = clips[0]->id();
		clips[0]->setTakeGroupId(groupId);
		clips[1]->setTakeGroupId(groupId);
		QVERIFY(model.recordTake(groupId, 0, track->getClips()));
		QVERIFY(model.recordTake(groupId, 1, track->getClips()));
		const QString clipId = control::clipId(clips[0]->id());

		const ControlResult selected = revtest::run(QStringLiteral("comp.take_select"),
			{{QStringLiteral("clip"), clipId}, {QStringLiteral("lane"), 0}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCOMPARE(model.activeTakeLane(groupId), 0);
		QVERIFY(model.userChoseTake(groupId));
		REV_UNDO_OR_FAIL();
		QCOMPARE(model.activeTakeLane(groupId), 1);
		QVERIFY(!model.userChoseTake(groupId));
		const ControlResult choiceRedo = revtest::run(QStringLiteral("control.redo"));
		QVERIFY2(choiceRedo.ok, qPrintable(choiceRedo.errorMessage));
		QCOMPARE(model.activeTakeLane(groupId), 0);
		QVERIFY(model.userChoseTake(groupId));

		const QString trackId = control::trackIdOf(track);
		QVERIFY(revtest::run(QStringLiteral("comp.play_all_takes"),
			{{QStringLiteral("track"), trackId}, {QStringLiteral("enabled"), true}}).ok);
		QVERIFY(model.playAllTakes());
		REV_UNDO_OR_FAIL();
		QVERIFY(!model.playAllTakes());
		const ControlResult playAllRedo = revtest::run(QStringLiteral("control.redo"));
		QVERIFY2(playAllRedo.ok, qPrintable(playAllRedo.errorMessage));
		QVERIFY(model.playAllTakes());
	}

	//! Take group zero is the first real group, not the "no group" sentinel: comp.take_select
	//! chooses its lane in one undo step, while an absent lane and an ordinary clip stay refused.
	//! Regression: a `groupId <= 0` gate answered NotFound for every clip of group zero.
	void zeroIdTakeGroupIsSelectableByTheCommand()
	{
		QVector<SampleClip*> clips;
		SampleTrack* track = makeTakeTrack(m_dir.path(), 3, &clips);
		QVERIFY(track != nullptr);
		TakeLaneModel& model = track->takeLanes();
		QCOMPARE(model.addLane(), 0);
		QCOMPARE(model.addLane(), 1);
		clips[0]->setLaneIndex(0);
		clips[1]->setLaneIndex(1);
		clips[0]->setTakeGroupId(0);
		clips[1]->setTakeGroupId(0);
		QVERIFY(clips[0]->hasTakeGroup() && clips[1]->hasTakeGroup());   // group zero is a group
		QVERIFY(!clips[2]->hasTakeGroup());                              // the fixture's ordinary clip
		QVERIFY(model.recordTake(0, 0, track->getClips()));
		QVERIFY(model.recordTake(0, 1, track->getClips()));
		QCOMPARE(model.activeTakeLane(0), 1);   // the newest pass is active until chosen

		// Asked before the undo below: a track checkpoint restores the clips themselves.
		// A lane the group does not hold is refused ...
		QCOMPARE(revtest::run(QStringLiteral("comp.take_select"),
			{{QStringLiteral("clip"), control::clipId(clips[1]->id())}, {QStringLiteral("lane"), 5}}).errorKind,
			ControlErrorKind::NotFound);
		// ... and an ordinary clip, which has no group at all, is still refused.
		QCOMPARE(revtest::run(QStringLiteral("comp.take_select"),
			{{QStringLiteral("clip"), control::clipId(clips[2]->id())}, {QStringLiteral("lane"), 0}}).errorKind,
			ControlErrorKind::NotFound);

		const ControlResult selected = revtest::run(QStringLiteral("comp.take_select"),
			{{QStringLiteral("clip"), control::clipId(clips[0]->id())}, {QStringLiteral("lane"), 0}});
		QVERIFY2(selected.ok, qPrintable(selected.errorMessage));
		QCOMPARE(selected.result.value(QStringLiteral("active_lane")).toInt(), 0);
		QCOMPARE(model.activeTakeLane(0), 0);
		QVERIFY(model.userChoseTake(0));

		// The choice is one undo step, and the group is back on its newest pass.
		REV_UNDO_OR_FAIL();
		QCOMPARE(model.activeTakeLane(0), 1);
		QVERIFY(!model.userChoseTake(0));
	}

	//! The A16 contract both directions, for this group only: every comp.* id has
	//! a row, and the rows name registered commands. (The whole-registry sweep is
	//! ReversibilityContractTest; this is the same claim, local to the group, so a
	//! row that goes missing is caught by the file that owns the commands.)
	void everyCompCommandHasAContractRowOfTheRightClass()
	{
		const QStringList ids = ControlRegistry::instance()->commandIds();
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		int seen = 0;
		for (const QString& id : ids)
		{
			if (!id.startsWith(QStringLiteral("comp."))) { continue; }
			++seen;
			const control::ReversibilityEntry* entry = table.lookup(id);
			QVERIFY2(entry != nullptr, qPrintable(id + " has no A16 row"));
			QVERIFY2(!entry->reason.isEmpty(), qPrintable(id + " has an empty reason"));
			QVERIFY2(!entry->mechanism.isEmpty(), qPrintable(id + " has an empty mechanism"));
		}
		// 4 in the take half, 4 in the composite half (comp.audition, R3.1), comp.cycle (0.5.0 L03, ED-168), and
		// comp.move_edge / comp.select_group / comp.split_passes (0.5.0 W3: ED-169, ED-172, ED-167).
		QCOMPARE(seen, 14);
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(TakeLaneCompTest)
#include "TakeLaneCompTest.moc"
