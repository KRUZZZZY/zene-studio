/*
 * ArrangingCatchUpTest.cpp - frame-exact cuts and zero-crossing snap, the lead, and typed new documents (0.5.0 F3)
 *                            (track spacers, the reference project and project switching: ArrangingSpacerReferenceTest.cpp)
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
/*! 0.5.0 F3:
 *  - ED-021: clip.split cuts a sample clip at a frame between two ticks - the halves' windows meet at the
 *    frame, the right half's lead holds its audio where it was, one undo step; zero-crossing snap moves the
 *    cut onto a crossing; clip.trim moves a start to a frame and its undo resets the lead; the lead saves,
 *    loads, and is reset when absent (a clip without one writes no attribute); arrangement.modes keeps the
 *    snap toggle.
 *  - WF-048: project.new_document builds each type's template - unmodified, untitled, typed. */

#include <QtTest>

#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>

#include <cfenv>
#include <cmath>
#include <limits>
#include <memory>

#include "ArrangementEdits.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentPlayHandle.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "InputMonitor.h"
#include "Mixer.h"
#include "ProjectInfo.h"
#include "ReferenceProject.h"
#include "SampleClip.h"
#include "SampleFrameEdits.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TrackSpacers.h"
#include "TakeLaneTestSupport.h"
#include "DeprecationHelper.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

SampleClip* sampleClip(const QString& id)
{
	ControlResult error;
	control::ClipRef ref;
	return control::resolveClip(id, &ref, &error) ? dynamic_cast<SampleClip*>(ref.clip) : nullptr;
}

float summed(SampleClip* clip, f_cnt_t frame)
{
	const SampleFrame& value = clip->sample().data()[frame];
	return value[0] + value[1];
}

//! The inverse of the newest transaction, exactly as control.transactions reports it - the
//! record a client re-issues as 'op' with 'args', not a descriptor the test builds itself.
QJsonObject lastRecordedInverse()
{
	const QJsonArray records = run(QStringLiteral("control.transactions"))
		.result.value(QStringLiteral("transactions")).toArray();
	if (records.isEmpty()) { return QJsonObject(); }
	return records.at(records.size() - 1).toObject().value(QStringLiteral("inverse")).toObject();
}

QStringList trackNames()
{
	QStringList out;
	for (const Track* track : Engine::getSong()->tracks()) { out << track->name(); }
	return out;
}

int indexOfReferenceTrack(const QString& name)
{
	const QJsonArray tracks = run(QStringLiteral("reference.get_state")).result.value(QStringLiteral("tracks")).toArray();
	for (const QJsonValue& value : tracks)
	{
		if (value.toObject().value(QStringLiteral("name")).toString() == name) { return value.toObject().value(QStringLiteral("index")).toInt(); }
	}
	return -1;
}

class CountedInstrumentHandle : public InstrumentPlayHandle
{
public:
	CountedInstrumentHandle(InstrumentTrack* track, int& destroyed) :
		InstrumentPlayHandle(track->instrument(), track), m_destroyed(destroyed) {}
	~CountedInstrumentHandle() override { ++m_destroyed; }

private:
	int& m_destroyed;
};

} // namespace

class ArrangingCatchUpTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // the build's effects, for the reference device copy
#endif
		Engine::init(true);
		ConfigManager::inst()->setWorkingDir(m_dir.path());
		ConfigManager::inst()->createWorkingDir();
		ControlRegistry::setReady(true);
		m_tone = taketest::writeToneWav(QDir(m_dir.path()).filePath(QStringLiteral("tone.wav")), 440.0);
		QVERIFY(!m_tone.isEmpty());
	}

	void cleanupTestCase()
	{
		ReferenceProject::instance().close();
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aSplitCutsAtAFrameBetweenTwoTicks()
	{
		SampleClip* clip = freshClip();
		const double framesPerTick = clip->clipFramesPerTick();
		const double outputPerTick = Engine::framesPerTick(Engine::audioEngine()->outputSampleRate());
		const ControlResult split = run(QStringLiteral("clip.split"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("position"), 20}, {QStringLiteral("frames"), 100}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY2(split.ok, qPrintable(split.errorMessage));
		const auto frame = static_cast<f_cnt_t>(jsonInteger(split.result.value(QStringLiteral("frame"))));
		const double expected = (20.0 + 100.0 / outputPerTick) * framesPerTick;
		QVERIFY(std::abs(static_cast<double>(frame) - expected) <= 1.0);
		SampleClip* right = sampleClip(split.result.value(QStringLiteral("right")).toString());
		QVERIFY(right != nullptr);
		QCOMPARE(clip->sampleWindow().sourceOut, frame);
		QCOMPARE(right->sampleWindow().sourceIn, frame);
		QVERIFY(static_cast<double>(right->leadFrames()) < framesPerTick);
		QCOMPARE(right->startPosition().getTicks(), 20);
		QCOMPARE(clip->endPosition().getTicks(), 21);  // the halves overlap by under a tick; their audio meets at the frame
		// The cut frame still sounds when it did: the right half's start tick plus its lead.
		const double heard = right->startPosition().getTicks() * framesPerTick + static_cast<double>(right->leadFrames());
		QVERIFY(std::abs(heard - static_cast<double>(frame)) <= 1.0);
		QCOMPARE(right->sourceFrameAt(right->startPosition()), frame);
		QVERIFY(right->leadOutputFramesAt(right->startPosition()) > 0);
		QCOMPARE(right->leadOutputFramesAt(TimePos(21)), f_cnt_t{0});  // past the lead
		Track* track = clip->getTrack();
		QVERIFY(run(QStringLiteral("control.undo")).ok);  // one step takes both halves back
		QCOMPARE(track->getClips().size(), std::size_t{1});
		QCOMPARE(dynamic_cast<SampleClip*>(track->getClips().front())->leadFrames(), f_cnt_t{0});
	}

	void zeroCrossingSnapMovesTheCutOntoACrossing()
	{
		SampleClip* clip = freshClip();
		const ControlResult split = run(QStringLiteral("clip.split"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("position"), 30}, {QStringLiteral("frames"), 37}, {QStringLiteral("zero_crossing"), true}});
		QVERIFY2(split.ok, qPrintable(split.errorMessage));
		QVERIFY(split.result.value(QStringLiteral("zero_crossing")).toBool());
		const auto frame = static_cast<f_cnt_t>(jsonInteger(split.result.value(QStringLiteral("frame"))));
		SampleClip* right = sampleClip(split.result.value(QStringLiteral("right")).toString());
		QVERIFY(right != nullptr);
		const bool crossesBefore = (summed(right, frame - 1) < 0.0f) != (summed(right, frame) < 0.0f);
		const bool crossesAfter = (summed(right, frame) < 0.0f) != (summed(right, frame + 1) < 0.0f);
		QVERIFY2(crossesBefore || crossesAfter || summed(right, frame) == 0.0f, "the cut is not at a zero crossing");
		// A 440 Hz tone crosses zero every ~50 frames: the snap never went far.
		const double asked = (30.0 + 37.0 / Engine::framesPerTick(Engine::audioEngine()->outputSampleRate())) * clip->clipFramesPerTick();
		QVERIFY(std::abs(static_cast<double>(frame) - asked) < 60.0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
	}

	void aFrameCutThatCannotBeIsRefused()
	{
		SampleClip* clip = freshClip();
		QString why;
		QVERIFY(!arrangement::canSplitAtFrame(*clip, 0, &why));  // at the window's first frame: nothing on the left
		QVERIFY(!why.isEmpty());
		// A clip at its own source tempo does not map frames to ticks in a straight line: refused, nothing changed.
		clip->setSourceTempo(120.0f);
		clip->setWarpTempoMode(WarpTempoMode::SourceTempo);
		QCOMPARE(run(QStringLiteral("clip.split"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("position"), 20}, {QStringLiteral("frames"), 10}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(m_track->getClips().size(), std::size_t{1});
	}

	void aTrimMovesTheStartToAFrameAndUndoesWholly()
	{
		SampleClip* clip = freshClip();
		const ControlResult trimmed = run(QStringLiteral("clip.trim"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("start"), 10}, {QStringLiteral("start_frames"), 50}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY2(trimmed.ok, qPrintable(trimmed.errorMessage));
		QVERIFY(jsonInteger(trimmed.result.value(QStringLiteral("source_in"))) > 0);
		QCOMPARE(trimmed.result.value(QStringLiteral("position")).toInt(), 10);
		QVERIFY(clip->leadFrames() > 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});
		QCOMPARE(clip->leadFrames(), f_cnt_t{0});  // reset on absence
		QCOMPARE(clip->startPosition().getTicks(), 0);
	}

	/*! cluster new-p11-23: the transaction's ADVERTISED inverse must restore the clip it
	 *  recorded. A client re-issues control.transactions' newest 'inverse.args' as
	 *  'inverse.op', and it does so while the arrangement's zero-crossing snap is ON - the
	 *  state in which the old record ('clip.trim' with no 'zero_crossing') fell back to the
	 *  global snap, took the frame path and moved the source window instead of restoring it. */
	void theTrimInverseRestoresTheClipWithTheSnapOn()
	{
		SampleClip* clip = freshClip();
		const int endBefore = clip->endPosition().getTicks();
		const bool snapBefore = arrangement::modes().snapToZeroCrossings;
		QVERIFY(run(QStringLiteral("arrangement.modes"),
			{{QStringLiteral("snap_to_zero_crossings"), true}}).ok);
		const ControlResult trimmed = run(QStringLiteral("clip.trim"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("start"), 37},
				{QStringLiteral("end"), 51}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY2(trimmed.ok, qPrintable(trimmed.errorMessage));
		QCOMPARE(clip->startPosition().getTicks(), 37);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});  // the tick path wrote no window
		const QJsonObject inverse = lastRecordedInverse();
		QVERIFY2(!inverse.isEmpty(), "clip.trim recorded no inverse");
		const ControlResult restored = run(inverse.value(QStringLiteral("op")).toString(),
			inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(clip->startPosition().getTicks(), 0);
		QCOMPARE(clip->endPosition().getTicks(), endBefore);
		QCOMPARE(clip->startTimeOffset().getTicks(), 0);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});
		QCOMPARE(clip->leadFrames(), f_cnt_t{0});
		QVERIFY(run(QStringLiteral("arrangement.modes"),
			{{QStringLiteral("snap_to_zero_crossings"), snapBefore}}).ok);
	}

	void anEndFramesTrimWithoutAnEndIsRefused()
	{
		SampleClip* clip = freshClip();
		const int length = clip->length().getTicks();
		// 'end_frames' is a frame offset from the 'end' tick, so without that tick there is nothing to
		// offset from: the frame path took the call and answered success while moving nothing.
		const ControlResult trimmed = run(QStringLiteral("clip.trim"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("start"), 0}, {QStringLiteral("end_frames"), 100}, {QStringLiteral("zero_crossing"), false}});
		QCOMPARE(trimmed.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(!trimmed.ok);
		QCOMPARE(clip->length().getTicks(), length);
	}

	/*! Cluster new-p21-3: trimFrames() reads 'start' through args.value(), which converts a missing key to
	 *  tick 0 - so the call the finding describes (end/end_frames only, on a clip starting after tick 0)
	 *  would compare 0 with the clip's start and set hasHead. 'start' is a required argument of clip.trim
	 *  (ControlCommandsClipTrim.cpp:178) and dispatch validates the args schema before the handler runs
	 *  (ControlRegistry.cpp:255): that call never reaches trimFrames(), and the clip does not move. */
	void anEndOnlyFrameTrimWithoutAStartIsRefused()
	{
		SampleClip* clip = freshClip();
		clip->movePosition(TimePos(12));
		const int length = clip->length().getTicks();
		const ControlResult trimmed = run(QStringLiteral("clip.trim"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("end"), 40}, {QStringLiteral("end_frames"), 0}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY(!trimmed.ok);
		QCOMPARE(trimmed.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(trimmed.errorMessage.contains(QStringLiteral("start")));
		QCOMPARE(clip->startPosition().getTicks(), 12);
		QCOMPARE(clip->length().getTicks(), length);
		QCOMPARE(clip->sampleWindow().sourceIn, f_cnt_t{0});
	}

	/*! The end-only trim that IS reachable - the clip menu's Trim End sends the clip's own start so only the
	 *  head the caller asked for moves (src/gui/ClipEditsMenu.cpp:175) - leaves a clip that starts after tick
	 *  0 where it is, lead and all. This is the behaviour the finding reports as broken: hasHead must depend
	 *  on the start being the clip's own (the value comparison trimFrames makes), because a presence-only
	 *  check would re-apply the head on every trim and undo the lead the frame path had put there. */
	void anEndOnlyFrameTrimKeepsTheStartAndItsLead()
	{
		SampleClip* clip = freshClip();
		const ControlResult head = run(QStringLiteral("clip.trim"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("start"), 10}, {QStringLiteral("start_frames"), 50}, {QStringLiteral("zero_crossing"), false}});
		QVERIFY2(head.ok, qPrintable(head.errorMessage));
		const int start = clip->startPosition().getTicks();
		const int beforeEnd = clip->endPosition().getTicks();
		const f_cnt_t sourceIn = clip->sampleWindow().sourceIn;
		const f_cnt_t lead = clip->leadFrames();
		QVERIFY(lead > 0);  // the clip starts after tick 0 with a sub-tick lead
		const ControlResult trimmed = run(QStringLiteral("clip.trim"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("start"), start}, {QStringLiteral("end"), beforeEnd - 4}, {QStringLiteral("end_frames"), 0},
			{QStringLiteral("zero_crossing"), false}});
		QVERIFY2(trimmed.ok, qPrintable(trimmed.errorMessage));
		QCOMPARE(clip->startPosition().getTicks(), start);
		QCOMPARE(clip->sampleWindow().sourceIn, sourceIn);
		QCOMPARE(clip->leadFrames(), lead);
		QVERIFY(clip->endPosition().getTicks() < beforeEnd);
	}

	void aTailTrimPastTheSourceEndsWhereTheSourceEnds()
	{
		SampleClip* clip = freshClip();
		const auto size = static_cast<f_cnt_t>(clip->sample().sampleSize());
		QString why;
		QVERIFY2(arrangement::trimTailToFrame(clip, size, &why), qPrintable(why));  // the reference: trimmed to the last frame
		const auto endAtSource = clip->endPosition().getTicks();
		QCOMPARE(clip->sampleWindow().sourceOut, size);

		SampleClip* beyond = freshClip();
		const f_cnt_t past = size + static_cast<f_cnt_t>(beyond->clipFramesPerTick() * 100);
		QVERIFY2(arrangement::trimTailToFrame(beyond, past, &why), qPrintable(why));
		QCOMPARE(beyond->sampleWindow().sourceOut, size);  // the window stops at the source...
		QCOMPARE(beyond->endPosition().getTicks(), endAtSource);  // ...and the timeline stops with it
	}

	/*! cluster new-p16-199: a head trim at a frame the clip's audio does not hold is refused - but
	 *  the fix must refuse it BEFORE the start's tick is placed. That tick comes from a double, and a
	 *  frame far past the source puts it outside tick_t, where the conversion is undefined: on x86-64
	 *  it raises FE_INVALID and yields INT_MIN, on other targets any tick at all. The FP flag is the
	 *  witness (Linux x86-64 only, as ControlNoteScaleVerbsTest does); the refusal and the untouched
	 *  clip are checked everywhere. */
	void aHeadTrimPastTheSourceIsRefusedBeforeTheTickIsPlaced()
	{
		SampleClip* clip = freshClip();
		const auto window = clip->sampleWindow();
		const tick_t startTick = clip->startPosition().getTicks();
		QString why;
#if defined(__linux__) && defined(__x86_64__)
		std::fenv_t savedEnvironment;
		QVERIFY(std::fegetenv(&savedEnvironment) == 0);
		QVERIFY(std::feclearexcept(FE_ALL_EXCEPT) == 0);
#endif
		const bool trimmed = arrangement::trimHeadToFrame(clip, std::numeric_limits<f_cnt_t>::max(), &why);
#if defined(__linux__) && defined(__x86_64__)
		const int invalidExceptions = std::fetestexcept(FE_INVALID);
		QVERIFY(std::fesetenv(&savedEnvironment) == 0);
#endif
		QVERIFY2(!trimmed, "the largest frame was taken as a start");
		QVERIFY(!why.isEmpty());
		QCOMPARE(clip->sampleWindow().sourceIn, window.sourceIn);
		QCOMPARE(clip->sampleWindow().sourceOut, window.sourceOut);
		QCOMPARE(clip->startPosition().getTicks(), startTick);
		QCOMPARE(clip->leadFrames(), f_cnt_t{0});
#if defined(__linux__) && defined(__x86_64__)
		QVERIFY2(invalidExceptions == 0, "the refused frame's tick was converted before the range check");
#endif
	}

	/*! The frame check that now runs first refuses nothing extra: the first frame past the window is
	 *  refused with the reason it always gave, and a frame inside the audio still moves the start with
	 *  the sub-tick remainder in the lead. */
	void aHeadTrimInsideTheSourceStillMovesTheStart()
	{
		SampleClip* clip = freshClip();
		const auto window = clip->sampleWindow();
		QString why;
		QVERIFY(!arrangement::trimHeadToFrame(clip, window.sourceOut, &why, true));
		QVERIFY(!why.isEmpty());
		const f_cnt_t inside = window.sourceIn + 50;
		QVERIFY(inside < window.sourceOut);
		QVERIFY2(arrangement::trimHeadToFrame(clip, inside, &why, true), qPrintable(why));  // checkOnly writes nothing
		QCOMPARE(clip->sampleWindow().sourceIn, window.sourceIn);
		QVERIFY2(arrangement::trimHeadToFrame(clip, inside, &why), qPrintable(why));
		QCOMPARE(clip->sampleWindow().sourceIn, inside);
		QCOMPARE(clip->sampleWindow().sourceOut, window.sourceOut);
		QVERIFY(clip->leadFrames() > 0);
		QVERIFY(clip->leadFrames() < static_cast<f_cnt_t>(clip->clipFramesPerTick()));
	}

	void theLeadSavesLoadsAndIsResetWhenAbsent()
	{
		SampleClip* clip = freshClip();
		QDomDocument doc;
		QDomElement parent = doc.createElement(QStringLiteral("track"));
		QVERIFY(!clip->saveState(doc, parent).hasAttribute(QStringLiteral("lead")));  // an unedited clip writes nothing new
		clip->setLeadFrames(1);
		const QDomElement saved = clip->saveState(doc, parent);
		QCOMPARE(saved.attribute(QStringLiteral("lead")), QStringLiteral("1"));
		auto* other = dynamic_cast<SampleClip*>(m_track->createClip(TimePos(0)));
		other->restoreState(saved);
		QCOMPARE(other->leadFrames(), f_cnt_t{1});
		QDomElement without = saved.cloneNode(true).toElement();
		without.removeAttribute(QStringLiteral("lead"));
		other->restoreState(without);
		QCOMPARE(other->leadFrames(), f_cnt_t{0});
	}

	void theZeroCrossingToggleIsAMode()
	{
		const bool before = arrangement::modes().snapToZeroCrossings;
		const ControlResult on = run(QStringLiteral("arrangement.modes"), {{QStringLiteral("snap_to_zero_crossings"), true}});
		QVERIFY(on.result.value(QStringLiteral("snap_to_zero_crossings")).toBool());
		QVERIFY(arrangement::modes().snapToZeroCrossings);
		QVERIFY(run(QStringLiteral("arrangement.modes"), {{QStringLiteral("snap_to_zero_crossings"), before}}).ok);
		QCOMPARE(arrangement::modes().snapToZeroCrossings, before);
	}

	void newDocumentsCarryTheirTypesTemplate()
	{
		const ControlResult mastering = run(QStringLiteral("project.new_document"), {{QStringLiteral("type"), QStringLiteral("mastering")}});
		QVERIFY2(mastering.ok, qPrintable(mastering.errorMessage));
		QCOMPARE(ProjectInfo::instance().documentType(), QStringLiteral("mastering"));
		QCOMPARE(trackNames(), (QStringList{QStringLiteral("Mix"), QStringLiteral("Reference")}));
		QVERIFY(Engine::getSong()->tracks().back()->isMuted());  // the reference must not run through the chain
		QVERIFY(Engine::getSong()->projectFileName().isEmpty());
		QVERIFY(!Engine::getSong()->isModified());
		QVERIFY(run(QStringLiteral("project.new_document"), {{QStringLiteral("type"), QStringLiteral("live")}}).ok);
		QCOMPARE(ProjectInfo::instance().documentType(), QStringLiteral("live"));
		QCOMPARE(trackNames().size(), 5);
		QVERIFY(run(QStringLiteral("project.new_document"), {{QStringLiteral("type"), QStringLiteral("production")}}).ok);
		QCOMPARE(ProjectInfo::instance().documentType(), QStringLiteral("production"));
		QCOMPARE(run(QStringLiteral("project.new_document"), {{QStringLiteral("type"), QStringLiteral("radio")}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	//! new-p8-16 BUG 20: a built-in recipe rebuilt on the default template retained
	//! that template's mixer channels and master devices - a mastering document
	//! kept the user's extra channels and gained the recipe chain on top of the
	//! template's own master FX, a live document kept them all. The recipe's own
	//! baseline is a clean mixer: master only, with exactly the recipe's devices.
	void builtInRecipesStartFromACleanMixer()
	{
		// The build's effects must exist for the polluted template and the recipe
		// chain to load at all. Required, not optional: without the amplifier
		// module this slot cannot prove the reset, so it fails rather than
		// passing vacuously (round-1 review: test-proves-nothing).
		EffectChain& master = Engine::mixer()->mixerChannel(0)->m_fxChain;
		Effect* probe = Effect::instantiate(QStringLiteral("amplifier"), &master, nullptr);
		const bool withPlugins = probe != nullptr && probe->isOkay();
		delete probe;
		QVERIFY2(withPlugins, "the amplifier fixture must load for this regression test");

		// Pollute the USER default template: an extra mixer channel plus a device
		// on the master, then save it as what project.new starts from.
		QVERIFY(run(QStringLiteral("project.new")).ok);
		QCOMPARE(Engine::mixer()->numChannels(), mix_ch_t{1});
		Engine::mixer()->createChannel();
		QCOMPARE(Engine::mixer()->numChannels(), mix_ch_t{2});
		Engine::mixer()->mixerChannel(0)->m_fxChain.appendEffect(
			Effect::instantiate(QStringLiteral("amplifier"), &master, nullptr));
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(), std::size_t{1});
		const QString polluted = QDir(m_dir.path()).filePath(QStringLiteral("polluted-default.mpt"));
		QVERIFY(Engine::getSong()->saveProjectFile(polluted));
		const QString userDefault = ConfigManager::inst()->userTemplateDir() + QStringLiteral("default.mpt");
		QVERIFY(QDir().mkpath(QFileInfo(userDefault).absolutePath()));
		QVERIFY(QFile::copy(polluted, userDefault));

		// Production IS the default template: it keeps the polluted mixer as saved.
		const ControlResult production = run(QStringLiteral("project.new_document"),
			{{QStringLiteral("type"), QStringLiteral("production")}});
		QVERIFY2(production.ok, qPrintable(production.errorMessage));
		QCOMPARE(Engine::mixer()->numChannels(), mix_ch_t{2});
		QVERIFY(!Engine::mixer()->mixerChannel(0)->m_fxChain.effects().empty());

		// Mastering is a built-in recipe: clean mixer, exactly its own devices.
		// Unconditional (round-1 review): the chain holds every recipe device
		// the build loaded - 4 minus the ones the result itself reports in
		// missing_devices - and never the polluted template's amplifier.
		const ControlResult mastering = run(QStringLiteral("project.new_document"),
			{{QStringLiteral("type"), QStringLiteral("mastering")}});
		QVERIFY2(mastering.ok, qPrintable(mastering.errorMessage));
		QCOMPARE(Engine::mixer()->numChannels(), mix_ch_t{1});
		const int missingCount = mastering.result.value(QStringLiteral("missing_devices")).toArray().size();
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(),
			static_cast<std::size_t>(4 - missingCount));

		// Live is a built-in recipe with no master devices: clean mixer, none.
		const ControlResult live = run(QStringLiteral("project.new_document"),
			{{QStringLiteral("type"), QStringLiteral("live")}});
		QVERIFY2(live.ok, qPrintable(live.errorMessage));
		QCOMPARE(Engine::mixer()->numChannels(), mix_ch_t{1});
		QVERIFY(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().empty());

		// Restore production-as-default for whatever runs after this slot.
		QVERIFY(QFile::remove(userDefault));
		QVERIFY(run(QStringLiteral("project.new_document"), {{QStringLiteral("type"), QStringLiteral("production")}}).ok);
	}

	void queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie()
	{
		auto* engine = Engine::audioEngine();
		const auto guard = engine->requestChangesGuard();
		auto track = std::make_unique<InstrumentTrack>(Engine::getSong());
		auto other = std::make_unique<InstrumentTrack>(Engine::getSong());
		QCOMPARE(track->loadInstrument(QStringLiteral("tripleoscillator"))->nodeName(), QStringLiteral("tripleoscillator"));
		QCOMPARE(other->loadInstrument(QStringLiteral("tripleoscillator"))->nodeName(), QStringLiteral("tripleoscillator"));
		int destroyed = 0;
		int otherDestroyed = 0;
		// Both handles are guaranteed still to be in the staging list: the
		// model guard prevents the audio device from beginning another period.
		QVERIFY(engine->addPlayHandle(new CountedInstrumentHandle(track.get(), destroyed)));
		QVERIFY(engine->addPlayHandle(new CountedInstrumentHandle(other.get(), otherDestroyed)));
		engine->removePlayHandlesOfTypes(track.get(), PlayHandle::Type::NotePlayHandle);
		const int afterNoteRemoval = destroyed;
		engine->removePlayHandlesOfTypes(track.get(), PlayHandle::Type::InstrumentPlayHandle);
		const int beforeRender = destroyed;
		const int otherBeforeRender = otherDestroyed;
		// Clean up the baseline's survivor while its instrument remains alive,
		// so a failed assertion records the omission without leaving a crash.
		engine->renderNextPeriod();
		track->silenceAllNotes(true);
		other->silenceAllNotes(true);
		QCOMPARE(afterNoteRemoval, 0);
		QCOMPARE(beforeRender, 1);
		QCOMPARE(otherBeforeRender, 0);
		QCOMPARE(destroyed, 1);
		QCOMPARE(otherDestroyed, 1);
	}

	void switchingMonitoringOffRemovesAHandleQueuedInTheSamePeriod()
	{
		auto* engine = Engine::audioEngine();
		const auto guard = engine->requestChangesGuard();
		auto track = std::make_unique<SampleTrack>(Engine::getSong());
		track->setMonitorMode(MonitorMode::In);
		// monitorHandle() is the const accessor (SampleTrack.h); the render list holds PlayHandle*.
		PlayHandle* pending = const_cast<InputMonitorHandle*>(track->monitorHandle());
		QVERIFY(pending != nullptr);
		track->setMonitorMode(MonitorMode::Off);
		QVERIFY(track->monitorHandle() == nullptr);
		engine->renderNextPeriod();
		const bool survived = engine->playHandles().contains(pending);
		// A baseline survivor is silent with monitoring Off; remove it from the
		// active list before checking, while its track still exists.
		engine->removePlayHandlesOfTypes(track.get(), PlayHandle::Type::InputMonitorHandle);
		QVERIFY2(!survived, "monitoring Off left a staged monitor in the render list");
	}

	/*! The reference's devices come from ONE named source - the command's own words: "the reference's
	 *  track 'track' or mixer channel 'channel'". Naming both used to copy the channel and ignore the
	 *  track without a word, and naming neither used to fail as a missing reference track -1: exactly
	 *  one names the source, and a call with zero or two is refused before any device moves. */
	void copyDevicesNamesExactlyOneSource()
	{
		EffectChain& master = Engine::mixer()->mixerChannel(0)->m_fxChain;
		Effect* probe = Effect::instantiate(QStringLiteral("amplifier"), &master, nullptr);
		if (probe == nullptr || !probe->isOkay())
		{
			delete probe;
			QSKIP("this test binary finds no built-in effect plug-ins");
		}
		delete probe;
		master.clear();
		master.appendEffect(Effect::instantiate(QStringLiteral("amplifier"), &master, nullptr));
		Track* deviceless = Track::create(Track::Type::Sample, Engine::getSong());
		deviceless->setName(QStringLiteral("Deviceless"));
		const QString source = QDir(m_dir.path()).filePath(QStringLiteral("one-source.mmp"));
		QVERIFY(Engine::getSong()->saveProjectFile(source));
		QVERIFY(run(QStringLiteral("project.new")).ok);
		QVERIFY(run(QStringLiteral("reference.open"), {{QStringLiteral("path"), source}}).ok);
		const QString masterId = QStringLiteral("ch-%1").arg(Engine::mixer()->mixerChannel(0)->id());
		const int devicelessIndex = indexOfReferenceTrack(QStringLiteral("Deviceless"));
		QVERIFY(devicelessIndex >= 0);
		const std::size_t before = Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size();
		const ControlResult both = run(QStringLiteral("reference.copy_devices"), {{QStringLiteral("track"), devicelessIndex},
			{QStringLiteral("channel"), 0}, {QStringLiteral("to"), masterId}});
		QVERIFY2(!both.ok, "two source fields used to copy the channel and ignore the track");
		QCOMPARE(both.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(), before);  // nothing was copied
		const ControlResult neither = run(QStringLiteral("reference.copy_devices"), {{QStringLiteral("to"), masterId}});
		QVERIFY(!neither.ok);
		QCOMPARE(neither.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(), before);
		// One source still names it: a deviceless track copies nothing, the channel's device copies.
		QCOMPARE(run(QStringLiteral("reference.copy_devices"), {{QStringLiteral("track"), devicelessIndex},
			{QStringLiteral("to"), masterId}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(), before);
		const ControlResult channel = run(QStringLiteral("reference.copy_devices"), {{QStringLiteral("channel"), 0},
			{QStringLiteral("to"), masterId}});
		QVERIFY2(channel.ok, qPrintable(channel.errorMessage));
		QCOMPARE(Engine::mixer()->mixerChannel(0)->m_fxChain.effects().size(), before + 1);
	}

private:
	//! A new sample track holding one clip of the tone at the song's start (m_track is that track).
	SampleClip* freshClip()
	{
		m_track = Track::create(Track::Type::Sample, Engine::getSong());
		auto* clip = dynamic_cast<SampleClip*>(m_track->createClip(TimePos(0)));
		clip->setSampleFile(m_tone);
		return clip;
	}

	QTemporaryDir m_dir;
	QString m_tone;
	Track* m_track = nullptr;
};

QTEST_MAIN(ArrangingCatchUpTest)
#include "ArrangingCatchUpTest.moc"
