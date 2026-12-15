/*
 * ClipGainEnvelopeTest.cpp - a sample clip's gain envelope: the curve, the file, the commands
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

/*! ED-042 (0.5.0 L04): envelopeGainAt between and outside the points; the "tick:dB" text the clip
 *  element carries, bounded and sorted; a clip without an envelope writes no attribute and one
 *  with an envelope round-trips; clip.gain_envelope_set refuses a point outside the clip or the
 *  dB range and a MIDI clip, and one control.undo takes a set back. (The render is measured in
 *  ClipFadesRenderTest.) */

#include <limits>

#include <QtTest>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QVector>

#include "ClipEdits.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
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

QJsonObject point(int tick, double db)
{
	return {{QStringLiteral("tick"), tick}, {QStringLiteral("gain_db"), db}};
}

//! A fresh project holding one 192-tick sample clip: what the undo-step cases below edit.
Clip* envelopeClip()
{
	Song* song = Engine::getSong();
	song->clearProject();
	auto* track = new SampleTrack(song);
	Clip* clip = track->createClip(TimePos(0));
	clip->changeLength(TimePos(192));
	return clip;
}

//! One clip.gain_envelope_set call, so each case reads as the call it makes.
ControlResult setPoints(const QString& clipId, const QJsonArray& points)
{
	return run(QStringLiteral("clip.gain_envelope_set"),
		{{QStringLiteral("clip"), clipId}, {QStringLiteral("points"), points}});
}

//! How many presses control.undo would take a real edit back: one per honest step.
int undoDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

} // namespace

class ClipGainEnvelopeTest : public QObject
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

	void theCurveIsLinearInDbAndHoldsOutside()
	{
		ClipEdits edits;
		QCOMPARE(envelopeGainAt(edits, 10.0), 1.0f);
		edits.envelope[0] = {0, 0.f};
		edits.envelope[1] = {96, -6.f};
		edits.envelopeCount = 2;
		QVERIFY(qFuzzyCompare(envelopeGainAt(edits, 48.0), gainDbToLinear(-3.f)));
		QVERIFY(qFuzzyCompare(envelopeGainAt(edits, -5.0), 1.0f));
		QVERIFY(qFuzzyCompare(envelopeGainAt(edits, 500.0), gainDbToLinear(-6.f)));
		QVERIFY(!edits.isNeutral());
	}

	void theTextIsBoundedAndSorted()
	{
		ClipEdits edits;
		envelopeFromText(QStringLiteral("96:-6;0:0;48:-3"), &edits);
		QCOMPARE(edits.envelopeCount, 3);
		QCOMPARE(edits.envelope[0].tick, 0);
		QCOMPARE(edits.envelope[2].tick, 96);
		ClipEdits again;
		envelopeFromText(envelopeToText(edits), &again);
		QVERIFY(again == edits);
		QStringList many;
		for (int i = 0; i < MaxGainPoints + 8; ++i) { many.append(QStringLiteral("%1:0").arg(i)); }
		envelopeFromText(many.join(QLatin1Char(';')), &again);
		QCOMPARE(again.envelopeCount, MaxGainPoints);
	}

	void aMalformedTickIsDroppedInsteadOfLandingAtTickZero()
	{
		ClipEdits edits;
		// "oops" is not a tick: it used to convert to 0 and become a -24 dB point at the clip's
		// start, so the whole clip played 24 dB down. A damaged file keeps only the good point.
		envelopeFromText(QStringLiteral("oops:-24;48:0"), &edits);
		QCOMPARE(edits.envelopeCount, 1);
		QCOMPARE(edits.envelope[0].tick, 48);
		QCOMPARE(edits.envelope[0].gainDb, 0.f);
		envelopeFromText(QStringLiteral("99999999999:0"), &edits);
		QCOMPARE(edits.envelopeCount, 0);
	}

	void theClipElementCarriesItOnlyWhenThereIsOne()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = new SampleTrack(song);
		auto* clip = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		clip->changeLength(TimePos(192));
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement plain = clip->saveState(doc, root);
		QVERIFY2(!plain.hasAttribute(QStringLiteral("gainenv")), "a clip with no envelope wrote one");
		ClipEdits edits;
		edits.envelope[0] = {0, -12.f};
		edits.envelope[1] = {96, 0.f};
		edits.envelopeCount = 2;
		clip->setClipEdits(edits);
		const QDomElement shaped = clip->saveState(doc, root);
		auto* loaded = dynamic_cast<SampleClip*>(track->createClip(TimePos(0)));
		loaded->restoreState(shaped);
		QVERIFY(loaded->clipEdits() == edits);
	}

	void theCommandValidatesAndUndoes()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		auto* track = new SampleTrack(song);
		Clip* clip = track->createClip(TimePos(0));
		clip->changeLength(TimePos(192));
		const QString id = control::clipIdOf(clip);
		const ControlResult seeded = run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), id},
			{QStringLiteral("points"), QJsonArray{point(0, -12), point(96, -6)}}});
		QVERIFY2(seeded.ok, qPrintable(seeded.errorMessage));
		const ClipEdits before = clip->clipEdits();
		const ControlResult depthBefore = run(QStringLiteral("control.undo_depth"));
		QVERIFY(depthBefore.ok);

		// The points array is only schema-checked at the top level. A NaN point
		// must be refused by the element parser, without changing edits or undo.
		const double nan = std::numeric_limits<double>::quiet_NaN();
		QVERIFY(point(0, nan).value(QStringLiteral("gain_db")).isDouble());
		const ControlResult nonFinite = run(QStringLiteral("clip.gain_envelope_set"),
			{{QStringLiteral("clip"), id}, {QStringLiteral("points"), QJsonArray{point(0, nan)}}});
		QCOMPARE(nonFinite.ok, false);
		QCOMPARE(nonFinite.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(clip->clipEdits() == before);
		QCOMPARE(run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt(),
			depthBefore.result.value(QStringLiteral("depth")).toInt());

		// Range failures are staged in a local ClipEdits value. Even when a valid
		// point precedes an invalid one, a refusal must preserve the old envelope.
		const QVector<QJsonArray> outOfRange = {
			QJsonArray{point(193, 0)}, QJsonArray{point(96, 25)},
			QJsonArray{point(0, -24), point(193, 0)}};
		for (const QJsonArray& points : outOfRange)
		{
			const ControlResult rejected = run(QStringLiteral("clip.gain_envelope_set"),
				{{QStringLiteral("clip"), id}, {QStringLiteral("points"), points}});
			QVERIFY(!rejected.ok);
			QCOMPARE(rejected.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY(clip->clipEdits() == before);
		}

		// Array schemas do not validate their elements, so the handler must reject
		// malformed shapes and types instead of turning defaults into real edits.
		const QVector<QJsonArray> malformed = {
			QJsonArray{QJsonObject{}},
			QJsonArray{QJsonValue(QJsonValue::Null)},
			QJsonArray{QJsonValue(QStringLiteral("bad"))},
			QJsonArray{QJsonObject{{QStringLiteral("tick"), 0}}},
			QJsonArray{QJsonObject{{QStringLiteral("gain_db"), 0}}},
			QJsonArray{QJsonObject{{QStringLiteral("tick"), QStringLiteral("bad")},
				{QStringLiteral("gain_db"), QStringLiteral("bad")}}},
			QJsonArray{QJsonObject{{QStringLiteral("tick"), 1.5}, {QStringLiteral("gain_db"), 0}}},
			QJsonArray{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("gain_db"), QStringLiteral("bad")}}},
		};
		for (const QJsonArray& points : malformed)
		{
			const ControlResult rejected = run(QStringLiteral("clip.gain_envelope_set"),
				{{QStringLiteral("clip"), id}, {QStringLiteral("points"), points}});
			QVERIFY(!rejected.ok);
			QCOMPARE(rejected.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY(clip->clipEdits() == before);
		}

		const ControlResult set = run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), id},
			{QStringLiteral("points"), QJsonArray{point(96, -6), point(0, 0)}}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		const QJsonArray got = run(QStringLiteral("clip.gain_envelope_get"), {{QStringLiteral("clip"), id}}).result
			.value(QStringLiteral("points")).toArray();
		QCOMPARE(got.size(), 2);
		QCOMPARE(got.at(0).toObject().value(QStringLiteral("tick")).toInt(), 0);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(clip->clipEdits() == before);

		auto* instrument = Track::create(Track::Type::Instrument, song);
		Clip* midi = instrument->createClip(TimePos(0));
		QCOMPARE(run(QStringLiteral("clip.gain_envelope_set"), {{QStringLiteral("clip"), control::clipIdOf(midi)},
			{QStringLiteral("points"), QJsonArray()}}).errorKind, ControlErrorKind::Refused);
	}

	//! Luna cluster new-p22-7: a replace with the points the clip already has publishes no edit at
	//! all, so it must leave no step on the undo stack - the rule ControlRegistry::changedNothing
	//! states and note.resize (ControlCommandsNotes.cpp:367-385) already follows. Before the fix the
	//! handler checkpointed first and compared never, so one Ctrl+Z took back nothing.
	void aRepeatedEnvelopePublishesNoUndoStep()
	{
		Clip* clip = envelopeClip();
		const QString id = control::clipIdOf(clip);
		const QJsonArray points{point(0, -12), point(96, -6)};
		QVERIFY2(setPoints(id, points).ok, "seeding the envelope failed");
		const int depth = undoDepth();
		QVERIFY(depth >= 1);
		const ClipEdits seeded = clip->clipEdits();
		const ControlResult again = setPoints(id, points);
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(undoDepth(), depth);
		QVERIFY(clip->clipEdits() == seeded);
		QVERIFY2(!again.result.contains(QStringLiteral("__transaction")),
			"a replace that changed nothing still described an inverse");
	}

	//! The same points in another wire order are the same envelope: the handler sorts before it
	//! compares, so a reordered replace is a no-op too.
	void aReorderedButEqualEnvelopePublishesNoUndoStep()
	{
		Clip* clip = envelopeClip();
		const QString id = control::clipIdOf(clip);
		QVERIFY(setPoints(id, {point(0, -12), point(96, -6)}).ok);
		const int depth = undoDepth();
		QVERIFY(setPoints(id, {point(96, -6), point(0, -12)}).ok);
		QCOMPARE(undoDepth(), depth);
	}

	//! The Process menu's "Clear Gain Envelope" (ShellCommandMenus.cpp:221) sends [] for any clip,
	//! including one that has no envelope: an empty replace of an empty envelope is not an edit.
	void clearingAnEmptyEnvelopePublishesNoUndoStep()
	{
		Clip* clip = envelopeClip();
		const QString id = control::clipIdOf(clip);
		const int depth = undoDepth();
		QVERIFY(setPoints(id, QJsonArray()).ok);
		QCOMPARE(undoDepth(), depth);
		QCOMPARE(clip->clipEdits().envelopeCount, 0);
	}

	//! A real change is still ONE step and undo takes it back: the guard must not swallow edits.
	void aRealEnvelopeChangeStillRecordsOneStep()
	{
		Clip* clip = envelopeClip();
		const QString id = control::clipIdOf(clip);
		QVERIFY(setPoints(id, {point(0, -12), point(96, -6)}).ok);
		const int depth = undoDepth();
		const ClipEdits before = clip->clipEdits();
		const ControlResult changed = setPoints(id, {point(0, -3)});
		QVERIFY2(changed.ok, qPrintable(changed.errorMessage));
		QCOMPARE(undoDepth(), depth + 1);
		QCOMPARE(clip->clipEdits().envelopeCount, 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY(clip->clipEdits() == before);
		QCOMPARE(undoDepth(), depth);
	}

	//! Two points on one tick are a jump in the order given, so swapping them is a real change even
	//! though the clip holds the same ticks at the same gains in total.
	void swappingTheJumpAtOneTickIsARealChange()
	{
		Clip* clip = envelopeClip();
		const QString id = control::clipIdOf(clip);
		QVERIFY(setPoints(id, {point(48, 0), point(48, -6)}).ok);
		const int depth = undoDepth();
		QVERIFY(setPoints(id, {point(48, -6), point(48, 0)}).ok);
		QCOMPARE(undoDepth(), depth + 1);
		QCOMPARE(clip->clipEdits().envelope[0].gainDb, -6.f);
	}
};

QTEST_MAIN(ClipGainEnvelopeTest)
#include "ClipGainEnvelopeTest.moc"
