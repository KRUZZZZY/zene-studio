/*
 * NoteCurvesAcrossTest.cpp - a note's pitch curve and one note edit over several clips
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

/*! ED-122 / ED-078 (0.5.0 L07): note.pitch_curve_set / get (the note's DetuningHelper curve: points,
 *  validation, one undo step, the note's element round trip, a copied note not sharing the new curve)
 *  and note.across (one command over several clips, one undo step for all, a refused command or an
 *  unknown clip changing nothing, a clip with nothing to do reported). */

#include <QtTest>

#include <limits>
#include <algorithm>

#include <QDomDocument>
#include <QJsonArray>
#include <QJsonDocument>

#include "BasicFilters.h"
#include "Note.h"
#include "PlayHandle.h"
#include "Track.h"
#define private public
#include "NotePlayHandle.h"
#undef private

#include "AutomationClip.h"
#include "ClipLinks.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "DetuningHelper.h"
#include "Engine.h"
#include "InstrumentFunctions.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

QList<int> keysOf(const MidiClip* clip)
{
	QList<int> out;
	for (const Note* note : clip->notes()) { out << note->key(); }
	return out;
}

QList<int> shapeOf(const MidiClip* clip)
{
	QList<int> out;
	for (const Note* note : clip->notes()) { out << note->pos().getTicks() << note->length().getTicks(); }
	return out;
}

QList<bool> selectionOf(const MidiClip* clip)
{
	QList<bool> out;
	for (const Note* note : clip->notes()) { out << note->selected(); }
	return out;
}

QJsonObject scaleTwice(const QJsonArray& clips)
{
	return {{QStringLiteral("clips"), clips}, {QStringLiteral("command"), QStringLiteral("note.scale")},
		{QStringLiteral("args"), QJsonObject{{QStringLiteral("scope"), QStringLiteral("clip")}, {QStringLiteral("time_factor"), 2.0}}}};
}

} // namespace

class NoteCurvesAcrossTest : public QObject
{
	Q_OBJECT

private:
	InstrumentTrack* m_track = nullptr;

	MidiClip* clipWith(int position, std::initializer_list<int> keys)
	{
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(position)));
		int at = 0;
		for (const int key : keys) { clip->addNote(Note(TimePos(24), TimePos(at += 24), key), false); }
		clip->rearrangeAllNotes();
		return clip;
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		NotePlayHandleManager::init();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::getSong()->clearProject();
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		m_track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	}

	void aNoteCarriesItsOwnPitchCurve()
	{
		MidiClip* clip = clipWith(0, {60});
		const QString id = control::clipIdOf(clip);
		const QString note = control::noteIdOf(clip->notes().front());
		const QJsonArray bend{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("semitones"), 0.0}},
			QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("semitones"), 2.0}}};
		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), id}, {QStringLiteral("note"), note},
			{QStringLiteral("points"), bend}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		const Note* bent = clip->notes().front();
		QVERIFY(bent->detuning() != nullptr && bent->detuning()->hasAutomation());
		QCOMPARE(bent->detuning()->automationClip()->valueAt(TimePos(6)), 1.f);  // linear between
		QCOMPARE(run(QStringLiteral("note.pitch_curve_get"), {{QStringLiteral("clip"), id}, {QStringLiteral("note"), note}})
			.result.value(QStringLiteral("points")).toArray().size(), 2);

		// The note's element carries it: a copy restored from it has the same curve.
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("root"));
		const QDomElement saved = clip->notes().front()->saveState(doc, root);
		Note loaded;
		loaded.restoreState(saved);
		QVERIFY(loaded.detuning() != nullptr && loaded.detuning()->hasAutomation());

		QVERIFY(run(QStringLiteral("control.undo")).ok);
		const Note* restored = clip->notes().front();
		QVERIFY(restored->detuning() == nullptr || !restored->detuning()->hasAutomation());
		QCOMPARE(run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), id}, {QStringLiteral("note"), note},
			{QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("semitones"), 61.0}}}}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	//! A saved element restored into the SAME note: what the element does not carry
	//! must be gone, exactly as a fresh Note loaded from it would be. The element
	//! saved before the curve has no detuning child, and loadSettings() resets every
	//! other optional field on absence - the curve was the one that stayed attached.
	void restoringACurveFreeElementDropsTheCurve()
	{
		MidiClip* clip = clipWith(0, {60});
		Note* note = clip->notes().front();
		QDomDocument doc;
		QDomElement root = doc.createElement(QStringLiteral("notes"));
		const QDomElement saved = note->saveState(doc, root);
		QVERIFY2(!saved.hasChildNodes(), "a note with no curve saves no child element");

		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("note"), control::noteIdOf(note)}, {QStringLiteral("points"), QJsonArray{
				QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("semitones"), 0.0}},
				QJsonObject{{QStringLiteral("tick"), 12}, {QStringLiteral("semitones"), 2.0}}}}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QVERIFY(note->hasDetuningInfo());

		Note fresh;  // what the saved element means
		fresh.restoreState(saved);
		note->restoreState(saved);
		QVERIFY2(!note->hasDetuningInfo(), "the restored note still carries the pitch curve");
		QVERIFY2(note->detuning() == nullptr, "the curve helper the saved element never had is still attached");
		QCOMPARE(note->detuning() == nullptr, fresh.detuning() == nullptr);
	}

	void aCopiedNoteDoesNotShareTheNewCurve()
	{
		MidiClip* clip = clipWith(0, {60});
		Note copy = *clip->notes().front();  // shares the note's (absent) helper
		clip->notes().front()->createDetuning();
		Note shared = *clip->notes().front();  // shares the helper now
		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("note"), control::noteIdOf(clip->notes().front())},
			{QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("semitones"), 5.0}}}}});
		QVERIFY(set.ok);
		QVERIFY2(shared.detuning() == nullptr || !shared.detuning()->hasAutomation(), "the copy was given the new curve");
		QVERIFY(copy.detuning() == nullptr);
	}

	void duplicateNoteIdsCountOnlyOneChangedNote()
	{
		MidiClip* clip = clipWith(0, {60});
		const QString clipId = control::clipIdOf(clip);
		const QString noteId = control::noteIdOf(clip->notes().front());
		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), clipId},
			{QStringLiteral("notes"), QJsonArray{noteId, noteId}},
			{QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("tick"), 0}, {QStringLiteral("semitones"), 3.0}}}}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("notes")).toInt(), 1);
		const QJsonArray transactions = run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray();
		QVERIFY(!transactions.isEmpty());
		const QJsonArray before = transactions.at(transactions.size() - 1).toObject().value(QStringLiteral("before")).toObject()
			.value(QStringLiteral("notes")).toArray();
		QCOMPARE(before.size(), 1);
		QCOMPARE(clip->notes().front()->detuning()->automationClip()->getTimeMap().size(), 1);
	}

	void aRelativeShapeFitsEveryNoteInOneStep()
	{
		MidiClip* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(48), TimePos(0), 60), false);
		clip->addNote(Note(TimePos(12), TimePos(96), 62), false);
		clip->rearrangeAllNotes();
		const QJsonArray notes{control::noteIdOf(clip->notes()[0]), control::noteIdOf(clip->notes()[1])};
		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), control::clipIdOf(clip)},
			{QStringLiteral("notes"), notes}, {QStringLiteral("relative"), true},
			{QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("tick"), 0.0}, {QStringLiteral("semitones"), 0.0}},
				QJsonObject{{QStringLiteral("tick"), 1.0}, {QStringLiteral("semitones"), 2.0}}}}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		// The end point sits at each note's own end: tick 48 for the long note, 12 for the short one.
		QVERIFY(clip->notes()[0]->detuning()->automationClip()->getTimeMap().contains(48));
		QVERIFY(clip->notes()[1]->detuning()->automationClip()->getTimeMap().contains(12));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		for (const Note* note : clip->notes()) { QVERIFY(note->detuning() == nullptr || !note->detuning()->hasAutomation()); }
		QCOMPARE(run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("notes"), notes},
			{QStringLiteral("relative"), true}, {QStringLiteral("points"), QJsonArray{QJsonObject{{QStringLiteral("tick"), 1.5},
				{QStringLiteral("semitones"), 0.0}}}}}).errorKind, ControlErrorKind::InvalidArgs);  // past the note's end
	}

	void oneEditOverAWholeTrack()
	{
		MidiClip* a = clipWith(0, {60});
		MidiClip* b = clipWith(192, {62});
		QVERIFY(run(QStringLiteral("note.across"), {{QStringLiteral("tracks"), QJsonArray{control::trackIdOf(m_track)}},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), -12}}}}).ok);
		QCOMPARE(keysOf(a), (QList<int>{48}));
		QCOMPARE(keysOf(b), (QList<int>{50}));
	}

	void oneEditAcrossSeveralClipsIsOneUndoStep()
	{
		MidiClip* a = clipWith(0, {60, 62});
		MidiClip* b = clipWith(192, {48});
		const QJsonArray clips{control::clipIdOf(a), control::clipIdOf(b), control::clipIdOf(a)};  // a twice: edited once
		const ControlResult done = run(QStringLiteral("note.across"), {{QStringLiteral("clips"), clips},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), 12}}}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("edited")).toInt(), 2);
		QCOMPARE(keysOf(a), (QList<int>{72, 74}));
		QCOMPARE(keysOf(b), (QList<int>{60}));
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(keysOf(a), (QList<int>{60, 62}));
		QCOMPARE(keysOf(b), (QList<int>{48}));
	}

	//! note.across checked the raw 'clips' length against its 64-clip limit before dropping
	//! duplicates, so naming one clip 65 times was refused even though it edits one clip.
	void theClipLimitCountsUniqueClips()
	{
		MidiClip* a = clipWith(0, {60});
		const QString id = control::clipIdOf(a);
		QJsonArray clips;
		for (int i = 0; i < 65; ++i) { clips.append(id); }  // one clip named 65 times
		const ControlResult done = run(QStringLiteral("note.across"), {{QStringLiteral("clips"), clips},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), 12}}}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("edited")).toInt(), 1);
		QCOMPARE(keysOf(a), (QList<int>{72}));

		// The limit still applies to unique clips: 65 distinct clips are refused.
		QJsonArray unique;
		for (int i = 0; i < 65; ++i)
		{
			MidiClip* c = clipWith((i + 1) * 192, {60});
			unique.append(control::clipIdOf(c));
		}
		QCOMPARE(run(QStringLiteral("note.across"), {{QStringLiteral("clips"), unique},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), 1}}}}).errorKind,
			ControlErrorKind::InvalidArgs);
	}

	//! note.across counted every successful handler as an edit, so a handler that succeeded while
	//! changing nothing made the batch report clips as edited and hand back a control.undo
	//! transaction no undo step backs - replaying it would undo an unrelated prior action.
	//! note.restore_timing over notes that keep no original timing succeeds with 'restored: 0',
	//! adds no journal checkpoint and returns no __transaction.
	void anEditThatChangedNothingIsNotAnUndoStep()
	{
		MidiClip* a = clipWith(0, {60});
		MidiClip* b = clipWith(192, {62});
		const QJsonArray clips{control::clipIdOf(a), control::clipIdOf(b)};
		const int recorded = run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size();
		const ControlResult done = run(QStringLiteral("note.across"), {{QStringLiteral("clips"), clips},
			{QStringLiteral("command"), QStringLiteral("note.restore_timing")}, {QStringLiteral("args"), QJsonObject{}}});
		QCOMPARE(done.errorKind, ControlErrorKind::NotFound);  // it changed no clip
		QCOMPARE(keysOf(a), (QList<int>{60}));
		QCOMPARE(keysOf(b), (QList<int>{62}));
		QCOMPARE(run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size(), recorded);
	}

	//! Cluster 2857 probe: every comparison against NaN is false, so a NaN tick would slip past
	//! readCurve's range check and reach std::lround. Whether a nonfinite double can be stored in
	//! QJsonValue at all decides whether this is reachable; this case measures it.
	void aNonFiniteCurvePointIsRefused()
	{
		MidiClip* clip = clipWith(0, {60});
		const QString id = control::clipIdOf(clip);
		const QString note = control::noteIdOf(clip->notes().front());
		const QJsonArray bend{QJsonObject{{QStringLiteral("tick"), std::numeric_limits<double>::quiet_NaN()},
			{QStringLiteral("semitones"), 1.0}}};
		const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), id},
			{QStringLiteral("note"), note}, {QStringLiteral("points"), bend}});
		QVERIFY2(set.errorKind == ControlErrorKind::InvalidArgs, qPrintable(set.ok ? "accepted a NaN tick" : set.errorMessage));
	}

	//! The finding's input (cluster new-p22-41): a point whose tick or semitones is not a JSON number.
	//! QJsonValue::toDouble(default) answers its default for a type that is not Double, so the two reads in
	//! readCurve (ControlCommandsNoteCurves.cpp:88-89) land on -1.0 / 1e9 and the range check refuses them;
	//! a bare true, a null element and a point missing either key do the same. Nothing is written and no
	//! journal checkpoint is taken.
	void aNonNumericCurvePointIsRefused()
	{
		MidiClip* clip = clipWith(0, {60});
		const QString clipId = control::clipIdOf(clip);
		const QString noteId = control::noteIdOf(clip->notes().front());
		const QList<QJsonValue> points{
			QJsonObject{{QStringLiteral("tick"), true}, {QStringLiteral("semitones"), false}},  // the finding's input
			QJsonObject{{QStringLiteral("tick"), true}, {QStringLiteral("semitones"), 0.0}},
			QJsonObject{{QStringLiteral("tick"), 0.0}, {QStringLiteral("semitones"), false}},
			QJsonObject{{QStringLiteral("tick"), QStringLiteral("12")}, {QStringLiteral("semitones"), 1.0}},
			QJsonObject{{QStringLiteral("tick"), 0.0}, {QStringLiteral("semitones"), QStringLiteral("1")}},
			QJsonObject{{QStringLiteral("tick"), QJsonValue(QJsonValue::Null)}, {QStringLiteral("semitones"), 1.0}},
			QJsonObject{{QStringLiteral("semitones"), 1.0}},  // no tick
			QJsonObject{{QStringLiteral("tick"), 0.0}},       // no semitones
			QJsonValue(true), QJsonValue(QJsonValue::Null)};
		const int recorded = run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size();
		const int undoDepth = Engine::projectJournal()->undoDepth();
		for (const QJsonValue& point : points)
		{
			const ControlResult set = run(QStringLiteral("note.pitch_curve_set"), {{QStringLiteral("clip"), clipId},
				{QStringLiteral("note"), noteId}, {QStringLiteral("points"), QJsonArray{point}}});
			QVERIFY2(!set.ok, qPrintable(QStringLiteral("accepted a non-numeric point: ")
				+ QJsonDocument(QJsonArray{point}).toJson(QJsonDocument::Compact)));
			QCOMPARE(set.errorKind, ControlErrorKind::InvalidArgs);
		}
		const Note* note = clip->notes().front();
		QVERIFY(note->detuning() == nullptr || !note->detuning()->hasAutomation());
		QCOMPARE(Engine::projectJournal()->undoDepth(), undoDepth);
		QCOMPARE(run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size(), recorded);
	}

	void aBadCallChangesNothing()
	{
		MidiClip* a = clipWith(0, {60});
		QCOMPARE(run(QStringLiteral("note.across"), {{QStringLiteral("clips"), QJsonArray{control::clipIdOf(a), QStringLiteral("clip-99999")}},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), 1}}}}).errorKind,
			ControlErrorKind::NotFound);
		QCOMPARE(keysOf(a), (QList<int>{60}));
		QCOMPARE(run(QStringLiteral("note.across"), {{QStringLiteral("clips"), QJsonArray{control::clipIdOf(a)}},
			{QStringLiteral("command"), QStringLiteral("track.remove")}}).errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(run(QStringLiteral("note.across"), {{QStringLiteral("clips"), QJsonArray{control::clipIdOf(a)}},
			{QStringLiteral("command"), QStringLiteral("note.transpose")}, {QStringLiteral("args"), QJsonObject{}}}).errorKind,
			ControlErrorKind::InvalidArgs);  // 'semitones' is required
		QCOMPARE(keysOf(a), (QList<int>{60}));
	}

	//! Cluster 4805: a clip the command REFUSES (note.scale moving notes past MaxSongLength) used to be
	//! skipped while the clips before it kept their edit, and the batch still answered ok. The batch is
	//! all or nothing: the refusal is returned, every clip is as it was, and so is the undo/redo history.
	void aRefusedClipRollsTheWholeBatchBack()
	{
		MidiClip* fits = clipWith(0, {60, 62});  // notes at 24 and 48: x2 about 24 stays far inside the song
		MidiClip* tooLong = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(192)));
		tooLong->addNote(Note(TimePos(24), TimePos(MaxSongLength - 30), 60), false);  // x2 length ends past the song
		tooLong->rearrangeAllNotes();
		const auto positions = [](const MidiClip* clip) {
			QList<int> out;
			for (const Note* note : clip->notes()) { out << note->pos().getTicks() << note->length().getTicks(); }
			return out;
		};
		const QList<int> fitsBefore = positions(fits);
		const QList<int> tooLongBefore = positions(tooLong);

		// A redo step in place, so the rollback has history to leave alone.
		QVERIFY(run(QStringLiteral("note.transpose"), {{QStringLiteral("clip"), control::clipIdOf(fits)}, {QStringLiteral("semitones"), 1}}).ok);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		ProjectJournal* journal = Engine::projectJournal();
		const int undoDepth = journal->undoDepth();
		const int redoDepth = journal->redoDepth();
		QVERIFY(redoDepth > 0);
		const int recorded = run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size();

		for (const bool fitsFirst : {true, false})
		{
			const QJsonArray clips = fitsFirst ? QJsonArray{control::clipIdOf(fits), control::clipIdOf(tooLong)}
				: QJsonArray{control::clipIdOf(tooLong), control::clipIdOf(fits)};
			const ControlResult done = run(QStringLiteral("note.across"), {{QStringLiteral("clips"), clips},
				{QStringLiteral("command"), QStringLiteral("note.scale")}, {QStringLiteral("args"), QJsonObject{
					{QStringLiteral("scope"), QStringLiteral("clip")}, {QStringLiteral("time_factor"), 2.0}}}});
			QVERIFY2(!done.ok, "a refused clip still let the batch succeed");
			QCOMPARE(done.errorKind, ControlErrorKind::InvalidArgs);
			QCOMPARE(positions(fits), fitsBefore);
			QCOMPARE(positions(tooLong), tooLongBefore);
			QCOMPARE(journal->undoDepth(), undoDepth);
			QCOMPARE(journal->redoDepth(), redoDepth);
			QCOMPARE(run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray().size(), recorded);
		}

		// The same batch over the clip that fits is a real edit with ONE undo step.
		const ControlResult ok = run(QStringLiteral("note.across"), {{QStringLiteral("clips"), QJsonArray{control::clipIdOf(fits)}},
			{QStringLiteral("command"), QStringLiteral("note.scale")}, {QStringLiteral("args"), QJsonObject{
				{QStringLiteral("scope"), QStringLiteral("clip")}, {QStringLiteral("time_factor"), 2.0}}}});
		QVERIFY2(ok.ok, qPrintable(ok.errorMessage));
		QVERIFY(positions(fits) != fitsBefore);
		QVERIFY(run(QStringLiteral("control.undo")).ok);
		QCOMPARE(positions(fits), fitsBefore);
	}

	//! Cluster 4805 guard: a clip with nothing to do (an empty clip answers Refused 'has no notes') is still
	//! reported and skipped, not a reason to refuse the clips that do have notes.
	void anEmptyClipIsStillSkippedNotFatal()
	{
		MidiClip* notes = clipWith(0, {60});
		MidiClip* empty = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(192)));
		const ControlResult done = run(QStringLiteral("note.across"), {{QStringLiteral("clips"),
			QJsonArray{control::clipIdOf(empty), control::clipIdOf(notes)}}, {QStringLiteral("command"), QStringLiteral("note.transpose")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("semitones"), 2}}}});
		QVERIFY2(done.ok, qPrintable(done.errorMessage));
		QCOMPARE(done.result.value(QStringLiteral("edited")).toInt(), 1);
		QCOMPARE(keysOf(notes), (QList<int>{62}));
	}

	//! A clip whose note x2 would end past MaxSongLength: note.scale refuses it (InvalidArgs).
	MidiClip* clipThatRefusesScale()
	{
		auto* clip = dynamic_cast<MidiClip*>(m_track->createClip(TimePos(384)));
		clip->addNote(Note(TimePos(24), TimePos(MaxSongLength - 30), 60), false);
		clip->rearrangeAllNotes();
		return clip;
	}

	//! Review round 2: the edit of a clip with linked copies is mirrored to the copies, which are not named
	//! in the batch. A refused batch must put the copies back too, not only the clips it names.
	void aRefusedBatchRestoresLinkedCopiesOutsideIt()
	{
		MidiClip* a = clipWith(0, {60, 62});
		MidiClip* copy = clipWith(192, {60, 62});
		const int group = ClipLinks::allocateGroupId();
		a->setLinkId(group);
		copy->setLinkId(group);
		MidiClip* refuses = clipThatRefusesScale();
		const QList<int> before = shapeOf(a);
		QCOMPARE(shapeOf(copy), before);
		ProjectJournal* journal = Engine::projectJournal();
		const int undoDepth = journal->undoDepth();

		const ControlResult done = run(QStringLiteral("note.across"),
			scaleTwice(QJsonArray{control::clipIdOf(a), control::clipIdOf(refuses)}));
		QCOMPARE(done.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(shapeOf(a), before);
		QCOMPARE(shapeOf(copy), before);  // the mirrored write went back too
		QCOMPARE(journal->undoDepth(), undoDepth);
		QCOMPARE(copy->linkId(), group);

		// Linked edits still work after the rollback: the group is intact and mirrors again.
		QVERIFY(run(QStringLiteral("note.across"), scaleTwice(QJsonArray{control::clipIdOf(a)})).ok);
		QVERIFY(shapeOf(a) != before);
		QCOMPARE(shapeOf(copy), shapeOf(a));
	}

	//! Review round 2: a refusal before any clip changed has nothing to put back, and restoring the clips
	//! anyway recreated their notes and lost which of them were selected.
	void aRefusalBeforeAnyEditKeepsTheNoteSelection()
	{
		MidiClip* fits = clipWith(0, {60, 62, 64});
		fits->notes()[1]->setSelected(true);
		MidiClip* refuses = clipThatRefusesScale();
		refuses->notes()[0]->setSelected(true);
		const QList<bool> fitsSelection = selectionOf(fits);
		QCOMPARE(fitsSelection, (QList<bool>{false, true, false}));
		const Note* const selectedNote = fits->notes()[1];

		const ControlResult done = run(QStringLiteral("note.across"),
			scaleTwice(QJsonArray{control::clipIdOf(refuses), control::clipIdOf(fits)}));
		QCOMPARE(done.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(selectionOf(fits), fitsSelection);
		QCOMPARE(selectionOf(refuses), (QList<bool>{true}));
		QVERIFY2(fits->notes()[1] == selectedNote, "the clip's notes were recreated though nothing had changed");
	}

	//! A clip that did change and is put back keeps its selection as well.
	void aRolledBackClipKeepsItsNoteSelection()
	{
		MidiClip* fits = clipWith(0, {60, 62, 64});
		fits->notes()[0]->setSelected(true);
		fits->notes()[2]->setSelected(true);
		MidiClip* refuses = clipThatRefusesScale();
		const QList<int> before = shapeOf(fits);
		const ControlResult done = run(QStringLiteral("note.across"),
			scaleTwice(QJsonArray{control::clipIdOf(fits), control::clipIdOf(refuses)}));
		QCOMPARE(done.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(shapeOf(fits), before);
		QCOMPARE(selectionOf(fits), (QList<bool>{true, false, true}));
	}

	//! Review round 2: a rolled-back edit had already marked a clean project modified.
	void aRefusedBatchLeavesTheModifiedFlagAsItWas()
	{
		Song* song = Engine::getSong();
		MidiClip* fits = clipWith(0, {60, 62});
		MidiClip* refuses = clipThatRefusesScale();
		const QJsonArray clips{control::clipIdOf(fits), control::clipIdOf(refuses)};

		song->noteProjectSaved(song->projectFileName());
		QVERIFY(!song->isModified());
		QCOMPARE(run(QStringLiteral("note.across"), scaleTwice(clips)).errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY2(!song->isModified(), "a rolled-back batch left a clean project marked modified");

		song->setModified();
		QVERIFY(song->isModified());
		QCOMPARE(run(QStringLiteral("note.across"), scaleTwice(clips)).errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(song->isModified());  // it was modified before, and stays so
	}

	void chordStackingRejectsTheFirstKeyPastTheRange()
	{
		const auto& chords = InstrumentFunctionNoteStacking::ChordTable::getInstance().chords();
		const auto chromatic = std::find_if(chords.begin(), chords.end(), [](const auto& chord)
		{
			return chord.getName() == QStringLiteral("Chromatic");
		});
		QVERIFY(chromatic != chords.end());
		const int chromaticIndex = static_cast<int>(chromatic - chords.begin());

		InstrumentFunctionNoteStacking stacking(nullptr);
		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("chordcreator"));
		settings.setAttribute(QStringLiteral("chord-enabled"), 1);
		settings.setAttribute(QStringLiteral("chord"), chromaticIndex);
		settings.setAttribute(QStringLiteral("chordrange"), 1);
		stacking.loadSettings(settings);

		NotePlayHandle* source = NotePlayHandleManager::acquire(m_track, 0,
			Engine::audioEngine()->framesPerPeriod(), Note(TimePos(96), TimePos(0), NumKeys - 1));
		stacking.processNote(source);

		QList<int> stackedKeys;
		const NotePlayHandleList children = source->m_subNotes;
		for (const NotePlayHandle* child : children) { stackedKeys << child->key(); }

		for (NotePlayHandle* child : children)
		{
			child->audioBusHandle()->removePlayHandle(child);
			NotePlayHandleManager::release(child);
		}
		Engine::audioEngine()->clearNewPlayHandles();
		NotePlayHandleManager::release(source);

		QCOMPARE(stackedKeys, (QList<int>{NumKeys - 1}));
	}
};

QTEST_MAIN(NoteCurvesAcrossTest)
#include "NoteCurvesAcrossTest.moc"
