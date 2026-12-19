/*
 * AudioAutomationToolsTest.cpp - crop, unique copies, fade curves, asymmetric crossfades, automation switches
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
/*! 0.5.0 L05/L06 (W3): a cropped sample keeps only what the clip plays, one undo step (ED-155); a clip
 *  made unique stops sharing its buffer with a duplicate (ED-155); the fade curve starts at silence
 *  and reaches the clip's gain (ED-180); a crossfade's two sides take their own lengths and shapes
 *  (ED-176); the automation switches gate writes, punched to the region when asked, and are saved
 *  only when off their defaults (ED-200, ED-201). */

#include <QtTest>

#include <QDomDocument>
#include <QJsonArray>

#include <vector>

#include "AudioEngine.h"
#include "AutomationSwitches.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

SampleClip* aClip(Track* track, tick_t at, int seconds = 2)
{
	auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(at)));
	const int rate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	std::vector<SampleFrame> data(static_cast<std::size_t>(rate * seconds), SampleFrame(0.25f, 0.25f));
	clip->setSampleBuffer(std::make_shared<SampleBuffer>(data.data(), data.size(), rate));
	clip->movePosition(TimePos(at));
	return clip;
}

//! Stands in for a control command landing mid-save: flips every switch once, right after the first read.
int g_flipsLeft = 0;
void flipAllSwitches()
{
	if (g_flipsLeft-- <= 0) { return; }
	AutomationSwitches& s = AutomationSwitches::instance();
	s.set(!s.reads(), !s.writes(), !s.punchedWrites());
}

} // namespace

class AudioAutomationToolsTest : public QObject
{
	Q_OBJECT

private:
	SampleTrack* m_track = nullptr;

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		m_track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void aCropKeepsWhatTheClipPlays()
	{
		SampleClip* clip = aClip(m_track, 0);
		const QString id = control::clipIdOf(clip);
		QCOMPARE(run(QStringLiteral("sample.crop"), {{QStringLiteral("clip"), id}}).errorKind, ControlErrorKind::Refused);  // plays it all
		const auto size = static_cast<f_cnt_t>(clip->sample().sampleSize());
		clip->setSampleWindow(SampleWindow(size / 4, size / 2));
		QVERIFY(run(QStringLiteral("sample.crop"), {{QStringLiteral("clip"), id}}).ok);
		QCOMPARE(static_cast<f_cnt_t>(clip->sample().sampleSize()), size / 2 - size / 4);
		QVERIFY(clip->sampleWindow() == SampleWindow::full(size / 2 - size / 4));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(static_cast<f_cnt_t>(dynamic_cast<SampleClip*>(m_track->getClips().front())->sample().sampleSize()), size);
	}

	void aUniqueCopyStopsSharing()
	{
		SampleClip* clip = aClip(m_track, 1920);
		auto* twin = dynamic_cast<SampleClip*>(clip->clone());
		QCOMPARE(twin->sample().data(), clip->sample().data());  // a duplicate shares the buffer
		QVERIFY(run(QStringLiteral("sample.make_unique"), {{QStringLiteral("clip"), control::clipIdOf(clip)}}).ok);
		QVERIFY(twin->sample().data() != clip->sample().data());
		QCOMPARE(clip->sample().sampleSize(), twin->sample().sampleSize());
		delete twin;
	}

	void aNoOpSpeedEditDoesNotAddUndoCheckpoint()
	{
		SampleClip* clip = aClip(m_track, 2880);
		const QString id = control::clipIdOf(clip);
		const int depthBefore = Engine::projectJournal()->undoDepth();
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}}).ok);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depthBefore);
	}

	/*! ED-179 (new-p22-70): a tape start and a tape stop are the clip's whole speed envelope. Each ramp may be as
	 *  long as the clip, but the pair must fit inside it: two ramps that overlap leave no stretch playing at the
	 *  speed asked for, so the clip's envelope is ambiguous - the refusal the gain fades make for the same shape
	 *  (checkFadesFit, ControlCommandsClipEdits.cpp), not a clamp. A refused pair writes nothing and adds no undo
	 *  step. */
	void aSpeedFadePairMustFitTheClip()
	{
		SampleClip* clip = aClip(m_track, 5760);
		const QString id = control::clipIdOf(clip);
		const int length = clip->length().getTicks();
		QVERIFY(length >= 4);
		const int tapeStart = length / 2;
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("fade_in"), tapeStart}}).ok);
		QCOMPARE(clip->clipEdits().speedInTicks, tapeStart);
		const int depth = Engine::projectJournal()->undoDepth();
		const ControlResult overlap = run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id},
			{QStringLiteral("fade_in"), tapeStart}, {QStringLiteral("fade_out"), length - tapeStart + 1}});
		QVERIFY(!overlap.ok);
		QCOMPARE(overlap.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(overlap.errorMessage.contains(QStringLiteral("overlap")), qPrintable(overlap.errorMessage));
		QCOMPARE(clip->clipEdits().speedInTicks, tapeStart);  // the refused pair wrote nothing
		QCOMPARE(clip->clipEdits().speedOutTicks, 0);
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth);  // and added no undo step
	}

	/*! A pair that exactly fills the clip is legal, and one ramp on its own is still clamped to the clip's length,
	 *  as before the fit check (a tape start on a clip shorter than the fade asked for). Both keep working. */
	void aSpeedFadePairMayFillTheWholeClip()
	{
		SampleClip* clip = aClip(m_track, 6720);
		const QString id = control::clipIdOf(clip);
		const int length = clip->length().getTicks();
		QVERIFY(length >= 4);
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("fade_in"), length / 2},
			{QStringLiteral("fade_out"), length - length / 2}}).ok);
		QCOMPARE(clip->clipEdits().speedInTicks, length / 2);
		QCOMPARE(clip->clipEdits().speedOutTicks, length - length / 2);
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("fade_in"), length * 3},
			{QStringLiteral("fade_out"), 0}}).ok);
		QCOMPARE(clip->clipEdits().speedInTicks, length);
		QCOMPARE(clip->clipEdits().speedOutTicks, 0);
	}

	/*! A speed percent past int's range is still the caller's request, so it
	 *  clamps to the limit (400 up, 25 down) and is one undo step - not a silent
	 *  success with the value the clip already had, which is what
	 *  QJsonValue::toInt() answers for it. */
	void aHugeSpeedPercentClampsToTheLimit()
	{
		SampleClip* clip = aClip(m_track, 8640);
		const QString id = control::clipIdOf(clip);
		const int depthBefore = Engine::projectJournal()->undoDepth();
		const ControlResult fast = run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("from"), 3000000000.0}});
		QVERIFY2(fast.ok, qPrintable(fast.errorMessage));
		QCOMPARE(clip->clipEdits().speedFrom, 400);
		QCOMPARE(clip->clipEdits().speedTo, 400);  // 'to' follows 'from': a fixed varispeed
		QVERIFY(Engine::projectJournal()->undoDepth() > depthBefore);  // the clamp is a real edit, one checkpoint
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("from"), -3000000000.0}}).ok);
		QCOMPARE(clip->clipEdits().speedFrom, 25);
	}

	/*! 'to' and the tape fades read the same way, so a request past int's range
	 *  clamps to their limit (400 percent, the clip's own length in ticks)
	 *  instead of standing still. Adapted to this branch's fit check: one huge
	 *  fade at a time (both at the clip length would overlap and be refused). */
	void aHugeSpeedFadeClampsToTheClipLength()
	{
		SampleClip* clip = aClip(m_track, 10560);
		const QString id = control::clipIdOf(clip);
		const int length = clip->length().getTicks();
		QVERIFY(length >= 4);
		const ControlResult r = run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id},
			{QStringLiteral("to"), 3000000000.0}, {QStringLiteral("fade_in"), 3000000000.0}});
		QVERIFY2(r.ok, qPrintable(r.errorMessage));
		QCOMPARE(clip->clipEdits().speedFrom, 100);  // the ramp's start was not asked for
		QCOMPARE(clip->clipEdits().speedTo, 400);
		QCOMPARE(clip->clipEdits().speedInTicks, length);
		QCOMPARE(clip->clipEdits().speedOutTicks, 0);
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id},
			{QStringLiteral("fade_in"), 0}, {QStringLiteral("fade_out"), 3000000000.0}}).ok);
		QCOMPARE(clip->clipEdits().speedInTicks, 0);
		QCOMPARE(clip->clipEdits().speedOutTicks, length);
	}

	/*! Representable out-of-range values keep the handler's pre-existing
	 *  clamping: 401 -> 400, 24 -> 25, a negative fade -> 0. */
	void representableSpeedArgumentsStillClamp()
	{
		SampleClip* clip = aClip(m_track, 12480);
		const QString id = control::clipIdOf(clip);
		QVERIFY(run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), id}, {QStringLiteral("from"), 401},
			{QStringLiteral("to"), 24}, {QStringLiteral("fade_in"), -1}, {QStringLiteral("fade_out"), -1}}).ok);
		QCOMPARE(clip->clipEdits().speedFrom, 400);
		QCOMPARE(clip->clipEdits().speedTo, 25);
		QCOMPARE(clip->clipEdits().speedInTicks, 0);
		QCOMPARE(clip->clipEdits().speedOutTicks, 0);
	}

	/*! The schema still owns "is this an integer": a fractional percent stays
	 *  invalid_args and writes nothing. */
	void aFractionalSpeedIsRejected()
	{
		SampleClip* clip = aClip(m_track, 14400);
		const ControlResult r = run(QStringLiteral("clip.speed"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("from"), 100.5}});
		QCOMPARE(r.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(clip->clipEdits().speedFrom, 100);
	}

	void theFadeCurve()
	{
		SampleClip* clip = aClip(m_track, 3840);
		QVERIFY(run(QStringLiteral("clip.set_fade"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("fade_in"), 96}}).ok);
		const QJsonArray curve = run(QStringLiteral("clip.fade_curve"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("points"), 9}})
			.result.value(QStringLiteral("curve")).toArray();
		QCOMPARE(curve.size(), 9);
		QCOMPARE(curve.first().toObject().value(QStringLiteral("gain")).toDouble(), 0.0);
		QCOMPARE(curve.last().toObject().value(QStringLiteral("gain")).toDouble(), 1.0);
	}

	void aCrossfadesSidesDiffer()
	{
		SampleClip* out = aClip(m_track, 7680);
		SampleClip* in = aClip(m_track, 7680 + static_cast<tick_t>(out->length().getTicks()) - 96);
		const ControlResult faded = run(QStringLiteral("clip.crossfade"), {{QStringLiteral("out"), control::clipIdOf(out)},
			{QStringLiteral("in"), control::clipIdOf(in)}, {QStringLiteral("out_length"), 96}, {QStringLiteral("in_length"), 48},
			{QStringLiteral("in_shape"), QStringLiteral("linear")}});
		QVERIFY2(faded.ok, qPrintable(faded.errorMessage));
		QCOMPARE(out->clipEdits().fadeOutTicks, 96);
		QCOMPARE(in->clipEdits().fadeInTicks, 48);
		QCOMPARE(in->clipEdits().fadeInShape, FadeShape::Linear);
		QCOMPARE(out->clipEdits().fadeOutShape, FadeShape::EqualPower);
	}

	void formantsAreKeptAndSaved()
	{
		SampleClip* clip = aClip(m_track, 11520);
		const ControlResult set = run(QStringLiteral("clip.set_formant"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("keep"), true}, {QStringLiteral("semitones"), -3}});
		if (!set.ok)
		{
			QCOMPARE(set.errorKind, ControlErrorKind::Requires);  // a build without Rubber Band says so
			return;
		}
		QVERIFY(clip->clipEdits().keepFormants);
		QCOMPARE(clip->clipEdits().formant, -3);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("track"));
		const QDomElement saved = clip->saveState(doc, root);
		QCOMPARE(saved.attribute(QStringLiteral("formant")), QStringLiteral("-3"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!dynamic_cast<SampleClip*>(m_track->getClips().back())->clipEdits().keepFormants);
	}

	void theAutomationSwitches()
	{
		AutomationSwitches& switches = AutomationSwitches::instance();
		QVERIFY(switches.writesAt(100) && switches.reads() && !switches.shouldPersist());
		QVERIFY(run(QStringLiteral("automation.switches"), {{QStringLiteral("write"), false}}).ok);
		QVERIFY(!switches.writesAt(100));
		QVERIFY(switches.shouldPersist());
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(switches.writesAt(100));
		QVERIFY(run(QStringLiteral("automation.switches"), {{QStringLiteral("punched_writes"), true}}).ok);
		QVERIFY(!switches.writesAt(100));  // no punch region armed: nothing is inside it
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		switches.save(doc, root);
		QCOMPARE(root.firstChildElement().attribute(QStringLiteral("punched")), QStringLiteral("1"));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(!switches.punchedWrites());
	}

	void savingTheSwitchesTakesOneSnapshot()
	{
		AutomationSwitches& switches = AutomationSwitches::instance();
		switches.set(true, true, false);
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("song"));
		g_flipsLeft = 1;
		AutomationSwitches::setAfterLoadHookForTest(&flipAllSwitches);
		switches.save(doc, root);  // a set() lands after save() first reads the switches
		AutomationSwitches::setAfterLoadHookForTest(nullptr);
		QVERIFY(switches.punchedWrites() && !switches.reads() && !switches.writes());  // the flip did happen
		// All attributes come from the state save() began with (all defaults), never a mix of both.
		const QDomElement saved = root.firstChildElement();
		QVERIFY(!saved.hasAttribute(QStringLiteral("read")));
		QVERIFY(!saved.hasAttribute(QStringLiteral("write")));
		QVERIFY(!saved.hasAttribute(QStringLiteral("punched")));

		switches.set(true, true, false);
		g_flipsLeft = 1;
		AutomationSwitches::setAfterLoadHookForTest(&flipAllSwitches);
		const bool persist = switches.shouldPersist();  // default state at the first read, so nothing to save
		AutomationSwitches::setAfterLoadHookForTest(nullptr);
		QVERIFY(!persist);
		switches.set(true, true, false);
	}
};

QTEST_MAIN(AudioAutomationToolsTest)
#include "AudioAutomationToolsTest.moc"
