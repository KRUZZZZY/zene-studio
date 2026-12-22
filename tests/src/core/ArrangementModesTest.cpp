/*
 * ArrangementModesTest.cpp - ripple, overlap and edge snapping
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

/*! ED-020/043/044 (0.5.0 L04): the arranger's editing modes - arrangement.modes round-trips; a
 *  clip moved onto another trims it away or crossfades with it; a move snaps to another clip's
 *  edge or a marker within the tolerance and nowhere else; clip.delete closes the gap in a ripple
 *  mode, one undo step; range.delete follows the ripple mode when not told.
 *  0.5.0 themes 2 and 9: with nothing chosen a dropped clip trims what it lands on; the preview lists
 *  what a drop trims and which of it is locked; a drop or a clip.move onto a locked clip is refused and
 *  changes nothing; a snap says what it snapped to; a zoom keeps its anchor where it was on screen. */

#include <QtTest>

#include <algorithm>
#include <limits>

#include <QTemporaryDir>

#include "ArrangementEdits.h"
#include "Clip.h"
#include "ClipEdits.h"
#include "ControlRegistry.h"
#include "ConfigManager.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "ProjectMarkers.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

constexpr tick_t Bar = 192;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QList<QPair<int, int>> spans(Track* track)
{
	QList<QPair<int, int>> out;
	for (Clip* clip : track->getClips()) { out.append({clip->startPosition().getTicks(), clip->endPosition().getTicks()}); }
	std::sort(out.begin(), out.end());
	return out;
}

Clip* clipAt(Track* track, tick_t start, tick_t length)
{
	Clip* clip = track->createClip(TimePos(start));
	clip->changeLength(TimePos(length));
	clip->setAutoResize(false);
	return clip;
}

//! Saves the current session as the project the audition tests switch to; empty when it could not be saved.
QString savedProject(QTemporaryDir& dir)
{
	const QString project = dir.filePath(QStringLiteral("auditioned.mmp"));
	return Engine::getSong()->saveProjectFile(project) ? project : QString();
}

} // namespace

class ArrangementModesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}, {QStringLiteral("overlap"), QStringLiteral("free")}});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Review W2a-1 #8: the modes go back to the defaults after every case, a failing one included.
	void cleanup()
	{
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")},
			{QStringLiteral("overlap"), QStringLiteral("free")}, {QStringLiteral("snap_to_edges"), true}});
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
	}

	void theModesRoundTrip()
	{
		const ControlResult set = run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("all")},
			{QStringLiteral("overlap"), QStringLiteral("crossfade")}, {QStringLiteral("snap_to_edges"), false}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(arrangement::modes().ripple, arrangement::Ripple::All);
		QCOMPARE(arrangement::modes().overlap, arrangement::Overlap::Crossfade);
		QVERIFY(!arrangement::modes().snapToEdges);
		QCOMPARE(run(QStringLiteral("arrangement.modes")).result.value(QStringLiteral("ripple")).toString(), QStringLiteral("all"));
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}, {QStringLiteral("overlap"), QStringLiteral("free")},
			{QStringLiteral("snap_to_edges"), true}});
	}

	void aClipDroppedOnAnotherTrimsOrCrossfadesIt()
	{
		Clip* under = clipAt(m_track, 0, 2 * Bar);
		Clip* moved = clipAt(m_track, Bar, 2 * Bar);
		QCOMPARE(arrangement::applyOverlap(moved, arrangement::Overlap::Trim), 1);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 3 * Bar}}));

		// The trim kept the left part in the original clip object: lengthen it back over the moved clip.
		under->changeLength(TimePos(Bar + 48));  // overlap the moved clip by 48 ticks
		QCOMPARE(arrangement::applyOverlap(moved, arrangement::Overlap::Crossfade), 1);
		QCOMPARE(under->clipEdits().fadeOutTicks, 48);
		QCOMPARE(moved->clipEdits().fadeInTicks, 48);
	}

	//! A crossfade is as long as the clips' SHARED span: when the later clip is wholly inside the
	//! earlier one, the overlap stops at the later clip's end, not at the earlier one's.
	//! Owner ruling 2026-10-09 (docs/m0-design/decisions-r3-clips.md section 2): the default crossfade
	//! only clamps to the edge fades - the outer clip gets no offset fade and no V.
	void aCrossfadeIntoAContainedClipStopsAtItsEnd()
	{
		Clip* earlier = clipAt(m_track, 0, 100);          // [0, 100)
		Clip* later = clipAt(m_track, 20, 20);            // [20, 40), wholly inside it
		QCOMPARE(arrangement::applyOverlap(later, arrangement::Overlap::Crossfade), 1);
		// The shared span is [20, 40) - 20 ticks, not the earlier clip's remaining 80.
		QCOMPARE(earlier->clipEdits().fadeOutTicks, 20);
		QCOMPARE(later->clipEdits().fadeInTicks, 20);
		// Clamped edge fades only: nothing is written at the outer clip's start or at an offset, and the
		// inner clip keeps no fade-out.
		QCOMPARE(earlier->clipEdits().fadeInTicks, 0);
		QCOMPARE(earlier->clipEdits().fadeInOffsetTicks, 0);
		QCOMPARE(earlier->clipEdits().fadeOutOffsetTicks, 0);
		QVERIFY(!earlier->clipEdits().fadeOffsetGap);
		QCOMPARE(later->clipEdits().fadeOutTicks, 0);
	}

	//! A clip moved across several clips crossfades with every one of them, and its own fades cover its
	//! LONGEST overlap on each side - not whichever overlap happened to be processed last.
	void aClipMovedAcrossSeveralClipsCrossfadesWithAllOfThem()
	{
		Clip* a = clipAt(m_track, 0, 300);                // [0, 300): overlaps the moved clip by 100 at its start
		Clip* b = clipAt(m_track, 0, 250);                // [0, 250): overlaps it by 50 at its start
		Clip* c = clipAt(m_track, 450, 350);              // [450, 800): overlaps it by 150 at its end
		Clip* d = clipAt(m_track, 550, 350);              // [550, 900): overlaps it by 50 at its end
		Clip* moved = clipAt(m_track, 200, 400);          // [200, 600)
		QCOMPARE(arrangement::applyOverlap(moved, arrangement::Overlap::Crossfade), 4);
		QCOMPARE(moved->clipEdits().fadeInTicks, 100);
		QCOMPARE(moved->clipEdits().fadeOutTicks, 150);
		QCOMPARE(a->clipEdits().fadeOutTicks, 100);
		QCOMPARE(b->clipEdits().fadeOutTicks, 50);
		QCOMPARE(c->clipEdits().fadeInTicks, 150);
		QCOMPARE(d->clipEdits().fadeInTicks, 50);
	}

	//! The V shape on a contained pair is still available, but only explicitly (Alt at drop, or mode "container"):
	//! the outer clip ducks under the inner one over its authored fade-in and comes back over its fade-out.
	void anExplicitContainerCrossfadeStillMakesTheV()
	{
		Clip* earlier = clipAt(m_track, 0, 100);          // [0, 100)
		Clip* later = clipAt(m_track, 20, 20);            // [20, 40), wholly inside it
		ClipEdits authored = later->clipEdits();
		authored.fadeInTicks = 10;
		authored.fadeOutTicks = 10;
		later->setClipEdits(authored);
		QString why;
		QCOMPARE(arrangement::applyOverlap(later, arrangement::Overlap::Crossfade, &why, true), 1);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QCOMPARE(earlier->clipEdits().fadeOutTicks, 10);
		QCOMPARE(earlier->clipEdits().fadeInTicks, 10);
		// The offsets place the ramps at the inner clip's edges: down over [20, 30), up over [30, 40).
		QCOMPARE(earlier->clipEdits().fadeOutOffsetTicks, 100 - (20 + 10));
		QCOMPARE(earlier->clipEdits().fadeInOffsetTicks, 40 - 10 - 0);
		QCOMPARE(later->clipEdits().fadeInTicks, 10);
		QCOMPARE(later->clipEdits().fadeOutTicks, 10);
	}

	//! Rendered envelope of the contained clip: its fade-in must ramp across its own length and reach full gain
	//! at its last frame. Ticks stand in for frames here - the ramps are ratios, so the unit cancels.
	void aCrossfadeIntoAContainedClipRendersAFadeInThatReachesFullGain()
	{
		clipAt(m_track, 0, 100);                          // [0, 100), the earlier clip
		Clip* later = clipAt(m_track, 20, 20);            // [20, 40), wholly inside it
		QCOMPARE(arrangement::applyOverlap(later, arrangement::Overlap::Crossfade), 1);
		const ClipEdits in = later->clipEdits();
		const auto frames = static_cast<f_cnt_t>(later->length().getTicks());
		const auto gainAt = [&](f_cnt_t frame) {
			return clipFadeGainAt(frame, frames, static_cast<f_cnt_t>(in.fadeInTicks), 0, in.fadeInShape, in.fadeOutShape);
		};
		QCOMPARE(gainAt(0), 0.0f);
		float previous = -1.0f;
		for (f_cnt_t frame = 0; frame < frames; ++frame)
		{
			const float gain = gainAt(frame);
			QVERIFY(gain >= previous);  // monotonic across the whole clip
			previous = gain;
		}
		// Full gain is reached within one frame of the clip's end, not 60 frames past it.
		QVERIFY(gainAt(frames - 1) > 0.99f);
	}

	//! The rendered consequence of the owner ruling (docs/m0-design/decisions-r3-clips.md section 2): the default
	//! crossfade clamps both ramps to the shared span but writes EDGE fades only, so the outer clip stays at unity
	//! under the contained clip - [20, 40) is not ducked and its ramp stays at its own end, [80, 100). The explicit
	//! container gesture is the one that ducks it. Ticks stand in for frames: the ramps are ratios.
	void theDefaultCrossfadeDoesNotDuckTheOuterClipUnderTheContainedClip()
	{
		Clip* earlier = clipAt(m_track, 0, 100);          // [0, 100)
		Clip* later = clipAt(m_track, 20, 20);            // [20, 40), wholly inside it
		QCOMPARE(arrangement::applyOverlap(later, arrangement::Overlap::Crossfade), 1);
		const auto outerGain = [&](f_cnt_t frame) {
			const ClipEdits outer = earlier->clipEdits();
			return clipFadeGainAt(frame, static_cast<f_cnt_t>(earlier->length().getTicks()),
				static_cast<f_cnt_t>(outer.fadeInTicks), static_cast<f_cnt_t>(outer.fadeOutTicks),
				outer.fadeInShape, outer.fadeOutShape, static_cast<f_cnt_t>(outer.fadeInOffsetTicks),
				static_cast<f_cnt_t>(outer.fadeOutOffsetTicks), outer.fadeOffsetGap);
		};
		for (f_cnt_t frame = 20; frame < 40; ++frame) { QCOMPARE(outerGain(frame), 1.0f); }
		// The clamped ramp is the outer clip's own edge fade: full a tick before it, silent at its last frame.
		QVERIFY(outerGain(79) > 0.999f);
		QVERIFY(outerGain(99) < 0.1f);

		// The explicit gesture ducks it instead: down over [20, 30), back up over [30, 40).
		later->setClipEdits(ClipEdits());
		ClipEdits authored = later->clipEdits();
		authored.fadeInTicks = 10;
		authored.fadeOutTicks = 10;
		later->setClipEdits(authored);
		QString why;
		QCOMPARE(arrangement::applyOverlap(later, arrangement::Overlap::Crossfade, &why, true), 1);
		QVERIFY2(why.isEmpty(), qPrintable(why));
		QVERIFY(outerGain(20) > 0.999f);
		QVERIFY(outerGain(25) < 0.75f);   // sin(pi/4) in the middle of the ramp down
		QVERIFY(outerGain(30) < 0.01f);   // silent under the contained clip's midpoint...
		QVERIFY(outerGain(39) > 0.9f);    // ...and back up by its end
	}

	void aMoveSnapsToAnEdgeOrAMarkerOnlyWhenClose()
	{
		Clip* other = clipAt(m_track, 0, Bar);
		ProjectMarkers::instance().add(400, QStringLiteral("snap"), QString());
		QCOMPARE(arrangement::snapToEdges(190, 100, nullptr, 10), Bar);       // its start lands on the clip's end
		QCOMPARE(arrangement::snapToEdges(305, 100, nullptr, 10), 300);       // its end lands on the marker
		QCOMPARE(arrangement::snapToEdges(250, 100, nullptr, 10), 250);       // nothing near
		QCOMPARE(arrangement::snapToEdges(190, 100, other, 10), 190);         // its own edges do not count
	}

	//! A tolerance at the very top of tick_t still snaps: measuring the distance must not wrap.
	void aMaximumToleranceStillSnaps()
	{
		clipAt(m_track, 0, Bar);
		const tick_t widest = std::numeric_limits<tick_t>::max();
		QCOMPARE(arrangement::snapToEdges(190, 100, nullptr, widest), Bar);
		// A candidate far above the proposed start (the difference overflows a 32-bit tick) is not a match.
		QCOMPARE(arrangement::snapToEdges(-1000, 100, nullptr, 10), -1000);
	}

	void deleteClosesTheGapInARippleModeAsOneStep()
	{
		clipAt(m_track, 0, Bar);
		Clip* middle = clipAt(m_track, Bar, Bar);
		clipAt(m_track, 2 * Bar, Bar);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("track")}}).ok);
		QVERIFY(run(QStringLiteral("clip.delete"), {{QStringLiteral("clip"), control::clipIdOf(middle)}}).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}, {2 * Bar, 3 * Bar}}));

		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), Bar}, {QStringLiteral("end"), 2 * Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);
		QVERIFY(run(QStringLiteral("range.delete")).ok);  // no 'ripple': the mode says close the gap
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}}));
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}});
	}

	//! A ripple shift whose sum runs past the top of tick_t lands on the last tick the clip's length fits in:
	//! the sum is taken in 64 bits, so 3 + (top - 1) cannot wrap to a negative tick - which the clamp at 0
	//! then turned into a jump back to the song's start.
	void aRippleShiftPastTheTopOfTheTickRangeStopsThere()
	{
		const tick_t top = std::numeric_limits<tick_t>::max();
		Clip* moved = clipAt(m_track, 1, 1);
		Clip* oneTick = clipAt(m_track, 3, 1);
		Clip* twoTicks = clipAt(m_track, Bar, 2);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("track")}}).ok);
		QCOMPARE(arrangement::rippleShift(m_track, 1, 0, moved), 0);  // no distance, nothing to shift
		QCOMPARE(arrangement::rippleShift(m_track, 1, top - 1, moved), 2);
		QCOMPARE(moved->startPosition().getTicks(), 1);              // the kept clip stays where it was
		QCOMPARE(oneTick->startPosition().getTicks(), top - 1);      // its one tick ends exactly at the top
		QCOMPARE(oneTick->endPosition().getTicks(), top);
		QCOMPARE(twoTicks->startPosition().getTicks(), top - 2);     // two ticks long: two ticks lower
		QCOMPARE(twoTicks->endPosition().getTicks(), top);
		// With the mode off the shift does not run at all: the clamp is not what is holding the clips still.
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("ripple"), QStringLiteral("off")}}).ok);
		QCOMPARE(arrangement::rippleShift(m_track, 0, top - 1), 0);
		QCOMPARE(oneTick->startPosition().getTicks(), top - 1);
	}

	//! The track-wide shift a delete's ripple closes the gap with (shiftClipsFrom) takes the same sum, so it
	//! stops inside the range too; a shift that stays inside it is unchanged.
	void aTrackWideShiftPastTheTopOfTheTickRangeStopsThere()
	{
		const tick_t top = std::numeric_limits<tick_t>::max();
		Clip* nearTop = clipAt(m_track, 3, 2);
		QCOMPARE(arrangement::shiftClipsFrom(m_track, 0, top - 1), 1);
		QCOMPARE(nearTop->startPosition().getTicks(), top - 2);
		QCOMPARE(nearTop->endPosition().getTicks(), top);
		QCOMPARE(arrangement::shiftClipsFrom(m_track, 0, -2), 1);   // in range: exactly start + delta
		QCOMPARE(nearTop->startPosition().getTicks(), top - 4);
	}

	void aCommandMoveTrimsUnderTheOverlapModeAndUndoesAsOne()
	{
		clipAt(m_track, 0, 2 * Bar);
		Clip* moved = clipAt(m_track, 4 * Bar, Bar);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("trim")}}).ok);
		QVERIFY(run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), control::clipIdOf(moved)}, {QStringLiteral("position"), Bar / 2}}).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar / 2}, {Bar / 2, Bar + Bar / 2}, {Bar + Bar / 2, 2 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 2 * Bar}, {4 * Bar, 5 * Bar}}));
		run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("free")}});
	}

	//! The destination end is summed in 64 bits: a clip longer than the tick range cannot be moved to a
	//! position its end would wrap from, which would hide the clips it lands on from the overlap mode and
	//! hand a wrapped start to a ripple. The position is schema-bounded, a clip's length is not -
	//! MidiClip::loadSettings reads `len` with toInt() and does not bound it (src/tracks/MidiClip.cpp:553).
	void aMoveWhoseDestinationEndWrapsTheTickRangeIsRefused()
	{
		Clip* moved = clipAt(m_track, 0, 4 * Bar);
		moved->changeLength(TimePos(std::numeric_limits<tick_t>::max()));
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("trim")}}).ok);
		const int depth = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
		const ControlResult refused = run(QStringLiteral("clip.move"),
			{{QStringLiteral("clip"), control::clipIdOf(moved)}, {QStringLiteral("position"), Bar}});
		QVERIFY2(!refused.ok, "a move whose destination end wraps the tick range was applied");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(moved->startPosition().getTicks(), 0);
		QCOMPARE(moved->length().getTicks(), std::numeric_limits<tick_t>::max());
		QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);

		// An end exactly on the largest tick is representable, so the same clip is moved onto it.
		moved->changeLength(TimePos(std::numeric_limits<tick_t>::max() - Bar));
		const ControlResult taken = run(QStringLiteral("clip.move"),
			{{QStringLiteral("clip"), control::clipIdOf(moved)}, {QStringLiteral("position"), Bar}});
		QVERIFY2(taken.ok, qPrintable(taken.errorMessage));
		QCOMPARE(moved->startPosition().getTicks(), Bar);
	}

	//! ED-009: an audition silences the other tracks while it lasts and puts everything back -
	//! without a single undo step.
	void anAuditionSilencesTheOthersAndRestoresEverything()
	{
		Track* other = Track::create(Track::Type::Instrument, Engine::getSong());
		Track* alreadyMuted = Track::create(Track::Type::Instrument, Engine::getSong());
		alreadyMuted->setMuted(true);
		const int depth = run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
		const ControlResult started = run(QStringLiteral("transport.audition_start"),
			{{QStringLiteral("position"), Bar}, {QStringLiteral("track"), control::trackIdOf(m_track)}});
		QVERIFY2(started.ok, qPrintable(started.errorMessage));
		QVERIFY(other->isMuted());
		QVERIFY(!m_track->isMuted());
		QVERIFY(run(QStringLiteral("transport.audition_stop")).ok);
		QVERIFY(!other->isMuted());
		QVERIFY2(alreadyMuted->isMuted(), "a track muted before the audition came back unmuted");
		QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(), depth);
	}

	//! BUG 15: an audition belongs to the project it started in. A load replaces the document - the tracks
	//! it silenced go with it and its saved play position describes a timeline that no longer exists - so
	//! the stop that follows must leave the new project's transport alone rather than move it back to the
	//! displaced project's position.
	void anAuditionDoesNotMoveTheProjectThatReplacedIt()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = savedProject(dir);
		QVERIFY2(!project.isEmpty(), "the project the auditioned session is saved as could not be written");
		// The position the audition starts from: the one it puts back, in ITS OWN project.
		Engine::getSong()->setPlayPos(96, Song::PlayMode::None);
		Engine::getSong()->setPlayPos(96, Song::PlayMode::Song);
		const ControlResult started = run(QStringLiteral("transport.audition_start"),
			{{QStringLiteral("position"), Bar}, {QStringLiteral("track"), control::trackIdOf(m_track)}});
		QVERIFY2(started.ok, qPrintable(started.errorMessage));

		const ControlResult opened = run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}});
		QVERIFY2(opened.ok, qPrintable(opened.errorMessage));

		// The project that replaced the auditioned one, stopped at its own start: where the finding's stop lands.
		Song* loaded = Engine::getSong();
		loaded->setPlayPos(0, Song::PlayMode::None);
		loaded->setPlayPos(0, Song::PlayMode::Song);
		const ControlResult stopped = run(QStringLiteral("transport.audition_stop"));
		QVERIFY2(stopped.ok, qPrintable(stopped.errorMessage));
		QCOMPARE(loaded->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{0});
		QVERIFY2(!loaded->isPlaying(), "ending the displaced audition restarted the transport of the project that replaced it");
	}

	//! BUG 15, the other half: the audition that follows a switch belongs to the NEW project, so it puts
	//! back that project's own position - the saved identity is taken at every start, not once.
	void anAuditionAfterASwitchIsItsOwn()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = savedProject(dir);
		QVERIFY2(!project.isEmpty(), "the project the session is switched to could not be written");
		QVERIFY2(run(QStringLiteral("project.open"), {{QStringLiteral("path"), project}}).ok, "the project could not be opened");
		Song* song = Engine::getSong();
		QVERIFY(!song->tracks().empty());
		song->setPlayPos(48, Song::PlayMode::None);
		song->setPlayPos(48, Song::PlayMode::Song);
		const ControlResult started = run(QStringLiteral("transport.audition_start"),
			{{QStringLiteral("position"), Bar}, {QStringLiteral("track"), control::trackIdOf(song->tracks().front())}});
		QVERIFY2(started.ok, qPrintable(started.errorMessage));
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), Bar);
		QVERIFY2(run(QStringLiteral("transport.audition_stop")).ok, "the audition in the new project did not end");
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), tick_t{48});
		// The other replacement route: File > New goes through the same clearProject() identity change, so
		// the guard covers it without a second mechanism.
		const quint64 auditioned = song->documentIdentity();
		QVERIFY2(run(QStringLiteral("project.new")).ok, "the new project could not be created");
		QVERIFY2(Engine::getSong()->documentIdentity() != auditioned, "project.new kept the displaced document's identity");
	}

	//! Theme 2, the owner's decision: a dragged clip trims what it lands on unless told otherwise.
	void withNothingChosenADropTrims()
	{
		ConfigManager::inst()->deleteValue(QStringLiteral("arrangement"), QStringLiteral("overlap"));
		QCOMPARE(arrangement::modes().overlap, arrangement::Overlap::Trim);
		QCOMPARE(run(QStringLiteral("arrangement.modes")).result.value(QStringLiteral("overlap")).toString(), QStringLiteral("trim"));
	}

	//! Theme 2: the preview's list is what a drop changes - the part of each clip under the span - and a
	//! locked clip is marked, and left alone by the trim.
	void theOverlapPreviewListsWhatADropTrims()
	{
		Clip* left = clipAt(m_track, 0, 2 * Bar);
		Clip* right = clipAt(m_track, 3 * Bar, 2 * Bar);
		Clip* moved = clipAt(m_track, 8 * Bar, 2 * Bar);
		const QVector<arrangement::OverlapEffect> effects = arrangement::overlapEffects(moved, Bar, 4 * Bar);
		QCOMPARE(effects.size(), 2);
		QCOMPARE(effects.at(0).clip, left);
		QCOMPARE(effects.at(0).from, Bar);
		QCOMPARE(effects.at(0).to, 2 * Bar);
		QCOMPARE(effects.at(1).clip, right);
		QCOMPARE(effects.at(1).from, 3 * Bar);
		QCOMPARE(effects.at(1).to, 4 * Bar);
		QVERIFY(!effects.at(0).locked);

		EditLocks::instance().setClipLocked(right->id(), true);
		QVERIFY(arrangement::overlapEffects(moved, Bar, 4 * Bar).at(1).locked);
		QCOMPARE(arrangement::lockedUnder(moved, Bar, 4 * Bar, arrangement::Overlap::Trim), right);
		QCOMPARE(arrangement::lockedUnder(moved, Bar, 4 * Bar, arrangement::Overlap::Free), nullptr);  // free changes nothing
		QCOMPARE(arrangement::lockedUnder(moved, 0, Bar, arrangement::Overlap::Trim), nullptr);
		moved->changeLength(TimePos(3 * Bar));
		moved->movePosition(TimePos(Bar));  // now over both: the unlocked one is trimmed, the locked one is not touched
		QCOMPARE(arrangement::applyOverlap(moved, arrangement::Overlap::Trim), 1);
		QCOMPARE(left->length().getTicks(), Bar);
		QCOMPARE(right->startPosition().getTicks(), 3 * Bar);
		QCOMPARE(right->length().getTicks(), 2 * Bar);
		EditLocks::instance().clear();
	}

	//! Theme 2: a drop onto a locked clip goes back where it came from, and nothing else moves.
	void aDropOntoALockedClipIsRefused()
	{
		Clip* locked = clipAt(m_track, 0, 2 * Bar);
		Clip* moved = clipAt(m_track, 4 * Bar, Bar);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("trim")}}).ok);
		EditLocks::instance().setClipLocked(locked->id(), true);
		moved->movePosition(TimePos(Bar));  // what the drag did
		QVERIFY(!arrangement::afterUserMove(moved, 4 * Bar));
		QCOMPARE(moved->startPosition().getTicks(), 4 * Bar);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 2 * Bar}, {4 * Bar, 5 * Bar}}));

		// Onto empty time the same drop is taken.
		moved->movePosition(TimePos(6 * Bar));
		QVERIFY(arrangement::afterUserMove(moved, 4 * Bar));
		QCOMPARE(moved->startPosition().getTicks(), 6 * Bar);
		EditLocks::instance().clear();
	}

	//! Theme 2: the control surface refuses the same move, typed and with the reason, and changes nothing.
	void aCommandMoveOntoALockedClipIsRefused()
	{
		Clip* locked = clipAt(m_track, 0, 2 * Bar);
		Clip* moved = clipAt(m_track, 4 * Bar, Bar);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("trim")}}).ok);
		QVERIFY(run(QStringLiteral("clip.set_locked"), {{QStringLiteral("clip"), control::clipIdOf(locked)}}).ok);
		const ControlResult refused = run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), control::clipIdOf(moved)}, {QStringLiteral("position"), Bar}});
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(control::clipIdOf(locked)), qPrintable(refused.errorMessage));
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 2 * Bar}, {4 * Bar, 5 * Bar}}));
		// With clips free to overlap, the move trims nothing, so the lock has nothing to refuse.
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("overlap"), QStringLiteral("free")}}).ok);
		QVERIFY(run(QStringLiteral("clip.move"), {{QStringLiteral("clip"), control::clipIdOf(moved)}, {QStringLiteral("position"), Bar}}).ok);
		QCOMPARE(locked->length().getTicks(), 2 * Bar);
		EditLocks::instance().clear();
	}

	//! Theme 2: the snap line's source - which edge or marker won, where the line goes, what it says.
	void aSnapSaysWhatItSnappedTo()
	{
		clipAt(m_track, 0, Bar);
		ProjectMarkers::instance().add(400, QStringLiteral("Drop"), QString());
		const arrangement::SnapHit edge = arrangement::snapToEdgesHit(190, 100, nullptr, 10);
		QCOMPARE(edge.kind, arrangement::SnapHit::Kind::ClipEdge);
		QCOMPARE(edge.start, Bar);
		QCOMPARE(edge.line, Bar);
		const arrangement::SnapHit marker = arrangement::snapToEdgesHit(305, 100, nullptr, 10);
		QCOMPARE(marker.kind, arrangement::SnapHit::Kind::Marker);
		QCOMPARE(marker.start, 300);
		QCOMPARE(marker.line, 400);  // the clip's END landed on the marker: the line is drawn there
		QCOMPARE(marker.label, QStringLiteral("Marker: Drop"));
		QCOMPARE(arrangement::snapToEdgesHit(250, 100, nullptr, 10).kind, arrangement::SnapHit::Kind::None);
		ProjectMarkers::instance().clear();
	}

	//! Theme 9: a zoom keeps its anchor at the same place on screen, centres one that was off it, and never
	//! scrolls before the song's start.
	void aZoomKeepsItsAnchorInPlace()
	{
		// 1000 px at 100 px a bar shows ten bars; the anchor halfway across stays halfway across at 200 px.
		QCOMPARE(arrangement::anchoredViewStart(0, 1000, 100.0, 200.0, 5 * Bar), 5 * Bar - 5 * Bar / 2);
		// The left edge as the anchor keeps the left edge (the zoom before 0.5.0).
		QCOMPARE(arrangement::anchoredViewStart(3 * Bar, 1000, 100.0, 50.0, 3 * Bar), 3 * Bar);
		// Off screen before: into the middle of the new view.
		QCOMPARE(arrangement::anchoredViewStart(0, 1000, 100.0, 100.0, 40 * Bar), 40 * Bar - 5 * Bar);
		// Zooming out around an anchor near the start does not go before tick 0.
		QCOMPARE(arrangement::anchoredViewStart(0, 1000, 100.0, 10.0, Bar), 0);
	}

private:
	Track* m_track = nullptr;
};

QTEST_MAIN(ArrangementModesTest)
#include "ArrangementModesTest.moc"
