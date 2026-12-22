/*
 * RangeEditsTest.cpp - the time range and the edits over it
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

/*! ED-011/012 (0.5.0 L04): range.* over a real track - split at the edges, delete with and
 *  without ripple, crop, insert time, copy/paste, duplicate - each ONE undo step that puts every
 *  clip back; no range, nothing copied: refused, typed. */

#include <QtTest>

#include <QTemporaryDir>

#include <algorithm>
#include <memory>
#include <vector>

#include "ArrangementEdits.h"
#include "AudioEngine.h"
#include "Clip.h"
#include "MidiClip.h"
#include "ProjectJournal.h"
#include "ProvenanceSection.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "EditLocks.h"
#include "Engine.h"
#include "Song.h"
#include "TakeLane.h"
#include "Track.h"

using namespace lmms;

namespace
{

constexpr tick_t Bar = 192;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The track's clips as (start, end) pairs, in time order.
QList<QPair<int, int>> spans(Track* track)
{
	QList<QPair<int, int>> out;
	for (Clip* clip : track->getClips()) { out.append({clip->startPosition().getTicks(), clip->endPosition().getTicks()}); }
	std::sort(out.begin(), out.end());
	return out;
}

//! A sample clip over one second of real audio at 44.1 kHz: the warp arithmetic scales a RATE, so a
//! clip with no source rate could not tell a tempo leader from a project follower.
SampleClip* sampleClipWithSound(SampleTrack* track)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
	if (clip == nullptr) { return nullptr; }
	std::vector<SampleFrame> frames(44100, SampleFrame(0.0f, 0.0f));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(frames.data(), frames.size(), 44100));
	clip->changeLength(TimePos(Bar));
	return clip;
}

//! A sample track with \a count clips of \a length ticks laid end to end from \a at, each playing
//! \a level. clip.consolidate renders the clips' own audio, so they need a real sample buffer.
SampleTrack* sampleTrackWith(tick_t at, int count, tick_t length, float level)
{
	auto* track = new SampleTrack(Engine::getSong());
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	const auto frames = static_cast<std::size_t>(Engine::framesPerTick(rate) * length);
	for (int i = 0; i < count; ++i)
	{
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(at + i * length)));
		if (clip == nullptr) { return nullptr; }
		const std::vector<SampleFrame> data(frames, SampleFrame(level, level));
		clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
		clip->movePosition(TimePos(at + i * length));
		clip->setAutoResize(false);
	}
	return track;
}

//! Selects [\a start, \a end) over exactly \a tracks - the argument range.consolidate works from.
bool selectRangeOver(const QVector<Track*>& tracks, tick_t start, tick_t end)
{
	QJsonArray ids;
	for (Track* track : tracks) { ids.append(control::trackIdOf(track)); }
	return run(QStringLiteral("range.set"), {{QStringLiteral("start"), start}, {QStringLiteral("end"), end},
		{QStringLiteral("tracks"), ids}}).ok;
}

} // namespace

class RangeEditsTest : public QObject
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
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The arranger's modes go back after every case, a failing one included.
	void cleanup()
	{
		arrangement::setModes(m_modes);
	}

	void init()
	{
		m_modes = arrangement::modes();
		Engine::getSong()->clearProject();
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* clip = m_track->createClip(TimePos(0));
		clip->changeLength(TimePos(3 * Bar));
		clip->setAutoResize(false);
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), Bar}, {QStringLiteral("end"), 2 * Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);
	}

	void splitAtTheEdgesIsOneUndoStep()
	{
		QVERIFY(run(QStringLiteral("range.split")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}, {2 * Bar, 3 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
	}

	void deleteWithAndWithoutRipple()
	{
		QVERIFY(run(QStringLiteral("range.delete")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {2 * Bar, 3 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(run(QStringLiteral("range.delete"), {{QStringLiteral("ripple"), true}}).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
	}

	//! Review: a range whose track is removed covers no track any more (its stored id matches none).
	//! With ripple 'all' its delete used to shift every other track left although it cut nothing.
	void rippleAllOverANoTrackRangeShiftsNothing()
	{
		Track* other = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* clip = other->createClip(TimePos(3 * Bar));
		clip->changeLength(TimePos(Bar));
		clip->setAutoResize(false);
		arrangement::Modes ripple = arrangement::modes();
		ripple.ripple = arrangement::Ripple::All;
		arrangement::setModes(ripple);
		QVERIFY(run(QStringLiteral("track.remove"), {{QStringLiteral("track"), control::trackIdOf(m_track)}}).ok);
		const ControlResult deleted = run(QStringLiteral("range.delete"));
		QVERIFY2(deleted.ok, qPrintable(deleted.errorMessage));
		QCOMPARE(deleted.result.value(QStringLiteral("removed")).toInt(), 0);
		QCOMPARE(spans(other), (QList<QPair<int, int>>{{3 * Bar, 4 * Bar}}));
	}

	//! Cluster 2068: with ripple 'all' the covered tracks and the rippled others are ONE checkpoint, so a
	//! single control.undo puts both back (it used to restore only the others, leaving the cut gone).
	void rippleAllDeleteIsOneUndoStep()
	{
		Track* other = Track::create(Track::Type::Instrument, Engine::getSong());
		Clip* clip = other->createClip(TimePos(3 * Bar));
		clip->changeLength(TimePos(Bar));
		clip->setAutoResize(false);
		arrangement::Modes ripple = arrangement::modes();
		ripple.ripple = arrangement::Ripple::All;
		arrangement::setModes(ripple);
		QVERIFY(run(QStringLiteral("range.delete")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}}));
		QCOMPARE(spans(other), (QList<QPair<int, int>>{{2 * Bar, 3 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
		QCOMPARE(spans(other), (QList<QPair<int, int>>{{3 * Bar, 4 * Bar}}));
	}

	void cropAndInsertTime()
	{
		QVERIFY(run(QStringLiteral("range.crop")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{Bar, 2 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(run(QStringLiteral("range.insert_time")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {2 * Bar, 4 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
	}

	void copyPasteAndDuplicate()
	{
		// Nothing has been copied yet in this process: paste is refused, typed.
		QCOMPARE(run(QStringLiteral("range.paste")).errorKind, ControlErrorKind::Refused);
		QVERIFY(run(QStringLiteral("range.split")).ok);
		const ControlResult copied = run(QStringLiteral("range.copy"));
		QCOMPARE(copied.result.value(QStringLiteral("copied")).toInt(), 1);
		QVERIFY(run(QStringLiteral("range.paste"), {{QStringLiteral("position"), 3 * Bar}}).ok);
		QCOMPARE(spans(m_track).last(), (QPair<int, int>{3 * Bar, 4 * Bar}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track).size(), 3);
		QVERIFY(run(QStringLiteral("range.duplicate")).ok);
		QCOMPARE(run(QStringLiteral("range.get")).result.value(QStringLiteral("start")).toInt(), 2 * Bar);
	}

	//! A range-pasted take clip becomes an ordinary clip instead of retaining a
	//! group id whose active-lane mirror is not rebound.
	void rangePasteDetachesCopiedTakeGroup()
	{
		Clip* source = m_track->getClips().front();
		TakeLaneModel& model = m_track->takeLanes();
		QCOMPARE(model.addLane(), 0);
		const int groupId = source->id();
		source->setTakeGroupId(groupId);
		QVERIFY(model.recordTake(groupId, 0, m_track->getClips()));
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0},
			{QStringLiteral("end"), 3 * Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);

		const ControlResult copied = run(QStringLiteral("range.copy"));
		QVERIFY2(copied.ok, qPrintable(copied.errorMessage));
		QCOMPARE(copied.result.value(QStringLiteral("copied")).toInt(), 1);
		QVERIFY(run(QStringLiteral("range.paste"), {{QStringLiteral("position"), 4 * Bar}}).ok);

		Clip* pasted = nullptr;
		for (Clip* candidate : m_track->getClips())
		{
			if (candidate != source) { pasted = candidate; break; }
		}
		QVERIFY(pasted != nullptr);
		QCOMPARE(source->takeGroupId(), groupId);
		QCOMPARE(pasted->takeGroupId(), 0);
		QCOMPARE(pasted->laneIndex(), 0);
		QCOMPARE(pasted->activeTakeLane(), -1);
	}

	//! Luna cluster 2910: a duplicate refused for a locked track must not replace the clipboard
	//! copied earlier - duplicate copies into the clipboard before the lock check, so without
	//! preserving it the refused call silently swaps in the refused range's clips.
	void refusedDuplicateKeepsTheClipboard()
	{
		QVERIFY(run(QStringLiteral("range.split")).ok);
		QCOMPARE(run(QStringLiteral("range.copy")).result.value(QStringLiteral("copied")).toInt(), 1);
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 3 * Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);
		EditLocks::instance().setTrackLocked(m_track->id(), true);
		const ControlResult refused = run(QStringLiteral("range.duplicate"));
		EditLocks::instance().setTrackLocked(m_track->id(), false);
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QCOMPARE(run(QStringLiteral("range.get")).result.value(QStringLiteral("clipboard")).toInt(), 1);
		QVERIFY(run(QStringLiteral("range.paste"), {{QStringLiteral("position"), 5 * Bar}}).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {Bar, 2 * Bar}, {2 * Bar, 3 * Bar}, {5 * Bar, 6 * Bar}}));
	}

	void withoutARangeTheEditsAreRefused()
	{
		QVERIFY(run(QStringLiteral("range.clear")).ok);
		QCOMPARE(run(QStringLiteral("range.delete")).errorKind, ControlErrorKind::Refused);
		QCOMPARE(run(QStringLiteral("range.copy")).errorKind, ControlErrorKind::Refused);
	}

	//! range.set orders its ends and an empty range is no range, so insert_time's default length (the
	//! range's length) is never negative: an inverted range.set is read as the ordered one, and an empty one is refused.
	void insertTimeDefaultLengthIsNeverNegative()
	{
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), 2 * Bar}, {QStringLiteral("end"), Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);
		QCOMPARE(run(QStringLiteral("range.get")).result.value(QStringLiteral("start")).toInt(), Bar);
		QCOMPARE(run(QStringLiteral("range.get")).result.value(QStringLiteral("end")).toInt(), 2 * Bar);
		const ControlResult inserted = run(QStringLiteral("range.insert_time"));
		QVERIFY2(inserted.ok, qPrintable(inserted.errorMessage));
		QCOMPARE(inserted.result.value(QStringLiteral("length")).toInt(), Bar);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, Bar}, {2 * Bar, 4 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));

		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), Bar}, {QStringLiteral("end"), Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}}}).ok);
		QCOMPARE(run(QStringLiteral("range.insert_time")).errorKind, ControlErrorKind::Refused);
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
	}

	//! ED-030: repeat puts copies back to back; one undo removes them all.
	void repeatPutsCopiesBackToBack()
	{
		Clip* clip = m_track->getClips().front();
		const ControlResult repeated = run(QStringLiteral("clip.repeat"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("count"), 2}});
		QVERIFY2(repeated.ok, qPrintable(repeated.errorMessage));
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}, {3 * Bar, 6 * Bar}, {6 * Bar, 9 * Bar}}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(m_track).size(), 1);
	}

	//! ED-032: a MIDI clip's notes scale with it; a sample clip leads with a scaled source tempo.
	void timeScaleMovesNotesOrLeadsTheSample()
	{
		auto* midi = dynamic_cast<MidiClip*>(m_track->getClips().front());
		// Note(length, pos, key) (include/Note.h): a 48-tick note starting at tick 96.
		midi->addNote(Note(TimePos(48), TimePos(96), 60), false);
		QCOMPARE(midi->notes().front()->pos().getTicks(), 96);
		QCOMPARE(midi->notes().front()->length().getTicks(), 48);
		const QString id = control::clipIdOf(midi);
		QVERIFY(run(QStringLiteral("clip.time_scale"), {{QStringLiteral("clip"), id}, {QStringLiteral("factor"), 2.0}}).ok);
		QCOMPARE(midi->notes().front()->pos().getTicks(), 192);
		QCOMPARE(midi->notes().front()->length().getTicks(), 96);
		QCOMPARE(midi->length().getTicks(), 6 * Bar);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(midi->notes().front()->pos().getTicks(), 96);
		QCOMPARE(midi->notes().front()->length().getTicks(), 48);
		QCOMPARE(midi->length().getTicks(), 3 * Bar);
		QCOMPARE(run(QStringLiteral("clip.time_scale"), {{QStringLiteral("clip"), id}, {QStringLiteral("factor"), 20.0}}).errorKind,
			ControlErrorKind::InvalidArgs);

		auto* sampleTrack = new SampleTrack(Engine::getSong());
		auto* sample = dynamic_cast<SampleClip*>(sampleTrack->createClip(TimePos(0)));
		sample->changeLength(TimePos(Bar));
		QVERIFY(run(QStringLiteral("clip.time_scale"), {{QStringLiteral("clip"), control::clipIdOf(sample)}, {QStringLiteral("factor"), 2.0}}).ok);
		QCOMPARE(sample->warpTempoMode(), WarpTempoMode::SourceTempo);
		QVERIFY(qFuzzyCompare(sample->sourceTempo(), static_cast<float>(Engine::getSong()->getTempo() * 2)));
		QCOMPARE(sample->length().getTicks(), 2 * Bar);
	}

	//! Luna cluster new-p17-274: 'factor' 1 asks for no time scaling, so clip.time_scale must change
	//! nothing - least of all a project-tempo sample clip's warp mode, which is what decides how the
	//! clip answers the NEXT song-tempo change. A twin that was never scaled is the control.
	void timeScaleByOneLeavesASampleClipFollowingTheProject()
	{
		Engine::getSong()->setTempo(120);
		auto* scaled = sampleClipWithSound(new SampleTrack(Engine::getSong()));
		auto* twin = sampleClipWithSound(new SampleTrack(Engine::getSong()));
		QVERIFY(scaled != nullptr && twin != nullptr);
		const float sourceTempo = scaled->sourceTempo();
		const bool autoResize = scaled->getAutoResize();
		const int undoSteps = Engine::projectJournal()->undoDepth();
		QVERIFY2(scaled->rendersLinearly(), "the fixture clip does not start on the linear render path");

		const ControlResult identity = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(scaled)}, {QStringLiteral("factor"), 1.0}});
		QVERIFY2(identity.ok, qPrintable(identity.errorMessage));
		QCOMPARE(identity.result.value(QStringLiteral("length")).toInt(), Bar);
		QVERIFY2(!identity.result.contains(QStringLiteral("__transaction")),
			"a scale that changed nothing recorded a transaction to replay");

		// The clip is exactly as it was: same warp mode, source tempo, render path, length, auto-resize.
		QCOMPARE(scaled->warpTempoMode(), WarpTempoMode::FollowProject);
		QCOMPARE(scaled->sourceTempo(), sourceTempo);
		QVERIFY2(scaled->rendersLinearly(), "scaling by 1 left the clip on the warped render path");
		QCOMPARE(scaled->length().getTicks(), Bar);
		QCOMPARE(scaled->getAutoResize(), autoResize);
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoSteps);

		// The finding's "when": a later song-tempo change reaches both clips the same way. A clip
		// switched to SourceTempo answers it at 90/120 of the follower's rate instead.
		Engine::getSong()->setTempo(90);
		QCOMPARE(scaled->clipFramesPerTick(), twin->clipFramesPerTick());
		QCOMPARE(scaled->sampleLength().getTicks(), twin->sampleLength().getTicks());
	}

	//! The same identity for the other clip type: factor 1 must not move a note, turn auto-resize off,
	//! or leave an undo step behind.
	void timeScaleByOneLeavesAMidiClipUntouched()
	{
		auto* midi = dynamic_cast<MidiClip*>(m_track->getClips().front());
		QVERIFY(midi != nullptr);
		midi->addNote(Note(TimePos(48), TimePos(96), 60), false);
		const bool autoResize = midi->getAutoResize();
		const int undoSteps = Engine::projectJournal()->undoDepth();
		const ControlResult identity = run(QStringLiteral("clip.time_scale"),
			{{QStringLiteral("clip"), control::clipIdOf(midi)}, {QStringLiteral("factor"), 1.0}});
		QVERIFY2(identity.ok, qPrintable(identity.errorMessage));
		QCOMPARE(midi->notes().size(), 1);
		// Note(length, pos, key): the note starts at tick 96 and is 48 long, where addNote's false left it.
		QCOMPARE(midi->notes().front()->pos().getTicks(), 96);
		QCOMPARE(midi->notes().front()->length().getTicks(), 48);
		QCOMPARE(midi->length().getTicks(), 3 * Bar);
		QCOMPARE(midi->getAutoResize(), autoResize);
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoSteps);
	}

	//! ED-031: range.consolidate runs clip.consolidate on the covered SAMPLE tracks only.
	void rangeConsolidateSkipsInstrumentTracks()
	{
		const ControlResult ran = run(QStringLiteral("range.consolidate"));
		QVERIFY2(ran.ok, qPrintable(ran.errorMessage));
		QVERIFY(ran.result.value(QStringLiteral("consolidated")).toArray().isEmpty());
		QVERIFY(ran.result.value(QStringLiteral("refused")).toArray().isEmpty());
	}

	/*! Finding review-4a01e6dd0: range.consolidate is registered NOT-mutating, yet it runs the
	 *  MUTATING clip.consolidate. A nested record may be suppressed only while an enclosing handler
	 *  is itself mutating; suppressing it under a non-mutating wrapper leaves the step the child
	 *  pushed with nothing describing it - the child's inverse and its provenance change are lost.
	 *  ONE record for the one journal step, and one honest undo that puts the source clips back. */
	void rangeConsolidateRecordsTheMutatingChildItRuns()
	{
		SampleTrack* samples = sampleTrackWith(Bar, 2, Bar, 0.5f);
		QVERIFY(samples != nullptr);
		QVERIFY(selectRangeOver({samples}, Bar, 3 * Bar));
		QTemporaryDir output;
		QVERIFY(output.isValid());
		Engine::getSong()->noteProjectSaved(output.filePath(QStringLiteral("nesting.mmp")));
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		const provenance::Section& section = provenance::Section::instance();
		const int changesBefore = section.size();

		const ControlResult ran = run(QStringLiteral("range.consolidate"));
		QVERIFY2(ran.ok, qPrintable(ran.errorMessage));
		QCOMPARE(ran.result.value(QStringLiteral("consolidated")).toArray().size(), 1);
		// The child really rendered: its one replacement clip plays a file.
		auto* consolidated = dynamic_cast<SampleClip*>(samples->getClips().front());
		QVERIFY(consolidated != nullptr && !consolidated->sampleFile().isEmpty());

		QCOMPARE(registry->transactionCount(), 1);
		const ControlRegistry::Transaction* record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		QCOMPARE(record->command, QStringLiteral("clip.consolidate"));
		QVERIFY2(record->reversible, qPrintable(record->mechanism));
		QCOMPARE(record->inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		QVERIFY(record->step != 0);

		QCOMPARE(section.size(), changesBefore + 1);
		QCOMPARE(section.at(section.size() - 1).command, QStringLiteral("clip.consolidate"));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(samples).size(), 2);
	}

	/*! The same wrapper over TWO sample tracks: those children share one journal step, so there is
	 *  ONE record for it - named for the wrapper and listing both children, never two records for
	 *  one step and never none (finding review-4a01e6dd0, the "no duplicate recording" half). */
	void rangeConsolidateOverTwoTracksIsOneRecordForOneStep()
	{
		SampleTrack* first = sampleTrackWith(Bar, 1, Bar, 0.5f);
		SampleTrack* second = sampleTrackWith(Bar, 1, Bar, 0.25f);
		QVERIFY(first != nullptr && second != nullptr);
		QVERIFY(selectRangeOver({first, second}, Bar, 3 * Bar));
		QTemporaryDir output;
		QVERIFY(output.isValid());
		Engine::getSong()->noteProjectSaved(output.filePath(QStringLiteral("nesting.mmp")));
		ControlRegistry* registry = ControlRegistry::instance();
		registry->clearTransactions();
		const provenance::Section& section = provenance::Section::instance();
		const int changesBefore = section.size();

		const ControlResult ran = run(QStringLiteral("range.consolidate"));
		QVERIFY2(ran.ok, qPrintable(ran.errorMessage));
		QCOMPARE(ran.result.value(QStringLiteral("consolidated")).toArray().size(), 2);
		for (Track* track : {first, second})
		{
			auto* consolidated = dynamic_cast<SampleClip*>(track->getClips().front());
			QVERIFY(consolidated != nullptr && !consolidated->sampleFile().isEmpty());
		}

		QCOMPARE(registry->transactionCount(), 1);
		const ControlRegistry::Transaction* record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		QCOMPARE(record->command, QStringLiteral("range.consolidate"));
		QCOMPARE(record->commands, 2);
		QVERIFY2(record->reversible, qPrintable(record->mechanism));
		const QJsonArray children = record->inverse.value(QStringLiteral("children")).toArray();
		QCOMPARE(children.size(), 2);
		for (const QJsonValue& child : children)
		{
			QCOMPARE(child.toObject().value(QStringLiteral("command")).toString(), QStringLiteral("clip.consolidate"));
			QVERIFY(child.toObject().value(QStringLiteral("reversible")).toBool());
		}

		QCOMPARE(section.size(), changesBefore + 1);
		QCOMPARE(section.at(section.size() - 1).command, QStringLiteral("range.consolidate"));
		QCOMPARE(section.at(section.size() - 1).nested, QStringLiteral("clip.consolidate clip.consolidate"));

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(spans(first).size(), 1);
		QCOMPARE(spans(second).size(), 1);
	}

	//! Luna cluster 4890: a checkpointed range edit advertised ITSELF with empty args as its
	//! inverse, so replaying range.delete's inverse deleted again instead of putting the clips
	//! back. The inverse a client can actually replay is control.undo.
	void aRangeEditAdvertisesControlUndoAsItsInverse()
	{
		QVERIFY(run(QStringLiteral("range.delete")).ok);
		const ControlRegistry::Transaction* recorded = ControlRegistry::instance()->lastTransaction();
		QVERIFY(recorded != nullptr);
		QCOMPARE(recorded->inverse.value(QStringLiteral("op")).toString(), QStringLiteral("control.undo"));
		const ControlResult replay = run(recorded->inverse.value(QStringLiteral("op")).toString(),
			recorded->inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replay.ok, qPrintable(replay.errorMessage));
		QVERIFY(replay.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(spans(m_track), (QList<QPair<int, int>>{{0, 3 * Bar}}));
	}

	//! Luna cluster 4897: a sample clip that spans the WHOLE range has neither edge inside it, so
	//! range.fade changes none of its fade lengths - it must not be counted as faded.
	void fadeOverAClipSpanningTheWholeRangeIsNotCounted()
	{
		auto* sampleTrack = new SampleTrack(Engine::getSong());
		auto* sample = dynamic_cast<SampleClip*>(sampleTrack->createClip(TimePos(0)));
		QVERIFY(sample != nullptr);
		sample->changeLength(TimePos(3 * Bar));
		QVERIFY(run(QStringLiteral("range.set"), {{QStringLiteral("start"), Bar}, {QStringLiteral("end"), 2 * Bar},
			{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(sampleTrack)}}}).ok);
		const ControlResult faded = run(QStringLiteral("range.fade"));
		QVERIFY2(faded.ok, qPrintable(faded.errorMessage));
		QCOMPARE(faded.result.value(QStringLiteral("faded")).toInt(), 0);
		QCOMPARE(sample->clipEdits().fadeInTicks, 0);
		QCOMPARE(sample->clipEdits().fadeOutTicks, 0);
	}

	void splitClipAtRefusesTheEdges()
	{
		Clip* clip = m_track->getClips().front();
		QVERIFY(arrangement::splitClipAt(clip, 0) == nullptr);
		QVERIFY(arrangement::splitClipAt(clip, 3 * Bar) == nullptr);
		Clip* right = arrangement::splitClipAt(clip, Bar);
		QVERIFY(right != nullptr);
		QCOMPARE(right->startPosition().getTicks(), Bar);
	}

private:
	Track* m_track = nullptr;
	arrangement::Modes m_modes;
};

QTEST_MAIN(RangeEditsTest)
#include "RangeEditsTest.moc"
