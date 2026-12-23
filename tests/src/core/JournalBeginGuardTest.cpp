/*
 * JournalBeginGuardTest.cpp - record.journal_begin must not erase recovery
 *                             progress a take's journal already holds
 *                             (cluster 2073).
 *
 * THE BUG. journalBegin read a take's existing journal into `previous`, then
 * unconditionally wrote a fresh one with framesOnDisk = 0. Recovery reports
 * `min(frames_on_disk, frames in the file)` (RecordingJournal::recoverableFrames),
 * so starting a capture over an interrupted take dropped the offer to zero
 * recoverable frames even though the WAV and the journal it replaced both
 * recorded material on disk - the one thing the journal exists to keep.
 *
 * THE CONTRACT THIS TEST PINS DOWN.
 *  - no sidecar: the capture starts, and it reports zero frames on disk (a
 *    capture that has written nothing yet is exactly what a fresh journal says);
 *  - a sidecar that still protects an interrupted capture is REFUSED, typed,
 *    and left byte-identical (sha256 over the file), with the frames it records
 *    still offered afterwards;
 *  - a sidecar that exists but cannot be read is REFUSED as well - it is the only
 *    record of what a crashed capture reached, and a write here would replace it
 *    with something that reads as a clean start;
 *  - a retired journal (record.journal_finish) leaves no sidecar, so the take can
 *    be captured again;
 *  - the sidecar that is NOT an interrupted capture - the `restored` tombstone
 *    record.recovery_restore / record.recovery_place leave behind - is still
 *    writable, because its own undo INVERSE is this command putting the offer
 *    back (ControlReversibilityTableSnapshot.cpp:309 records the paired command,
 *    and RecordingRecoveryMenuTest drives that undo); a guard that refused those
 *    would break undo of a recovery, which is a worse loss than the one fixed.
 *  - and the begin that writes over that tombstone is undone by putting the
 *    tombstone's CONTENTS back (state, journalled frame count, the take's
 *    project / track / start ticks), not by deleting the side file: it was there
 *    before the call, so ONE control.undo has to leave it there (cluster 4894).
 *  So the guard is exactly `isRecoverable(previous)`: the predicate the scan
 *  itself uses to decide whether a journal is offered.
 *
 * The command is the seam: every case goes through ControlRegistry::invoke, the
 * same entry point the socket, the menu and an agent use, with the engine up.
 * No timing, no threads and no sleeps: the journal's bytes are compared by
 * sha256 before and after the refused call.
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QByteArray>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "RecordingJournal.h"

using namespace lmms;
using namespace lmms::recordingjournal;

namespace
{

constexpr int kRate = 44100;
//! A tenth of a second of audio at kRate: the interval the disk-writer commits at.
constexpr int kFrames = kRate / 10;
//! The two counts cluster 4893's undo steps between: an update that ADVANCES the
//! journal from the first to the second, and the count one undo has to put back.
constexpr int kFirstFrames = 100;
constexpr int kSecondFrames = 200;

//! A mono 16-bit WAV of \a frames frames, which is what framesInFile() measures.
bool writeWav(const QString& path, int frames)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	QDataStream out(&file);
	out.setByteOrder(QDataStream::LittleEndian);
	const quint32 data = static_cast<quint32>(frames) * 2u;
	out.writeRawData("RIFF", 4); out << quint32(36u + data);
	out.writeRawData("WAVEfmt ", 8); out << quint32(16) << quint16(1) << quint16(1) << quint32(kRate)
		<< quint32(kRate * 2) << quint16(2) << quint16(16);
	out.writeRawData("data", 4); out << data;
	for (int i = 0; i < frames; ++i) { out << qint16((i / 50) % 2 ? 3000 : -3000); }
	return true;
}

//! The side file's bytes as a digest, so "untouched" is one comparison.
QByteArray sha256Of(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
}

//! The `state=` line of a take's journal side file ("" when unreadable).
QString journalState(const QString& journalPath)
{
	QFile file(journalPath);
	if (!file.open(QIODevice::ReadOnly)) { return QString(); }
	for (const QByteArray& line : file.readAll().split('\n'))
	{
		if (line.startsWith("state=")) { return QString::fromUtf8(line.mid(6)).trimmed(); }
	}
	return QString();
}

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject{})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The arguments every case starts a capture with.
QJsonObject beginArgs(const QString& take)
{
	return QJsonObject{{QStringLiteral("take"), take}, {QStringLiteral("sample_rate"), kRate},
		{QStringLiteral("channels"), 1}};
}

//! The take's entry in the recovery offers, or an empty object when it is not offered.
QJsonObject offerFor(const QString& take)
{
	const ControlResult state = run(QStringLiteral("record.recovery_get_state"),
		{{QStringLiteral("dir"), QFileInfo(take).absolutePath()}});
	for (const QJsonValue& entry : state.result.value(QStringLiteral("takes")).toArray())
	{
		if (entry.toObject().value(QStringLiteral("take")).toString() == take) { return entry.toObject(); }
	}
	return QJsonObject();
}

} // namespace

class JournalBeginGuardTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_world.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
		ConfigManager::inst()->setWorkingDir(m_world.path());
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! Normal path: with no sidecar there is nothing to protect, so the capture
	//! starts and reports zero frames - the fresh-journal contract.
	void anAbsentSidecarStartsTheCapture()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-absent.wav"));
		QVERIFY(writeWav(take, kFrames));
		QVERIFY(!QFileInfo::exists(journalPathFor(take)));

		const ControlResult begun = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(begun.ok, qPrintable(begun.errorMessage));
		QCOMPARE(begun.result.value(QStringLiteral("frames_journalled")).toInt(), 0);
		QCOMPARE(begun.result.value(QStringLiteral("state")).toString(), QStringLiteral("in_progress"));
		QVERIFY(QFileInfo::exists(journalPathFor(take)));
	}

	//! THE BUG: an interrupted capture's journal is recovery progress. Beginning
	//! again is refused, the side file is byte-identical, and the frames it
	//! protects are still offered afterwards.
	void anInterruptedJournalIsRefusedAndLeftByteIdentical()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-interrupted.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the first capture could not be journalled");
		const ControlResult updated = run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}});
		QVERIFY2(updated.ok, qPrintable(updated.errorMessage));

		const QByteArray before = sha256Of(sidecar);
		const QJsonArray transactionsBefore = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();

		const ControlResult again = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(!again.ok, "record.journal_begin REPLACED an interrupted capture's journal, "
			"dropping the recovery offer to zero frames");
		QCOMPARE(again.errorKind, ControlErrorKind::Refused);
		// The refusal has to be actionable: it names the side file and the two
		// verbs that retire it.
		QVERIFY2(again.errorMessage.contains(sidecar), qPrintable(again.errorMessage));
		QVERIFY2(again.errorMessage.contains(QStringLiteral("record.journal_finish")),
			qPrintable(again.errorMessage));
		QVERIFY2(again.errorMessage.contains(QStringLiteral("record.recovery_discard")),
			qPrintable(again.errorMessage));

		QCOMPARE(sha256Of(sidecar), before);
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));

		// The offer still carries the frames the journal recorded...
		const ControlResult state = run(QStringLiteral("record.recovery_get_state"),
			{{QStringLiteral("dir"), m_world.path()}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		bool offered = false;
		for (const QJsonValue& entry : state.result.value(QStringLiteral("takes")).toArray())
		{
			if (entry.toObject().value(QStringLiteral("take")).toString() != take) { continue; }
			offered = true;
			QCOMPARE(entry.toObject().value(QStringLiteral("frames_journalled")).toInt(), kFrames);
			QCOMPARE(entry.toObject().value(QStringLiteral("frames_recoverable")).toInt(), kFrames);
		}
		QVERIFY2(offered, "the interrupted capture is no longer offered after the refused begin");

		// ...and a refusal is not an edit: no undo step was pushed.
		const QJsonArray transactionsAfter = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		QCOMPARE(transactionsAfter.size(), transactionsBefore.size());
	}

	//! Failure path: a sidecar that exists but does not read is still the only
	//! record of what a crashed capture reached. Overwriting it is a clean-looking
	//! silent start, so it is refused and left exactly as it was.
	void anUnreadableSidecarIsRefusedAndLeftUntouched()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-damaged.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QFile damaged(sidecar);
		QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
		damaged.write("# zene-studio recording journal\nversion=2\ngarbage-with-no-take-line\n");
		damaged.close();
		const QByteArray before = sha256Of(sidecar);
		QVERIFY(!before.isEmpty());

		const ControlResult begun = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(!begun.ok, "record.journal_begin overwrote a side file it could not read");
		QCOMPARE(begun.errorKind, ControlErrorKind::Refused);
		QVERIFY2(begun.errorMessage.contains(sidecar), qPrintable(begun.errorMessage));
		QCOMPARE(sha256Of(sidecar), before);
	}

	//! The same failure with its take gone (cluster new-p20-1-port): the take's
	//! WAV is no longer there, so nothing about this side file reads as an
	//! interrupted capture any more - and it is STILL recovery state, not an
	//! absent one. A guard written as "refuse when the journal reads AND
	//! isRecoverable()" falls through here (isRecoverable requires the take to
	//! exist) and replaces the only record of the capture with a fresh start at
	//! zero frames, which is exactly the overwrite the finding names.
	void anUnreadableSidecarWithoutItsTakeIsAlsoRefused()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-gone.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(!QFileInfo::exists(take));
		QFile damaged(sidecar);
		QVERIFY(damaged.open(QIODevice::WriteOnly | QIODevice::Truncate));
		damaged.write("# zene-studio recording journal\nversion=2\ngarbage-with-no-take-line\n");
		damaged.close();
		const QByteArray before = sha256Of(sidecar);
		QVERIFY(!before.isEmpty());
		const QJsonArray transactionsBefore = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();

		const ControlResult begun = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(!begun.ok,
			"record.journal_begin replaced an unreadable side file whose take is gone");
		QCOMPARE(begun.errorKind, ControlErrorKind::Refused);
		QVERIFY2(begun.errorMessage.contains(sidecar), qPrintable(begun.errorMessage));
		QCOMPARE(sha256Of(sidecar), before);

		// A refusal is not an edit here either: no undo step was pushed.
		const QJsonArray transactionsAfter = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		QCOMPARE(transactionsAfter.size(), transactionsBefore.size());
	}

	//! Reconfiguration path: a journal a clean stop retired leaves no sidecar, so
	//! the same take can be captured again.
	void aRetiredJournalCanBeStartedAgain()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-retired.wav"));
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the first capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}}).ok);
		const ControlResult finished = run(QStringLiteral("record.journal_finish"),
			{{QStringLiteral("take"), take}});
		QVERIFY2(finished.ok, qPrintable(finished.errorMessage));
		QVERIFY(!QFileInfo::exists(journalPathFor(take)));

		const ControlResult again = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(again.result.value(QStringLiteral("frames_journalled")).toInt(), 0);
		QCOMPARE(journalState(journalPathFor(take)), QStringLiteral("in_progress"));
	}

	//! No collateral damage: the tombstone a recovery leaves (`restored`) is not
	//! an interrupted capture, and record.journal_begin is the recorded inverse
	//! that puts the offer back - so ONE control.undo of a restore still works.
	void undoOfARestoreStillPutsTheOfferBack()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-restored.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}}).ok);
		const ControlResult restored = run(QStringLiteral("record.recovery_restore"),
			{{QStringLiteral("take"), take}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("restored"));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		// Cluster 4896: the restore's inverse is an action checkpoint (not the paired record.journal_begin, which
		// cannot carry the frame count), so no command is dispatched; the observable contract is the journal.
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));

		// The offer is back, which is what the undo is for.
		const ControlResult state = run(QStringLiteral("record.recovery_get_state"),
			{{QStringLiteral("dir"), m_world.path()}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		bool offered = false;
		for (const QJsonValue& entry : state.result.value(QStringLiteral("takes")).toArray())
		{
			if (entry.toObject().value(QStringLiteral("take")).toString() == take) { offered = true; }
		}
		QVERIFY2(offered, "undoing the restore left the take unoffered");
	}

	//! Cluster 4896, THE BUG: undoing record.recovery_restore must put the journal
	//! back as it was - its frame count and its project / track / start metadata -
	//! not start a new one at zero frames. Redo resolves the offer again.
	void undoOfARestoreKeepsTheRecoveredFramesAndMetadata()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-restored-frames.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QJsonObject begin = beginArgs(take);
		// `track` only: record.recovery_restore's resultSchema does not declare `project` / `start_ticks`
		// (see the report's Other findings), so a journal carrying them cannot be restored under the
		// suite's result check at all.
		begin.insert(QStringLiteral("track"), QStringLiteral("Lead vocal"));
		begin.insert(QStringLiteral("channels"), 2);
		QVERIFY2(run(QStringLiteral("record.journal_begin"), begin).ok, "the capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}}).ok);

		const ControlResult restored = run(QStringLiteral("record.recovery_restore"), {{QStringLiteral("take"), take}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("restored"));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));
		const QJsonObject offer = offerFor(take);
		QVERIFY2(!offer.isEmpty(), "undoing the restore left the take unoffered");
		QCOMPARE(offer.value(QStringLiteral("frames_journalled")).toInt(), kFrames);
		QCOMPARE(offer.value(QStringLiteral("frames_recoverable")).toInt(), kFrames);
		QCOMPARE(offer.value(QStringLiteral("track")).toString(), QStringLiteral("Lead vocal"));
		QCOMPARE(offer.value(QStringLiteral("channels")).toInt(), 2);
		QCOMPARE(offer.value(QStringLiteral("sample_rate")).toInt(), kRate);

		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("restored"));
		QVERIFY(offerFor(take).isEmpty());
	}

	//! Cluster 4893, THE BUG: an update that ADVANCES the frame count has to be one
	//! honest undo step. Its recorded inverse used to be the paired command
	//! record.journal_update carrying the previous, SMALLER count - and that same
	//! handler refuses every count below the journal's own as a BACKWARDS move, so
	//! one control.undo answered a typed refusal and the journal kept the newer
	//! count. The forward rule is untouched: a plain backwards update is still
	//! refused (tests/control-recording-recovery.py).
	void undoOfAnUpdatePutsThePreviousFrameCountBack()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-advanced.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QJsonObject begin = beginArgs(take);
		// `track` proves the whole journal comes back, not only the frame count.
		begin.insert(QStringLiteral("track"), QStringLiteral("Lead vocal"));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), begin).ok, "the capture could not be journalled");
		QVERIFY2(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFirstFrames}}).ok,
			"the first update was refused");
		QCOMPARE(offerFor(take).value(QStringLiteral("frames_journalled")).toInt(), kFirstFrames);

		const ControlResult advanced = run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kSecondFrames}});
		QVERIFY2(advanced.ok, qPrintable(advanced.errorMessage));
		QCOMPARE(advanced.result.value(QStringLiteral("frames_journalled")).toInt(), kSecondFrames);
		const QJsonArray transactions = run(QStringLiteral("control.transactions"))
			.result.value(QStringLiteral("transactions")).toArray();
		QVERIFY(!transactions.isEmpty());
		const QJsonObject transaction = transactions.last().toObject();

		// ONE undo, and it is the update's own step: 200 frames back to 100.
		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY(undone.result.value(QStringLiteral("undone")).toBool());
		QCOMPARE(undone.result.value(QStringLiteral("undone_commands")).toInt(), 1);
		QCOMPARE(offerFor(take).value(QStringLiteral("frames_journalled")).toInt(), kFirstFrames);
		QCOMPARE(offerFor(take).value(QStringLiteral("frames_recoverable")).toInt(), kFirstFrames);
		QCOMPARE(offerFor(take).value(QStringLiteral("track")).toString(), QStringLiteral("Lead vocal"));
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));

		// The reported inverse is the executable command that performs the undo.
		QCOMPARE(transaction.value(QStringLiteral("command")).toString(), QStringLiteral("record.journal_update"));
		QCOMPARE(transaction.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(),
			QStringLiteral("control.undo"));

		// Redo is the reverse, so the recorded pair is faithful in both directions.
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(offerFor(take).value(QStringLiteral("frames_journalled")).toInt(), kSecondFrames);
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));
	}

	//! The failure path of the same step: an undo whose journal write cannot land
	//! must answer a typed Refused, never "undone". A DIRECTORY at the journal's
	//! path is a write no supported platform lets QSaveFile open, so the seam needs
	//! no clock, no thread and no permission dance.
	void aFailedJournalWriteDuringUndoIsRefusedNotSilent()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-undo-write-fails.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok, "the capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFirstFrames}}).ok);
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kSecondFrames}}).ok);
		QVERIFY(QFile::remove(sidecar));
		QVERIFY(QDir().mkpath(sidecar));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(!undone.ok, "an undo whose journal write failed answered success");
		QCOMPARE(undone.errorKind, ControlErrorKind::Refused);
		QVERIFY2(undone.errorMessage.contains(sidecar), qPrintable(undone.errorMessage));
		QVERIFY2(undone.errorMessage.contains(QStringLiteral("NOT restored")), qPrintable(undone.errorMessage));
	}

	//! The recorded inverse is the paired command record.recovery_discard, so one
	//! control.undo removes the journal this call created.
	void oneUndoRemovesTheJournalThisCallCreated()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-undone.wav"));
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the capture could not be journalled");
		QVERIFY(QFileInfo::exists(journalPathFor(take)));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QCOMPARE(undone.result.value(QStringLiteral("restored_by")).toString(),
			QStringLiteral("record.recovery_discard"));
		QVERIFY(!QFileInfo::exists(journalPathFor(take)));
	}

	//! THE BUG (cluster 4894): the one side file record.journal_begin still writes
	//! over is the `restored` tombstone a recovery leaves, because this command IS
	//! that undo's inverse. The tombstone is not this call's to drop: ONE
	//! control.undo must put its contents back - the state, the journalled frame
	//! count and the take's own metadata (its rate, its channels, its track) -
	//! because the call wrote over them. The paired record.recovery_discard
	//! inverse deleted the side file instead, so what it had replaced was gone.
	void undoOfABeginOverARestoredJournalPutsItsContentsBack()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-tombstone.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		// The FIRST capture carries the metadata the journal records for a take, so
		// the undo has something the second begin (which names only the take, its
		// rate and its channels) would otherwise wipe. The `track` field is the one
		// the restore's own resultSchema declares; see the report's Other findings
		// for the `project` / `start_ticks` it does not.
		QJsonObject firstBegin = beginArgs(take);
		firstBegin.insert(QStringLiteral("track"), QStringLiteral("trk-3"));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), firstBegin).ok,
			"the capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}}).ok);
		const ControlResult restored = run(QStringLiteral("record.recovery_restore"),
			{{QStringLiteral("take"), take}});
		QVERIFY2(restored.ok, qPrintable(restored.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("restored"));

		// The tombstone as the side file states it: what the undo has to give back.
		TakeJournal tombstone;
		QVERIFY2(read(sidecar, &tombstone), "the tombstone does not read back");
		QCOMPARE(tombstone.state, QStringLiteral("restored"));
		QCOMPARE(static_cast<qulonglong>(tombstone.framesOnDisk), static_cast<qulonglong>(kFrames));

		// Beginning over it is the accepted case - this command is the recorded
		// inverse of the restore that left it - so it must stay writable.
		const ControlResult again = run(QStringLiteral("record.journal_begin"), beginArgs(take));
		QVERIFY2(again.ok, qPrintable(again.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(QFileInfo::exists(sidecar), "undoing record.journal_begin REMOVED the journal "
			"that was already there: the contents the call wrote over were lost");
		QCOMPARE(journalState(sidecar), QStringLiteral("restored"));
		TakeJournal back;
		QVERIFY2(read(sidecar, &back), "the journal the undo wrote back does not read");
		QCOMPARE(back.takePath, tombstone.takePath);
		QCOMPARE(back.sampleRate, tombstone.sampleRate);
		QCOMPARE(back.channels, tombstone.channels);
		QCOMPARE(static_cast<qulonglong>(back.framesOnDisk),
			static_cast<qulonglong>(tombstone.framesOnDisk));
		QCOMPARE(back.projectPath, tombstone.projectPath);
		QCOMPARE(back.track, tombstone.track);
		QCOMPARE(back.track, QStringLiteral("trk-3"));
		QCOMPARE(back.startTicks, tombstone.startTicks);

		// A take the caller already resolved is not re-offered by the undo.
		const ControlResult state = run(QStringLiteral("record.recovery_get_state"),
			{{QStringLiteral("dir"), m_world.path()}});
		QVERIFY2(state.ok, qPrintable(state.errorMessage));
		for (const QJsonValue& entry : state.result.value(QStringLiteral("takes")).toArray())
		{
			QVERIFY2(entry.toObject().value(QStringLiteral("take")).toString() != take,
				"the undo re-opened an offer the caller had already resolved");
		}

		// ONE honest step: redo writes the capture's journal again.
		const ControlResult redone = run(QStringLiteral("control.redo"));
		QVERIFY2(redone.ok, qPrintable(redone.errorMessage));
		QCOMPARE(journalState(sidecar), QStringLiteral("in_progress"));
	}

	//! Failure path: when the recorded step cannot put the side file back, the
	//! undo reports it, typed, instead of answering `undone: true` over a journal
	//! it did not restore.
	void aFailedJournalRestoreIsReportedAsATypedRefusal()
	{
		const QString take = QDir(m_world.path()).filePath(QStringLiteral("take-unwritable.wav"));
		const QString sidecar = journalPathFor(take);
		QVERIFY(writeWav(take, kFrames));
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the capture could not be journalled");
		QVERIFY(run(QStringLiteral("record.journal_update"),
			{{QStringLiteral("take"), take}, {QStringLiteral("frames_on_disk"), kFrames}}).ok);
		QVERIFY2(run(QStringLiteral("record.recovery_restore"), {{QStringLiteral("take"), take}}).ok,
			"the offer could not be taken");
		QVERIFY2(run(QStringLiteral("record.journal_begin"), beginArgs(take)).ok,
			"the tombstone its own undo needs was refused");

		// The path the undo has to write is a DIRECTORY now: the journal writer
		// cannot commit, so the step has a failure to report.
		QVERIFY(QFile::remove(sidecar));
		QVERIFY(QDir().mkpath(sidecar));

		const ControlResult undone = run(QStringLiteral("control.undo"));
		QVERIFY2(!undone.ok, "control.undo answered success over a journal it could not put back");
		QCOMPARE(undone.errorKind, ControlErrorKind::Refused);
		QVERIFY2(undone.errorMessage.contains(sidecar), qPrintable(undone.errorMessage));
		QVERIFY2(QFileInfo(sidecar).isDir(), "the undo left a half-written side file behind");
	}

private:
	QTemporaryDir m_world;
};

QTEST_GUILESS_MAIN(JournalBeginGuardTest)
#include "JournalBeginGuardTest.moc"
