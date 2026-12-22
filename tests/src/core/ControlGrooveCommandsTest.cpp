/*
 * ControlGrooveCommandsTest.cpp - the groove.* command group's SURFACE
 *                                 (SPEC-zene-studio.md A11-A16, the release
 *                                 contract section 3.1, docs/GROOVE-POOL.md).
 *
 * The ENGINE arithmetic is held to account by tests/src/core/GrooveTemplateTest.cpp
 * with no Engine at all; this file holds the SURFACE to account: seven
 * registered commands with argument and result schemas, typed refusals that
 * change nothing, and - the part that is not optional - two inverses that
 * really work, of two DIFFERENT kinds (a clip edit reverses through the
 * MidiClip's own journal checkpoint, a pool edit through a recorded action
 * checkpoint that writes the captured <groove-pool> element back).
 *
 * The numbers are asserted, not the success of a call: the note positions and
 * velocities an apply or a quantise produces are read back through
 * roll.get_state and compared with the values the arithmetic must give, and the
 * pool is read back through groove.list. The end-to-end proof that an AGENT can
 * drive all of this over a real socket is the registered ctest
 * `ControlGrooveCommands` (tests/control-groove-commands.py).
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

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include "ControlEdit.h"
#include "ControlGrooveSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "GroovePool.h"
#include "GrooveTemplate.h"
#include "MidiClip.h"
#include "GrooveTestSupport.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;
using namespace groovetest;

namespace
{

/*! Re-issues the inverse the registry recorded for the LAST command and checks
 *  that a client can really drive it.
 *
 *  `control.undo` is registered with an EMPTY argument schema
 *  (ControlCommandsControl.cpp), so the record has to carry an empty argument
 *  object: the operation's own fields ('clip', 'name' / 'grid', 'seed') belong
 *  to the command that ran, and passed as the inverse's arguments they make the
 *  recorded command one the registry REFUSES ('unexpected property ...') - a
 *  record a client reads back from control.transactions and cannot replay. True
 *  when the record replayed and took its step back; \a why names what did not
 *  hold. */
bool replayRecordedInverse(const QString& command, QString* why)
{
	const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
	if (tx == nullptr)
	{
		*why = QStringLiteral("no transaction was recorded for '%1'").arg(command);
		return false;
	}
	const QString op = tx->inverse.value(QStringLiteral("op")).toString();
	const QJsonObject args = tx->inverse.value(QStringLiteral("args")).toObject();
	if (tx->command != command || op != QStringLiteral("control.undo"))
	{
		*why = QStringLiteral("the last record is '%1' with inverse '%2', not '%3' -> control.undo")
			.arg(tx->command, op, command);
		return false;
	}
	const QString recorded = QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact));
	// Replayed FIRST: the registry validates the arguments before any handler
	// runs, so this is where operation fields recorded as the inverse's
	// arguments show up as a record a client cannot drive.
	const ControlResult undone = run(op, args);
	if (!undone.ok)
	{
		*why = QStringLiteral("the recorded inverse '%1' could not be replayed with the record's own "
			"arguments %2: %3").arg(op, recorded, undone.errorMessage);
		return false;
	}
	if (!args.isEmpty())
	{
		*why = QStringLiteral("the recorded 'control.undo' for '%1' carries the operation's own fields "
			"as its arguments (%2); control.undo takes no arguments, so a record read back from "
			"control.transactions is not a command a client can re-issue").arg(command, recorded);
		return false;
	}
	if (undone.result.value(QStringLiteral("undone_command")).toString() != command)
	{
		*why = QStringLiteral("the replay undid '%1', not '%2'")
			.arg(undone.result.value(QStringLiteral("undone_command")).toString(), command);
		return false;
	}
	return true;
}

} // namespace

class ControlGrooveCommandsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	lmms::MidiClip* resolveClipForSnapshotTest(const QString& clipId)
	{
		lmms::control::ClipRef ref;
		lmms::ControlResult error;
		return lmms::control::resolveMidiClip(clipId, &ref, &error);
	}

	bool injectNullNote(lmms::MidiClip* clip)
	{
		// The product gates reject an empty clip only. Null entries cannot occur
		// through the public note writers, but are inserted here to exercise
		// the snapshot/count helper contract directly.
		if (clip == nullptr) { return false; }
		lmms::NoteVector& notes = const_cast<lmms::NoteVector&>(clip->notes());
		notes.insert(notes.begin() + 1, nullptr);
		return true;
	}

	void removeInjectedNullNote(lmms::MidiClip* clip)
	{
		if (clip == nullptr) { return; }
		lmms::NoteVector& notes = const_cast<lmms::NoteVector&>(clip->notes());
		const auto it = std::find(notes.begin(), notes.end(), nullptr);
		if (it != notes.end()) { notes.erase(it); }
		if (clip->notes().size() == 3) { clip->rearrangeAllNotes(); }
	}

	//! Every command of the group declares the contract's parts.
	void requiredCommandsAreRegistered()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QStringList mutating = {
			QStringLiteral("groove.extract"), QStringLiteral("groove.set"),
			QStringLiteral("groove.apply"), QStringLiteral("groove.quantize"),
			QStringLiteral("groove.remove"), QStringLiteral("groove.rename")};
		for (const QString& id : grooveIds())
		{
			QVERIFY2(registry->hasCommand(id), qPrintable(QStringLiteral("missing %1").arg(id)));
			const ControlCommand* cmd = registry->command(id);
			QVERIFY(cmd != nullptr);
			QCOMPARE(cmd->group, QStringLiteral("groove"));
			QVERIFY(!cmd->verb.isEmpty());
			QVERIFY(!cmd->description.isEmpty());
			QVERIFY(!cmd->argsSchema.isEmpty());
			QVERIFY(!cmd->resultSchema.isEmpty());
			QVERIFY2(cmd->requiresDecl.isEmpty(), qPrintable(id + " declares a requires excuse"));
			QCOMPARE(cmd->mutating, mutating.contains(id));
		}
	}

	//! The contract table classifies the group: six true_inverse rows (two on
	//! the clip's checkpoint, four on a recorded action) and one read-only row.
	void contractRowsClassifyTheGroup()
	{
		for (const QString& id : grooveIds())
		{
			const control::ReversibilityEntry* row = contractRow(id);
			QVERIFY2(row != nullptr, qPrintable(id + " has no contract row"));
			QVERIFY(!row->reason.isEmpty());
			QVERIFY(!row->mechanism.isEmpty());
			QCOMPARE(control::reversibilityClassName(row->cls),
				id == QStringLiteral("groove.list") ? QStringLiteral("not_mutating")
					: QStringLiteral("true_inverse"));
		}
		QVERIFY(contractRow(QStringLiteral("groove.apply"))->mechanism.contains(
			QStringLiteral("MidiClip checkpoint")));
		QVERIFY(contractRow(QStringLiteral("groove.extract"))->mechanism.contains(
			QStringLiteral("action checkpoint")));
	}

	/*! THE EXTRACTION RULE ON THE WIRE: a clip whose notes sit 3 / +2 / -2 / +3
	 *  ticks off a 12-tick grid, with velocities 120 / 80 / 100 / 100, must read
	 *  back as exactly those numbers relative to the clip's own mean velocity -
	 *  so the template is a shape, not a loudness. */
	void extractCapturesTheClipsFeel()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 9, 120));
		QVERIFY(addNote(clip, 62, 26, 80));
		QVERIFY(addNote(clip, 64, 34, 100));
		QVERIFY(addNote(clip, 65, 51, 100));

		const ControlResult extracted = run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("feel")},
				{QStringLiteral("grid"), 12}, {QStringLiteral("length"), 48}});
		QVERIFY2(extracted.ok, qPrintable(extracted.errorMessage));
		QCOMPARE(extracted.result.value(QStringLiteral("notes_read")).toInt(), 4);
		QCOMPARE(extracted.result.value(QStringLiteral("replaced")).toBool(), false);
		QCOMPARE(extracted.result.value(QStringLiteral("count")).toInt(), projectPool().size());
		QCOMPARE(namesInPool(), QStringList{QStringLiteral("feel")});
		const QVector<NoteAt> steps = stepsOf(QStringLiteral("feel"));
		QVERIFY2((steps == QVector<NoteAt>{{3, 100}, {-3, 120}, {2, 80}, {-2, 100}}),
			qPrintable(describe(steps)));

		// A second extract over the SAME name REPLACES it: the name is the key.
		const ControlResult again = run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("feel")},
				{QStringLiteral("grid"), 12}, {QStringLiteral("length"), 24}});
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("replaced")).toBool(), true);
		QCOMPARE(namesInPool(), QStringList{QStringLiteral("feel")});
		// The recorded inverse of a REPLACING extract is groove.set with the
		// template it replaced, not "remove the new one" - which would lose it.
		// Read from the registry's OWN record: the wire result carries no
		// "__transaction" (the registry strips it and records it).
		const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
		QVERIFY(tx != nullptr);
		QCOMPARE(tx->command, QStringLiteral("groove.extract"));
		QCOMPARE(tx->cls, QStringLiteral("true_inverse"));
		QCOMPARE(tx->reversible, true);
		QCOMPARE(tx->inverse.value(QStringLiteral("op")).toString(),
			QStringLiteral("groove.set"));
	}

	/*! THE APPLY IS REAL: the same groove written onto a clip that sits ON the
	 *  grid moves its notes to the groove's own ticks and velocities, and the
	 *  counts the result reports are the numbers that actually changed. */
	void applyMovesNotesReally()
	{
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("feel")},
				{QStringLiteral("length_ticks"), 48}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), feelSteps()}}).ok);

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		QVERIFY(addNote(clip, 62, 12, 100));
		QVERIFY(addNote(clip, 64, 24, 100));
		QVERIFY(addNote(clip, 65, 36, 100));
		QVERIFY((takeOf(clip) == QVector<NoteAt>{{0, 100}, {12, 100}, {24, 100}, {36, 100}}));

		const ControlResult applied = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("feel")}});
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QCOMPARE(applied.result.value(QStringLiteral("positions_moved")).toInt(), 4);
		QCOMPARE(applied.result.value(QStringLiteral("velocities_moved")).toInt(), 2);
		QCOMPARE(applied.result.value(QStringLiteral("notes_moved")).toInt(), 4);

		const QVector<NoteAt> after = takeOf(clip);
		QVERIFY2((after == QVector<NoteAt>{{3, 100}, {9, 120}, {26, 80}, {34, 100}}),
			qPrintable(describe(after)));
		// A second apply has nothing left to do - the groove is a fixed point.
		const ControlResult twice = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("feel")}});
		QVERIFY2(twice.ok, qPrintable(twice.errorMessage));
		QCOMPARE(twice.result.value(QStringLiteral("notes_moved")).toInt(), 0);
		QVERIFY(takeOf(clip) == after);
	}

	/*! THE REPLY SAYS WHICH JITTER IT USED. A jittered take is reproducible
	 *  from its seed, so the reply has to carry the amount and the seed that
	 *  produced it - the three values the resultSchema declares as
	 *  random_ticks / random_velocity / seed. Two directions are asserted: the
	 *  numbers asked for are the numbers reported, and an apply that asked for
	 *  no jitter reports the zeros it used rather than leaving the keys out.
	 *  The report is also held to being SUFFICIENT: an apply driven by nothing
	 *  but the numbers read back out of the reply lands on the same take. */
	void applyReportsTheJitterItUsed()
	{
		QVERIFY2(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("report")},
				{QStringLiteral("length_ticks"), 48}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), feelSteps()}}).ok,
			"the fixture groove was not written");
		const auto fourNotesOnGrid = []() {
			const QString clip = makeClip();
			if (clip.isEmpty()) { return clip; }
			if (!addNote(clip, 60, 0, 100) || !addNote(clip, 62, 12, 100)
				|| !addNote(clip, 64, 24, 100) || !addNote(clip, 65, 36, 100))
			{
				return QString();
			}
			return clip;
		};

		const QString jitteredClip = fourNotesOnGrid();
		QVERIFY2(!jitteredClip.isEmpty(), "the jitter fixture clip was not created");
		const ControlResult jittered = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), jitteredClip},
				{QStringLiteral("name"), QStringLiteral("report")},
				{QStringLiteral("random_ticks"), 6},
				{QStringLiteral("random_velocity"), 20},
				{QStringLiteral("seed"), 12345}});
		QVERIFY2(jittered.ok, qPrintable(jittered.errorMessage));
		// A key left out of the reply reads as -1 here, so an absent report
		// cannot pass as the zero it would otherwise default to.
		QCOMPARE(jittered.result.value(QStringLiteral("random_ticks")).toInt(-1), 6);
		QCOMPARE(jittered.result.value(QStringLiteral("random_velocity")).toInt(-1), 20);
		QCOMPARE(jittered.result.value(QStringLiteral("seed")).toInt(-1), 12345);
		const QVector<NoteAt> take = takeOf(jitteredClip);

		// The plain landing of the same notes: the jitter has to have done
		// something for "the reply reproduces the take" to mean anything.
		const QString plainClip = fourNotesOnGrid();
		QVERIFY2(!plainClip.isEmpty(), "the plain fixture clip was not created");
		const ControlResult plain = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), plainClip},
				{QStringLiteral("name"), QStringLiteral("report")}});
		QVERIFY2(plain.ok, qPrintable(plain.errorMessage));
		QVERIFY2(take != takeOf(plainClip),
			qPrintable(QStringLiteral("the jitter changed nothing: %1").arg(describe(take))));
		QCOMPARE(plain.result.value(QStringLiteral("random_ticks")).toInt(-1), 0);
		QCOMPARE(plain.result.value(QStringLiteral("random_velocity")).toInt(-1), 0);
		QCOMPARE(plain.result.value(QStringLiteral("seed")).toInt(-1), 0);

		// The report is SUFFICIENT: an apply driven by nothing but the numbers
		// read back out of the first reply lands on the same take.
		const QString replayClip = fourNotesOnGrid();
		QVERIFY2(!replayClip.isEmpty(), "the replay fixture clip was not created");
		const ControlResult replayed = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), replayClip},
				{QStringLiteral("name"), QStringLiteral("report")},
				{QStringLiteral("random_ticks"),
					jittered.result.value(QStringLiteral("random_ticks")).toInt(-1)},
				{QStringLiteral("random_velocity"),
					jittered.result.value(QStringLiteral("random_velocity")).toInt(-1)},
				{QStringLiteral("seed"),
					jittered.result.value(QStringLiteral("seed")).toInt(-1)}});
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QVERIFY2(takeOf(replayClip) == take,
			qPrintable(QStringLiteral("the reported jitter did not reproduce the take: %1 vs %2")
				.arg(describe(takeOf(replayClip)), describe(take))));
	}

	/*! THE QUANTISE IS REAL, and its two knobs are two different facts: the
	 *  strength is how far a note travels (an exact number at each setting) and
	 *  the humanise is a bounded, SEEDED jitter added afterwards. */
	void quantizeStrengthAndHumaniseAreMeasured()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 5, 90));
		QVERIFY(addNote(clip, 62, 17, 130));
		QVERIFY(addNote(clip, 64, 29, 110));
		QVERIFY(addNote(clip, 65, 41, 70));

		// Half strength onto a 12-tick grid: 5 -> 0 is -5, so 5 + round(-2.5) = 2.
		const ControlResult half = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("strength"), 0.5}});
		QVERIFY2(half.ok, qPrintable(half.errorMessage));
		QCOMPARE(half.result.value(QStringLiteral("positions_moved")).toInt(), 4);
		QCOMPARE(half.result.value(QStringLiteral("velocities_moved")).toInt(), 0);
		const QVector<NoteAt> halved = takeOf(clip);
		QVERIFY2((halved == QVector<NoteAt>{{2, 90}, {14, 130}, {26, 110}, {38, 70}}),
			qPrintable(describe(halved)));

		// Full strength then lands them on the grid exactly, leaving the
		// velocities alone (no humanise was asked for).
		QVERIFY(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("strength"), 1.0}}).ok);
		const QVector<NoteAt> exact = takeOf(clip);
		QVERIFY2((exact == QVector<NoteAt>{{0, 90}, {12, 130}, {24, 110}, {36, 70}}),
			qPrintable(describe(exact)));

		/*  THE HUMANISE IS A JITTER. Three claims, and no more: it is bounded by
		 *  the amount asked for; the SAME call on the SAME notes reproduces the
		 *  SAME take (the draw is a pure function of the seed and the note's
		 *  identity); and it is a FIXED POINT in position, because the timing
		 *  draw is pinned to the slot - while the velocity jitter, added to a
		 *  value that has moved, rolls again. "Reproducible" is asserted from a
		 *  RESET state, never as "idempotent". */
		const QJsonObject reset{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
			{QStringLiteral("strength"), 1.0}};
		const QJsonObject take{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
			{QStringLiteral("strength"), 1.0}, {QStringLiteral("humanise_ticks"), 3},
			{QStringLiteral("humanise_velocity"), 5}, {QStringLiteral("seed"), 7}};
		QVERIFY(run(QStringLiteral("groove.quantize"), take).ok);
		const QVector<NoteAt> humanised = takeOf(clip);
		QVERIFY2(humanised != exact, qPrintable(describe(humanised)));
		for (int index = 0; index < humanised.size(); ++index)
		{
			QVERIFY2(qAbs(humanised[index].position - exact[index].position) <= 3,
				qPrintable(describe(humanised)));
			QVERIFY2(qAbs(humanised[index].velocity - exact[index].velocity) <= 5,
				qPrintable(describe(humanised)));
		}
		// The timing draw is pinned to the slot, so a repeat leaves the positions
		// exactly where the first roll put them...
		QVERIFY(run(QStringLiteral("groove.quantize"), take).ok);
		const QVector<NoteAt> repeated = takeOf(clip);
		for (int index = 0; index < repeated.size(); ++index)
		{
			QCOMPARE(repeated[index].position, humanised[index].position);
		}
		// ... while the velocity jitter, added to a value that has moved, rolls.
		QVERIFY2(repeated != humanised, "the velocity jitter did not roll again");
		// A plain quantise puts the POSITIONS back on the grid. The velocities
		// keep the jitter - nothing puts a humanised velocity back - which is
		// exactly why "the same call on the same notes" is asserted below from a
		// second clip in an identical state rather than from a reset.
		QVERIFY(run(QStringLiteral("groove.quantize"), reset).ok);
		const QVector<NoteAt> back = takeOf(clip);
		for (int index = 0; index < back.size(); ++index)
		{
			QCOMPARE(back[index].position, exact[index].position);
		}
		// Reproduce: the same take on a clip built and quantised the same way.
		const QString other = onGridClip();
		QVERIFY2(!other.isEmpty(), "the second fixture clip was not created");
		QVERIFY2(takeOf(other) == exact, qPrintable(describe(takeOf(other))));
		QVERIFY(run(QStringLiteral("groove.quantize"), QJsonObject{
			{QStringLiteral("clip"), other}, {QStringLiteral("grid"), 12},
			{QStringLiteral("strength"), 1.0}, {QStringLiteral("humanise_ticks"), 3},
			{QStringLiteral("humanise_velocity"), 5}, {QStringLiteral("seed"), 7}}).ok);
		QVERIFY2(takeOf(other) == humanised,
			"the same seed on the same notes did not reproduce the take");
		// ... and a second seed, from the same state, is a second take.
		const QString third = onGridClip();
		QVERIFY2(!third.isEmpty(), "the third fixture clip was not created");
		QVERIFY(run(QStringLiteral("groove.quantize"), QJsonObject{
			{QStringLiteral("clip"), third}, {QStringLiteral("grid"), 12},
			{QStringLiteral("strength"), 1.0}, {QStringLiteral("humanise_ticks"), 3},
			{QStringLiteral("humanise_velocity"), 5}, {QStringLiteral("seed"), 8}}).ok);
		QVERIFY2(takeOf(third) != humanised, "a second seed produced the same take");
	}

	/*! THE WINDOW IS HALF-OPEN, SO 'start' MUST COME BEFORE 'end'. Both bounds
	 *  pass their own schema - `tickProperty()` is 0..INT_MAX - so a reversed
	 *  pair such as {start: 1000, end: 500} reached the filter, selected no note
	 *  at all, and the command reported SUCCESS having moved nothing after it had
	 *  already checkpointed the clip: a silent no-op that still cost an undo step.
	 *  It is a typed refusal now, taken before anything is journalled, which is
	 *  the rule the comp.* range check already applies (a reversed or empty range
	 *  is refused, never silently clamped - `ControlCommandsCompEdits.cpp:91`). */
	void quantizeRefusesAReversedWindow()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 5, 90));
		QVERIFY(addNote(clip, 62, 17, 130));
		const QVector<NoteAt> take = takeOf(clip);
		const int depth = Engine::projectJournal()->undoDepth();

		// Reversed: [1000, 500) holds no tick, and used to succeed as a no-op.
		const ControlResult reversed = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("start"), 1000}, {QStringLiteral("end"), 500}});
		QVERIFY2(!reversed.ok, "a reversed quantise window was accepted");
		QCOMPARE(reversed.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(reversed.errorMessage.contains(QStringLiteral("'start'")),
			qPrintable(reversed.errorMessage));
		QVERIFY2(reversed.errorMessage.contains(QStringLiteral("'end'")),
			qPrintable(reversed.errorMessage));
		// Refused BEFORE the checkpoint: the take is intact and no undo step was taken.
		QVERIFY2(takeOf(clip) == take, qPrintable(describe(takeOf(clip))));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth);

		// EMPTY windows are the same refusal: [12, 12), and an 'end' at or before
		// the default 'start' of 0.
		const ControlResult empty = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("start"), 12}, {QStringLiteral("end"), 12}});
		QCOMPARE(empty.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult oneSided = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("end"), 0}});
		QCOMPARE(oneSided.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(takeOf(clip) == take, qPrintable(describe(takeOf(clip))));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth);

		// A FORWARD window is untouched: it moves the one note inside it, takes
		// exactly one undo step, and that step is the one control.undo reverses.
		const ControlResult forward = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("start"), 0}, {QStringLiteral("end"), 12},
				{QStringLiteral("strength"), 1.0}});
		QVERIFY2(forward.ok, qPrintable(forward.errorMessage));
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{0, 90}, {17, 130}}),
			qPrintable(describe(takeOf(clip))));
		QCOMPARE(Engine::projectJournal()->undoDepth(), depth + 1);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(takeOf(clip) == take, qPrintable(describe(takeOf(clip))));
	}

	/*! THE SWING NEVER CROSSES THE MIDPOINT of its step: full swing delays an
	 *  odd-step note by HALF a step, rounded DOWN - on an odd grid such as 3,
	 *  lround would give 2 and land the note nearer the NEXT step (tick 5 of a
	 *  3/6 pair), which is a different groove, not a swing. */
	void swingStopsShortOfTheNextGridStep()
	{
		const QString odd = makeClip();
		QVERIFY2(!odd.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(odd, 60, 3, 100));
		QVERIFY(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), odd}, {QStringLiteral("grid"), 3},
				{QStringLiteral("strength"), 1.0}, {QStringLiteral("swing"), 1.0}}).ok);
		QCOMPARE(takeOf(odd)[0].position, 4);  // 3 + 3 / 2, not 3 + 2 = 5

		// Keep even-grid swing one tick before the nearest-step midpoint, so a
		// repeated quantise still selects the same odd step.
		const QString even = makeClip();
		QVERIFY2(!even.isEmpty(), "the second fixture clip was not created");
		QVERIFY(addNote(even, 60, 12, 100));
		QVERIFY(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), even}, {QStringLiteral("grid"), 12},
				{QStringLiteral("strength"), 1.0}, {QStringLiteral("swing"), 1.0}}).ok);
		QCOMPARE(takeOf(even)[0].position, 17);
	}

	//! A repeated full-strength swing must keep its first result instead of
	//! rounding the midpoint onto the following even grid step.
	void fullStrengthSwingDoesNotDriftWhenRepeated()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 12, 100));
		const QJsonObject args{{QStringLiteral("clip"), clip},
			{QStringLiteral("grid"), 12}, {QStringLiteral("strength"), 1.0},
			{QStringLiteral("swing"), 1.0}};

		QVERIFY(run(QStringLiteral("groove.quantize"), args).ok);
		const int first = takeOf(clip)[0].position;
		QVERIFY(run(QStringLiteral("groove.quantize"), args).ok);
		const int repeated = takeOf(clip)[0].position;
		QCOMPARE(repeated, first);
	}

	/*! THE QUANTISE REPORTS THE OPTIONS IT APPLIED. The reply carried grid /
	 *  strength / humanise / seed but omitted swing, mode, scope, start and end -
	 *  the settings that determined the targets and timing - so a caller could
	 *  not inspect them in the result, and the resultSchema omitted them too.
	 *  Absent options report their defaults (swing 0, mode 'nearest', scope
	 *  'clip', start 0, end INT_MAX), mirroring applyReportsTheJitterItUsed for
	 *  groove.apply above. */
	void quantizeReportsTheOptionsItApplied()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 1, 100));
		QVERIFY(addNote(clip, 62, 25, 100));
		QVERIFY(addNote(clip, 64, 49, 100));
		QVERIFY(run(QStringLiteral("note.select_where"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("filter"), QJsonObject{
				{QStringLiteral("key_min"), 62}, {QStringLiteral("key_max"), 62}}}}).ok);

		const ControlResult result = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 24},
				{QStringLiteral("swing"), 0.5}, {QStringLiteral("mode"), QStringLiteral("floor")},
				{QStringLiteral("scope"), QStringLiteral("selection")},
				{QStringLiteral("start"), 24}, {QStringLiteral("end"), 48}});
		QVERIFY2(result.ok, qPrintable(result.errorMessage));
		// A key left out of the reply reads as -1 / empty here, so an absent
		// report cannot pass as the value it would otherwise default to.
		QCOMPARE(result.result.value(QStringLiteral("swing")).toDouble(-1.0), 0.5);
		QCOMPARE(result.result.value(QStringLiteral("mode")).toString(), QStringLiteral("floor"));
		QCOMPARE(result.result.value(QStringLiteral("scope")).toString(), QStringLiteral("selection"));
		QCOMPARE(result.result.value(QStringLiteral("start")).toInt(-1), 24);
		QCOMPARE(result.result.value(QStringLiteral("end")).toInt(-1), 48);
		// floor sends 25 to step 1 (24); the odd step then takes the 0.5 swing (+6).
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{1, 100}, {30, 100}, {49, 100}}),
			qPrintable(describe(takeOf(clip))));

		const QString plainClip = makeClip();
		QVERIFY2(!plainClip.isEmpty(), "the defaults fixture clip was not created");
		QVERIFY(addNote(plainClip, 60, 1, 100));
		const ControlResult plain = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), plainClip}, {QStringLiteral("grid"), 24}});
		QVERIFY2(plain.ok, qPrintable(plain.errorMessage));
		QCOMPARE(plain.result.value(QStringLiteral("swing")).toDouble(-1.0), 0.0);
		QCOMPARE(plain.result.value(QStringLiteral("mode")).toString(), QStringLiteral("nearest"));
		QCOMPARE(plain.result.value(QStringLiteral("scope")).toString(), QStringLiteral("clip"));
		QCOMPARE(plain.result.value(QStringLiteral("start")).toInt(-1), 0);
		QCOMPARE(plain.result.value(QStringLiteral("end")).toInt(-1), 2147483647);

		const ControlCommand* cmd = ControlRegistry::instance()->command(QStringLiteral("groove.quantize"));
		QVERIFY(cmd != nullptr);
		const QJsonObject properties = cmd->resultSchema.value(QStringLiteral("properties")).toObject();
		const QStringList keys{QStringLiteral("swing"), QStringLiteral("mode"), QStringLiteral("scope"),
			QStringLiteral("start"), QStringLiteral("end")};
		for (const QString& key : keys)
		{
			QVERIFY2(properties.contains(key),
				qPrintable(QStringLiteral("resultSchema does not declare '%1'").arg(key)));
		}
	}

	//! A pool edit reverses through the RECORDED ACTION checkpoint: extract,
	//! rename and remove each come back off with one control.undo.
	void poolEditsAreReversibleThroughTheRecordedAction()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 5, 100));
		QVERIFY(addNote(clip, 62, 17, 100));

		QVERIFY(run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("be")},
				{QStringLiteral("grid"), 12}}).ok);
		QVERIFY(namesInPool().contains(QStringLiteral("be")));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(!namesInPool().contains(QStringLiteral("be")),
			"control.undo left the extracted groove in the pool");

		QVERIFY(run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("be")},
				{QStringLiteral("grid"), 12}}).ok);
		QVERIFY(run(QStringLiteral("groove.rename"),
			{{QStringLiteral("name"), QStringLiteral("be")},
				{QStringLiteral("to"), QStringLiteral("swing")}}).ok);
		QVERIFY(namesInPool().contains(QStringLiteral("swing")));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(!namesInPool().contains(QStringLiteral("swing")), "the rename did not come back");
		QVERIFY(namesInPool().contains(QStringLiteral("be")));

		QVERIFY(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), QStringLiteral("be")}}).ok);
		QVERIFY(!namesInPool().contains(QStringLiteral("be")));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QVERIFY2(namesInPool().contains(QStringLiteral("be")),
			"the removed groove did not come back");
		// The STEPS came back too: the recorded step writes the captured element.
		QVERIFY2((stepsOf(QStringLiteral("be"))[1] == NoteAt{5, 100}),
			qPrintable(describe(stepsOf(QStringLiteral("be")))));
		QVERIFY(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), QStringLiteral("be")}}).ok);
	}

	//! The inverse groove.remove ADVERTISES must restore the pool ORDER when a
	//! reader re-issues it by hand, not only when control.undo unwinds the
	//! recorded checkpoint. A groove.set replay APPENDS a groove the pool no
	//! longer holds (GroovePool::set), so removing the MIDDLE groove of three
	//! and replaying its inverse put the groove at the END - a different
	//! serialized order than the pool had before the removal.
	void removeInverseRestoresPoolOrderWhenReissued()
	{
		const QString first = QStringLiteral("ordfirst");
		const QString middle = QStringLiteral("ordmiddle");
		const QString last = QStringLiteral("ordlast");
		for (const QString& name : {first, middle, last})
		{
			run(QStringLiteral("groove.remove"), {{QStringLiteral("name"), name}});
			QVERIFY(projectPool().find(name) == nullptr);
		}
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), first}, {QStringLiteral("length_ticks"), 12},
				{QStringLiteral("step_ticks"), 12}}).ok);
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), middle}, {QStringLiteral("length_ticks"), 12},
				{QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), QJsonArray{QJsonObject{
					{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 2},
					{QStringLiteral("velocity"), 7}}}}}).ok);
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), last}, {QStringLiteral("length_ticks"), 12},
				{QStringLiteral("step_ticks"), 12}}).ok);
		const QStringList before = namesInPool();
		const int firstAt = before.indexOf(first);
		const int middleAt = before.indexOf(middle);
		const int lastAt = before.indexOf(last);
		QVERIFY(firstAt >= 0 && middleAt == firstAt + 1 && lastAt == middleAt + 1);

		// Remove the MIDDLE groove, then re-issue the advertised inverse
		// exactly as a client reading the record would: its op and its args.
		QVERIFY(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), middle}}).ok);
		QCOMPARE(namesInPool().size(), before.size() - 1);
		const ControlRegistry::Transaction* recorded =
			ControlRegistry::instance()->lastTransaction();
		QVERIFY(recorded != nullptr);
		const ControlRegistry::Transaction tx = *recorded;
		const QString op = tx.inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(!op.isEmpty(), "groove.remove advertised no inverse command");
		const ControlResult replayed =
			run(op, tx.inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(namesInPool(), before);
		QVERIFY2((stepsOf(middle) == QVector<NoteAt>{{2, 7}}),
			qPrintable(describe(stepsOf(middle))));

		// The same for the FIRST groove: an appended replay would move it to
		// the end even though the pool's remaining order never changed.
		QVERIFY(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), first}}).ok);
		const ControlRegistry::Transaction* recorded2 =
			ControlRegistry::instance()->lastTransaction();
		QVERIFY(recorded2 != nullptr);
		const ControlRegistry::Transaction tx2 = *recorded2;
		const QString op2 = tx2.inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(!op2.isEmpty(), "groove.remove advertised no inverse command");
		const ControlResult replayed2 =
			run(op2, tx2.inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed2.ok, qPrintable(replayed2.errorMessage));
		QCOMPARE(namesInPool(), before);

		for (const QString& name : {first, middle, last})
		{
			run(QStringLiteral("groove.remove"), {{QStringLiteral("name"), name}});
		}
	}

	//! A clip edit reverses through the CLIP's journal checkpoint: one
	//! control.undo restores every position and velocity the command moved.
	void clipEditsAreReversibleThroughTheClipCheckpoint()
	{
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("be")},
				{QStringLiteral("length_ticks"), 48}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), QJsonArray{QJsonObject{
					{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), -4},
					{QStringLiteral("velocity"), 25}}}}}).ok);

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 12, 100));
		QVERIFY(run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("be")}}).ok);
		// The groove's slot 1 says tick -4 and velocity 25, so a note at tick 12
		// with velocity 100 lands on tick 8 at velocity 25 - a target, not an offset.
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{8, 25}}), qPrintable(describe(takeOf(clip))));
		QVERIFY2(run(QStringLiteral("control.undo")).ok, "control.undo refused the groove edit");
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{12, 100}}), qPrintable(describe(takeOf(clip))));

		QVERIFY(addNote(clip, 62, 13, 100));
		QCOMPARE(takeOf(clip)[1].position, 13);
		QVERIFY(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("strength"), 1.0}}).ok);
		QCOMPARE(takeOf(clip)[1].position, 12);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(takeOf(clip)[1].position, 13);
	}

	/*! THE OPERATION'S FIELDS ARE NOT THE INVERSE'S ARGUMENTS. Both clip-editing
	 *  verbs record `control.undo`, a command with an EMPTY argument schema, and
	 *  both handed it the object they build for their own reply ('clip', 'name'
	 *  / 'grid', 'seed'). The record in control.transactions is what a client
	 *  reads back and re-issues - that is what a recorded inverse IS - and
	 *  re-issued with those fields the registry refuses it before any handler
	 *  runs ('unexpected property'). So the record is replayed here, once for
	 *  each of the two paths into the recorded inverse, and the take it must put
	 *  back is read through roll.get_state rather than taken on trust. */
	void clipEditInversesAreReplayableUndo()
	{
		QVERIFY2(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("pin")},
				{QStringLiteral("length_ticks"), 48}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), QJsonArray{QJsonObject{
					{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), -4},
					{QStringLiteral("velocity"), 25}}}}}).ok,
			"groove.set refused the fixture groove");

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 12, 100));
		const QVector<NoteAt> untouched = takeOf(clip);
		QVERIFY2(run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("pin")}}).ok,
			"groove.apply refused the fixture groove");
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{8, 25}}), qPrintable(describe(takeOf(clip))));
		QString why;
		QVERIFY2(replayRecordedInverse(QStringLiteral("groove.apply"), &why), qPrintable(why));
		QVERIFY2(takeOf(clip) == untouched, qPrintable(describe(takeOf(clip))));

		// The SECOND path into the same recorded inverse: an off-grid note a
		// quantise really moves, so the replay has something to put back.
		const QString offGrid = makeClip();
		QVERIFY2(!offGrid.isEmpty(), "the second fixture clip was not created");
		QVERIFY(addNote(offGrid, 62, 13, 100));
		const QVector<NoteAt> beforeQuantise = takeOf(offGrid);
		QVERIFY2(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), offGrid}, {QStringLiteral("grid"), 12},
				{QStringLiteral("strength"), 1.0}}).ok, "groove.quantize refused the fixture clip");
		QCOMPARE(takeOf(offGrid)[0].position, 12);
		QVERIFY2(replayRecordedInverse(QStringLiteral("groove.quantize"), &why), qPrintable(why));
		QVERIFY2(takeOf(offGrid) == beforeQuantise, qPrintable(describe(takeOf(offGrid))));
	}

	/*! THE RENAME REPORTS THE GROOVE AS IT NOW IS: the touched groove's own
	 *  read-back carries the NEW name, not the name it had before the rename
	 *  ('renamed_to' already did). */
	void renameReportsTheGrooveUnderItsNewName()
	{
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("before")},
				{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), QJsonArray{QJsonObject{
					{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 2},
					{QStringLiteral("velocity"), 4}}}}}).ok);
		const ControlResult renamed = run(QStringLiteral("groove.rename"),
			{{QStringLiteral("name"), QStringLiteral("before")},
				{QStringLiteral("to"), QStringLiteral("after")}});
		QVERIFY2(renamed.ok, qPrintable(renamed.errorMessage));
		QCOMPARE(renamed.result.value(QStringLiteral("renamed")).toString(), QStringLiteral("before"));
		QCOMPARE(renamed.result.value(QStringLiteral("renamed_to")).toString(), QStringLiteral("after"));
		QCOMPARE(renamed.result.value(QStringLiteral("groove")).toObject()
			.value(QStringLiteral("name")).toString(), QStringLiteral("after"));
		// ... and it is the groove in the pool, read back independently.
		const ControlResult listed = run(QStringLiteral("groove.list"),
			{{QStringLiteral("name"), QStringLiteral("after")}});
		QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
		QCOMPARE(listed.result.value(QStringLiteral("groove")).toObject()
			.value(QStringLiteral("name")).toString(), QStringLiteral("after"));
		QVERIFY(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), QStringLiteral("after")}}).ok);
	}

	//! An overlong name is REFUSED on the wire by every command that writes one. It
	//! is never truncated onto the 64-character groove it begins with: that would
	//! overwrite the groove, or rename onto it, under a name nobody typed.
	void overlongNamesAreRefusedOnTheWire()
	{
		const QString prefix(GrooveTemplate::MaxNameLength, QLatin1Char('g'));
		const QString overlong = prefix + QStringLiteral("-two");

		// groove.rename: the overlong target would be stored as 'prefix', a name that
		// does not exist yet, instead of being refused.
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("swing")},
				{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12}}).ok);
		QCOMPARE(run(QStringLiteral("groove.rename"),
			{{QStringLiteral("name"), QStringLiteral("swing")}, {QStringLiteral("to"), overlong}})
			.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(namesInPool().contains(QStringLiteral("swing")), "the refused rename moved swing");
		QVERIFY2(!namesInPool().contains(prefix), "the overlong rename stored a truncated name");
	}

	//! groove.set and groove.extract under an overlong name are refused, so they
	//! cannot replace the 64-character groove the name begins with.
	void overlongNamesAreRefusedOnSetAndExtract()
	{
		const QString prefix(GrooveTemplate::MaxNameLength, QLatin1Char('g'));
		const QString overlong = prefix + QStringLiteral("-two");
		const QJsonArray oneStep{QJsonObject{
			{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 2},
			{QStringLiteral("velocity"), 4}}};

		// groove.set and groove.extract under the overlong name would replace the
		// 64-character groove beside it. Both are refused, and nothing is written.
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), prefix}, {QStringLiteral("length_ticks"), 12},
				{QStringLiteral("step_ticks"), 12}, {QStringLiteral("steps"), oneStep}}).ok);
		const ControlResult before = run(QStringLiteral("groove.list"),
			{{QStringLiteral("name"), prefix}});
		QVERIFY(before.ok);

		const QJsonArray otherStep{QJsonObject{
			{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), -2},
			{QStringLiteral("velocity"), 9}}};
		QCOMPARE(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), overlong}, {QStringLiteral("length_ticks"), 12},
				{QStringLiteral("step_ticks"), 12}, {QStringLiteral("steps"), otherStep}})
			.errorKind, ControlErrorKind::InvalidArgs);

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 5, 100));
		QVERIFY(addNote(clip, 62, 17, 100));
		QCOMPARE(run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), overlong},
				{QStringLiteral("grid"), 12}}).errorKind, ControlErrorKind::InvalidArgs);

		const ControlResult after = run(QStringLiteral("groove.list"),
			{{QStringLiteral("name"), prefix}});
		QVERIFY(after.ok);
		QVERIFY2(after.result == before.result,
			"an overlong name changed the groove it would have truncated onto");
		QVERIFY2(!namesInPool().contains(overlong), "an overlong name was stored");
	}

	//! Every refusal is typed, and changes nothing - not the pool, not a clip.
	void refusalsAreTypedAndChangeNothing()
	{
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("keep")},
				{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), QJsonArray{QJsonObject{
					{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 2},
					{QStringLiteral("velocity"), 4}}}}}).ok);
		const int poolSize = namesInPool().size();

		// A step past half the slot width, an out-of-range slot, a misaligned
		// length, an empty name: every one typed, and none of them written.
		QCOMPARE(run(QStringLiteral("groove.set"), QJsonObject{
			{QStringLiteral("name"), QStringLiteral("bad")},
			{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
			{QStringLiteral("steps"), QJsonArray{QJsonObject{
				{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 9}}}}})
			.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.set"), QJsonObject{
			{QStringLiteral("name"), QStringLiteral("bad")},
			{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
			{QStringLiteral("steps"), QJsonArray{QJsonObject{
				{QStringLiteral("slot"), 4}, {QStringLiteral("timing"), 0}}}}})
			.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.set"), QJsonObject{
			{QStringLiteral("name"), QString()}, {QStringLiteral("length_ticks"), 12},
			{QStringLiteral("step_ticks"), 12}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.set"), QJsonObject{
			{QStringLiteral("name"), QStringLiteral("bad")},
			{QStringLiteral("length_ticks"), 12}, {QStringLiteral("step_ticks"), 12},
			{QStringLiteral("steps"), QJsonArray{QJsonObject{
				{QStringLiteral("slot"), 0}, {QStringLiteral("velocity"), -2}}}}})
			.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.set"), QJsonObject{
			{QStringLiteral("name"), QStringLiteral("bad")},
			{QStringLiteral("length_ticks"), 13},
			{QStringLiteral("step_ticks"), 12}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.list"),
			{{QStringLiteral("name"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("groove.remove"),
			{{QStringLiteral("name"), QStringLiteral("nope")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("groove.rename"),
			{{QStringLiteral("name"), QStringLiteral("nope")},
				{QStringLiteral("to"), QStringLiteral("other")}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), QStringLiteral("clip-9999")},
				{QStringLiteral("name"), QStringLiteral("keep")}}).errorKind,
			ControlErrorKind::NotFound);
		// A non-MIDI clip and a MIDI clip with no notes: two facts, both typed.
		const QString sample = makeClip(QStringLiteral("sample"));
		QCOMPARE(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), sample}, {QStringLiteral("grid"), 12}}).errorKind,
			ControlErrorKind::Refused);
		const QString empty = makeClip();
		QCOMPARE(run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), empty}, {QStringLiteral("name"), QStringLiteral("nothing")},
				{QStringLiteral("grid"), 12}}).errorKind, ControlErrorKind::Refused);
		QCOMPARE(run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), empty},
				{QStringLiteral("name"), QStringLiteral("keep")}}).errorKind,
			ControlErrorKind::Refused);
		// 'strength' outside 0..1 is refused rather than clamped.
		const QString clip = makeClip();
		QVERIFY(addNote(clip, 60, 5, 100));
		QCOMPARE(run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("keep")},
				{QStringLiteral("strength"), 5.0}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("humanise_ticks"), 40}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("mode"), QStringLiteral("sideways")}}).errorKind,
			ControlErrorKind::InvalidArgs);
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{5, 100}}), qPrintable(describe(takeOf(clip))));
		QCOMPARE(namesInPool().size(), poolSize);
		QVERIFY(projectPool().find(QStringLiteral("bad")) == nullptr);
	}

	/*! A null entry must not shift the snapshot of the following notes.
	 *
	 *  The clip is ordered before the Groove, then only its second real note is
	 *  changed. With the old compaction, that note compared against the first
	 *  note's before-state and both counts became wrong. */
	void nullNoteDoesNotShiftSnapshotCounts()
	{
		const QString clipId = makeClip();
		QVERIFY2(!clipId.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clipId, 60, 0, 100));
		QVERIFY(addNote(clipId, 62, 12, 100));
		QVERIFY(addNote(clipId, 64, 24, 100));
		lmms::MidiClip* clip = resolveClipForSnapshotTest(clipId);
		QVERIFY(clip != nullptr);
		QVERIFY(injectNullNote(clip));

		const lmms::control::NoteSnapshot before =
			lmms::control::snapshotNotes(*clip);
		const lmms::Note* moved = clip->notes()[2];
		QVERIFY(moved != nullptr);
		if (moved != nullptr) {
			const_cast<lmms::Note*>(moved)->setPos(lmms::TimePos(24));
			const_cast<lmms::Note*>(moved)->setVolume(90);
		}
		QJsonObject result;
		lmms::control::addMoveCounts(before, *clip, &result);
		removeInjectedNullNote(clip);
		QCOMPARE(result.value(QStringLiteral("positions_moved")).toInt(), 1);
		QCOMPARE(result.value(QStringLiteral("velocities_moved")).toInt(), 1);
		QCOMPARE(result.value(QStringLiteral("notes_moved")).toInt(), 1);
		QCOMPARE(static_cast<int>(before.positions.size()), 4);
		QCOMPARE(static_cast<int>(before.velocities.size()), 4);
		QCOMPARE(before.positions[2], static_cast<tick_t>(12));
		QCOMPARE(before.velocities[2], 100);
		QCOMPARE(before.positions[3], static_cast<tick_t>(24));
		QCOMPARE(before.velocities[3], 100);
	}

	/*! After rearrangeAllNotes(), a reversed note order must still compare
	 *  each note with its own before-state, not with the note now at its old
	 *  index. The notes cross positions without any position itself changing,
	 *  so all six move counts must remain zero. */
	void reorderedNotesStillCompareByIdentity()
	{
		const QString clipId = makeClip();
		QVERIFY2(!clipId.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clipId, 60, 0, 100));
		QVERIFY(addNote(clipId, 62, 12, 110));
		QVERIFY(addNote(clipId, 64, 24, 120));
		lmms::MidiClip* clip = resolveClipForSnapshotTest(clipId);
		QVERIFY(clip != nullptr);

		const lmms::control::NoteSnapshot before =
			lmms::control::snapshotNotes(*clip);
		QCOMPARE(static_cast<int>(before.positions.size()), 3);
		QCOMPARE(static_cast<int>(before.velocities.size()), 3);
		if (clip != nullptr && clip->notes().size() == 3) {
			lmms::NoteVector& notes = const_cast<lmms::NoteVector&>(clip->notes());
			std::swap(notes[0], notes[2]);
		}

		QJsonObject result;
		lmms::control::addMoveCounts(before, *clip, &result);
		QCOMPARE(result.value(QStringLiteral("positions_moved")).toInt(), 0);
		QCOMPARE(result.value(QStringLiteral("velocities_moved")).toInt(), 0);
		QCOMPARE(result.value(QStringLiteral("notes_moved")).toInt(), 0);
		if (clip != nullptr) { clip->rearrangeAllNotes(); }
	}

	/*! Two distinct notes carrying the same ID (a duplicate accepted from a
	 *  project file, Note.cpp's setId path) must each compare against their
	 *  OWN before-state. A lookup keyed by ID alone finds the first note's
	 *  entry for the second note and reports a move that never occurred;
	 *  keying by the note object itself cannot confuse them, even after the
	 *  list is rearranged. */
	void duplicateNoteIdsStillCompareByObject()
	{
		const QString clipId = makeClip();
		QVERIFY2(!clipId.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clipId, 60, 0, 100));
		QVERIFY(addNote(clipId, 62, 12, 100));
		lmms::MidiClip* clip = resolveClipForSnapshotTest(clipId);
		QVERIFY(clip != nullptr);
		const int duplicateId = 424242;
		if (clip != nullptr && clip->notes().size() == 2
			&& clip->notes()[0] != nullptr && clip->notes()[1] != nullptr) {
			const_cast<lmms::Note*>(clip->notes()[0])->setId(duplicateId);
			const_cast<lmms::Note*>(clip->notes()[1])->setId(duplicateId);
		}

		const lmms::control::NoteSnapshot before =
			lmms::control::snapshotNotes(*clip);
		if (clip != nullptr && clip->notes().size() == 2) {
			lmms::NoteVector& notes = const_cast<lmms::NoteVector&>(clip->notes());
			std::swap(notes[0], notes[1]);
		}

		QJsonObject result;
		lmms::control::addMoveCounts(before, *clip, &result);
		if (clip != nullptr) { clip->rearrangeAllNotes(); }
		QCOMPARE(result.value(QStringLiteral("positions_moved")).toInt(), 0);
		QCOMPARE(result.value(QStringLiteral("velocities_moved")).toInt(), 0);
		QCOMPARE(result.value(QStringLiteral("notes_moved")).toInt(), 0);
	}

	/*! THE PROJECT FILE, and the rule that makes an absence meaningful: the pool
	 *  is written ONLY when it holds a groove, and a project whose file carries
	 *  no <groove-pool> element loads into an EMPTY pool. */
	void theProjectFileCarriesThePoolAndAnAbsentElementClearsIt()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 5, 100));
		QVERIFY(addNote(clip, 62, 26, 100));
		const int poolBefore = projectPool().size();
		QVERIFY(run(QStringLiteral("groove.extract"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("saved")},
				{QStringLiteral("grid"), 12}, {QStringLiteral("length"), 48}}).ok);
		QCOMPARE(projectPool().size(), poolBefore + 1);
		QVERIFY(projectPool().find(QStringLiteral("saved")) != nullptr);

		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("groove.mmp"));
		QVERIFY2(Engine::getSong()->saveProjectFile(path), "the project could not be written");

		QFile file(path);
		QVERIFY(file.open(QIODevice::ReadOnly));
		const QString text = QString::fromUtf8(file.readAll());
		file.close();
		QVERIFY2(text.contains(QStringLiteral("<groove-pool")),
			"the saved project carries no groove-pool element");

		// The negative control: drop the element and the pool has to come back
		// EMPTY, not holding what the previous project left behind.
		const QString stripped = dir.filePath(QStringLiteral("no-groove.mmp"));
		QVERIFY(rewriteWithoutGroovePool(path, stripped));

		Engine::getSong()->loadProject(stripped);
		QVERIFY2(projectPool().empty(),
			"a project with no <groove-pool> element left the previous project's grooves behind");

		// ... and the element that IS there restores the groove exactly.
		Engine::getSong()->loadProject(path);
		QCOMPARE(projectPool().size(), poolBefore + 1);
		const GrooveTemplate* restored = projectPool().find(QStringLiteral("saved"));
		QVERIFY2(restored != nullptr, "the saved groove did not come back");
		QCOMPARE(restored->slotCount(), 4);
		const QVector<NoteAt> steps = stepsOf(QStringLiteral("saved"));
		QVERIFY2((steps == QVector<NoteAt>{{5, 100}, {0, -1}, {2, 100}, {0, -1}}),
			qPrintable(describe(steps)));
	}

	/*! notes_moved COUNTS NOTES, not the larger of two counts. A groove that
	 *  pulls one note's POSITION onto the grid while it pulls a DIFFERENT
	 *  note's VELOCITY to the slot's has moved two notes: one is reported under
	 *  positions_moved and the other under velocities_moved, and the two notes
	 *  have nothing to do with each other.
	 *
	 *  The fixture is built so the clip's order does not change, so the counts
	 *  are about the union and not about which note sits at which index.  150
	 *  ticks is in slot 2, not slot 1: absoluteSlotOf rounds the half up, so the
	 *  note sits at 192 already by the grid and leaves from 150.
	 *  - groove: length 384 / step 96, slots 40 / 120 / 40, all timings 0.
	 *  - key 60 @ 0 vel 40: slot 0 wants tick 0 and velocity 40 - untouched.
	 *  - key 64 @ 150 vel 40: slot 2 wants tick 192 and velocity 40, so its
	 *    POSITION travels 150 -> 192 and its velocity is already right.
	 *  - key 62 @ 192 vel 100: slot 2 wants tick 192 and velocity 40, so its
	 *    position is already right and its VELOCITY travels 100 -> 40.
	 *  Both travellers land in slot 2; the clip still sorts them key-descending
	 *  (64 before 62) exactly as it did before, so the note at each index is
	 *  the same note before and after. */
	void notesMovedIsTheUnionOfBothKindsOfChange()
	{
		QVERIFY(run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("split")},
				{QStringLiteral("length_ticks"), 384}, {QStringLiteral("step_ticks"), 96},
				{QStringLiteral("steps"), QJsonArray{
					QJsonObject{{QStringLiteral("slot"), 0}, {QStringLiteral("timing"), 0},
						{QStringLiteral("velocity"), 40}},
					QJsonObject{{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), 0},
						{QStringLiteral("velocity"), 120}},
					QJsonObject{{QStringLiteral("slot"), 2}, {QStringLiteral("timing"), 0},
						{QStringLiteral("velocity"), 40}},
					QJsonObject{{QStringLiteral("slot"), 3}, {QStringLiteral("timing"), 0},
						{QStringLiteral("velocity"), 40}}}}}).ok);

		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 40));
		QVERIFY(addNote(clip, 64, 150, 40));
		QVERIFY(addNote(clip, 62, 192, 100));

		const ControlResult applied = run(QStringLiteral("groove.apply"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("name"), QStringLiteral("split")}});
		QVERIFY2(applied.ok, qPrintable(applied.errorMessage));
		QVERIFY2((takeOf(clip) == QVector<NoteAt>{{0, 40}, {192, 40}, {192, 40}}),
			qPrintable(describe(takeOf(clip))));

		// Two notes moved, each in one of the two ways, on two different notes.
		QCOMPARE(applied.result.value(QStringLiteral("positions_moved")).toInt(), 1);
		QCOMPARE(applied.result.value(QStringLiteral("velocities_moved")).toInt(), 1);
		QCOMPARE(applied.result.value(QStringLiteral("notes_moved")).toInt(), 2);
	}

	/*! A FRACTIONAL tick is refused, not truncated to the whole part. Every tick
	 *  argument is declared through tickProperty()/integerProperty(), which
	 *  ControlSchema's integer check rejects unless the value is whole, and the
	 *  registry validates the arguments BEFORE the handler runs - so the number
	 *  never reaches readTicks to be cast.
	 *
	 *  The refusals have to change nothing, which is the part that matters: a
	 *  groove of a fractional length is not created and a clip is not touched. */
	void fractionalTickArgumentsAreRefused()
	{
		const QString clip = makeClip();
		QVERIFY2(!clip.isEmpty(), "the fixture clip was not created");
		QVERIFY(addNote(clip, 60, 0, 100));
		const QVector<NoteAt> beforeTake = takeOf(clip);
		const int groovesBefore = projectPool().size();

		// length_ticks is read by readTicks, and 12.5 is a whole-tick argument
		// that is not whole.
		const ControlResult fracLength = run(QStringLiteral("groove.set"),
			{{QStringLiteral("name"), QStringLiteral("fractional")},
				{QStringLiteral("length_ticks"), 12.5}, {QStringLiteral("step_ticks"), 12},
				{QStringLiteral("steps"), feelSteps()}});
		QVERIFY2(!fracLength.ok, "a fractional length_ticks was accepted");
		QCOMPARE(fracLength.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(projectPool().find(QStringLiteral("fractional")) == nullptr,
			"a groove of a fractional length was created");

		// The same through groove.quantize's grid, and through its humanise.
		const ControlResult fracGrid = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 1.5}});
		QVERIFY2(!fracGrid.ok, "a fractional quantise grid was accepted");
		QCOMPARE(fracGrid.errorKind, ControlErrorKind::InvalidArgs);

		const ControlResult fracHumanise = run(QStringLiteral("groove.quantize"),
			{{QStringLiteral("clip"), clip}, {QStringLiteral("grid"), 12},
				{QStringLiteral("humanise_ticks"), 1.5}});
		QVERIFY2(!fracHumanise.ok, "a fractional humanise_ticks was accepted");
		QCOMPARE(fracHumanise.errorKind, ControlErrorKind::InvalidArgs);

		// Nothing above reached the clip or the pool.
		QCOMPARE(projectPool().size(), groovesBefore);
		QVERIFY2(takeOf(clip) == beforeTake,
			qPrintable(QStringLiteral("a refused fractional argument changed the clip: %1")
				.arg(describe(takeOf(clip)))));
	}

	//! A fractional step field (slot/timing/velocity) inside groove.set's
	//! steps[] is refused, not truncated toward zero into a different step.
	void fractionalStepFieldsAreRefused()
	{
		const int groovesBefore = projectPool().size();
		const auto setWithStep = [](const QJsonObject& step) {
			return run(QStringLiteral("groove.set"),
				{{QStringLiteral("name"), QStringLiteral("fracstep")},
					{QStringLiteral("length_ticks"), 48}, {QStringLiteral("step_ticks"), 12},
					{QStringLiteral("steps"), QJsonArray{step}}});
		};
		const QVector<QJsonObject> fractionalSteps{
			{{QStringLiteral("slot"), 1.8}, {QStringLiteral("timing"), 3},
				{QStringLiteral("velocity"), 100}},
			{{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), 2.5},
				{QStringLiteral("velocity"), 100}},
			{{QStringLiteral("slot"), 1}, {QStringLiteral("timing"), 3},
				{QStringLiteral("velocity"), 100.5}},
			{{QStringLiteral("slot"), -0.5}, {QStringLiteral("timing"), 3},
				{QStringLiteral("velocity"), 100}},
		};
		for (const QJsonObject& step : fractionalSteps)
		{
			const ControlResult refused = setWithStep(step);
			QVERIFY2(!refused.ok, "a fractional step field was accepted");
			QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
			QVERIFY2(projectPool().find(QStringLiteral("fracstep")) == nullptr,
				"a groove with a truncated fractional step was written");
			QCOMPARE(projectPool().size(), groovesBefore);
		}
	}
};

QTEST_GUILESS_MAIN(ControlGrooveCommandsTest)
#include "ControlGrooveCommandsTest.moc"
