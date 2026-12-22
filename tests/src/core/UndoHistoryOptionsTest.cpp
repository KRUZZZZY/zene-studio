/*
 * UndoHistoryOptionsTest.cpp - WF-033: the project's OWN undo-history options:
 *                              whether the history is persisted at all (the
 *                              opt-in), how many steps and how many bytes it
 *                              may take, and what turning it off costs.
 *
 * The other half of the feature's proof lives in UndoHistoryPersistenceTest.cpp
 * (the file format: what a load accepts and what it discards) and the fixtures
 * both halves build are in UndoHistoryTestSupport.h, so there is ONE definition
 * of "a project with a history".
 *
 *   1. offByDefaultAndAnOldProjectRoundTripsUnchanged
 *        persistence is opt-in; a project that did not opt in writes no section
 *        and a project without one loads and re-saves the same document.
 *   2. theCapsDropTheOldestAndAnOversizeStepIsReported
 *        the step limit and the byte cap drop the OLDEST steps; a single snapshot
 *        over the cap saves nothing from that step back and the save says so.
 *   3. aSettingThatDropsSnapshotsIsNotReversible
 *        turning persistence OFF drops the snapshots the steps carried, and
 *        turning it back on cannot recapture them.
 *   4. aMergedStepKeepsTheSnapshotItsEditCaptured
 *        a command that pushes several checkpoints in one edit leaves ONE step
 *        (the merge keeps the earliest copy of the edit's single capture), and
 *        that step is still saved with the project when the step limit is 1:
 *        the bound never drops a copy of a state a newer step still holds.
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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <QtTest>

#include <QCryptographicHash>
#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextStream>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "UndoHistory.h"
#include "UndoHistoryTestSupport.h"

using namespace lmms;
using namespace undotest;

class UndoHistoryOptionsTest : public QObject
{
	Q_OBJECT

private:
	QTemporaryDir m_dir;

	QString path(const QString& name) const { return m_dir.filePath(name); }

	//! The baseline: an instrument track with a real instrument, an automation clip linked to its
	//! first parameter, and a sample track with a clip on a real WAV. Built, then the journal is
	//! cleared, so none of it is a step: the steps are the edits each test makes.
	Baseline buildBaseline()
	{
		return undotest::buildBaseline(m_dir.path());
	}

	//! Rewrites \a payload into its <z:undostep>, correctly: matching bytes and sha256.
	static void rewriteStepAs(QDomElement step, const QByteArray& payload)
	{
		step.setAttribute(QStringLiteral("bytes"), payload.size());
		step.setAttribute(QStringLiteral("sha256"),
			QStringLiteral("sha256:") + QString::fromLatin1(
				QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex()));
		step.firstChild().setNodeValue(QString::fromLatin1(payload.toBase64()));
	}

	//! Decodes every <z:undostep> payload of \a document (the real snapshots a
	//! save wrote), oldest first - the compressed blobs a restore would read.
	static QVector<QByteArray> stepPayloads(const QDomDocument& document)
	{
		QVector<QByteArray> payloads;
		const QDomElement history = document.documentElement().firstChildElement(QStringLiteral("song"))
			.firstChildElement(QStringLiteral("z:undohistory"));
		for (QDomElement step = history.firstChildElement(QStringLiteral("z:undostep")); !step.isNull();
			step = step.nextSiblingElement(QStringLiteral("z:undostep")))
		{
			payloads.append(QByteArray::fromBase64(step.text().toLatin1()));
		}
		return payloads;
	}

	//! The document a snapshot payload inflates to, as a parsed DOM.
	static QDomDocument inflateSnapshot(const QByteArray& payload)
	{
		QDomDocument document;
		document.setContent(QString::fromUtf8(qUncompress(payload)));
		return document;
	}

	//! \a snapshot serialised and recompressed the way a capture writes it.
	static QByteArray deflateSnapshot(const QDomDocument& snapshot)
	{
		QString xml;
		QTextStream stream(&xml);
		snapshot.save(stream, 2);
		return qCompress(xml.toUtf8(), 6);
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);  // a real instrument: plug-in data to restore
#endif
		undotest::initSession(m_dir.path());
	}

	void cleanupTestCase()
	{
		undotest::shutdownSession();
	}

	void init()
	{
		ConfigManager::inst()->deleteValue(QStringLiteral("undohistory"), QStringLiteral("persist"));
		ConfigManager::inst()->deleteValue(QStringLiteral("undohistory"), QStringLiteral("steps"));
		ConfigManager::inst()->deleteValue(QStringLiteral("undohistory"), QStringLiteral("capmb"));
	}

	void offByDefaultAndAnOldProjectRoundTripsUnchanged()
	{
		const Baseline base = buildBaseline();
		QVERIFY2(!base.track.isEmpty(), "no instrument track");
		const QJsonObject state = historyState();
		QVERIFY2(state.value(QStringLiteral("default_enabled")) == QJsonValue(false), qPrintable(compact(state)));
		QVERIFY2(state.value(QStringLiteral("enabled")) == QJsonValue(false), qPrintable(compact(state)));

		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("edited")}}).ok);
		const QString old = path(QStringLiteral("old.mmp"));
		const ControlResult saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), old}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QJsonObject report = saved.result.value(QStringLiteral("undo_history")).toObject();
		QVERIFY2(report.value(QStringLiteral("enabled")) == QJsonValue(false)
			&& report.value(QStringLiteral("written")) == QJsonValue(false), qPrintable(compact(saved.result)));
		QVERIFY2(!textOf(old).contains(QStringLiteral("undohistory")), "a project that did not opt in carries a history section");

		// The project without a history loads and re-saves as the same document, with no section.
		QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), old}}).ok);
		QCOMPARE(historyState().value(QStringLiteral("last_load")).toObject().value(QStringLiteral("found")).toBool(true), false);
		const QString again = path(QStringLiteral("old-again.mmp"));
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), again}}).ok);
		QVERIFY(!textOf(again).contains(QStringLiteral("undohistory")));
		QCOMPARE(contentOf(again), contentOf(old));
	}

	void theCapsDropTheOldestAndAnOversizeStepIsReported()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("settings.set"), {{QStringLiteral("key"), QStringLiteral("undohistory/steps")}, {QStringLiteral("value"), QStringLiteral("2")}}).ok);
		for (const QString& name : {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("d")})
		{
			QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), name}}).ok);
		}
		// settings.set is an undo step of its own, so the stack is that step and the four renames.
		const int depth = journalDepth();
		QVERIFY(depth >= 4);
		ControlResult saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), path(QStringLiteral("limit.mmp"))}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		QJsonObject report = saved.result.value(QStringLiteral("undo_history")).toObject();
		QVERIFY2(report.value(QStringLiteral("saved_steps")).toInt() == 2 && report.value(QStringLiteral("dropped_oldest")).toInt() == depth - 2
			&& !report.value(QStringLiteral("oversize")).toBool(), qPrintable(compact(report)));
		QCOMPARE(textOf(path(QStringLiteral("limit.mmp"))).count(QStringLiteral("<z:undostep")), 2);

		// A project whose compressed snapshot is over a 1 MB cap: ~2 MB of random text in a track
		// name (base64 of random bytes compresses to about three quarters of itself).
		QVERIFY(run(QStringLiteral("settings.set"), {{QStringLiteral("key"), QStringLiteral("undohistory/capmb")}, {QStringLiteral("value"), QStringLiteral("1")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), noise(1500 * 1024)}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("small again")}}).ok);
		const QString big = path(QStringLiteral("oversize.mmp"));
		saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), big}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		report = saved.result.value(QStringLiteral("undo_history")).toObject();
		// The newest step's pre-state carries the 2 MB name: over the cap alone, so nothing from it back is saved.
		QVERIFY2(report.value(QStringLiteral("oversize")).toBool() && report.value(QStringLiteral("saved_steps")).toInt() == 0
			&& report.value(QStringLiteral("oversize_bytes")).toDouble() > 1024.0 * 1024.0
			&& !report.value(QStringLiteral("warning")).toString().isEmpty()
			&& !report.value(QStringLiteral("written")).toBool(), qPrintable(compact(report)));
		QCOMPARE(textOf(big).count(QStringLiteral("<z:undostep")), 0);
		QVERIFY(textOf(big).contains(QStringLiteral("<z:undohistory")));  // the project's own choice still saved
	}

	//! Turning persistence OFF drops the snapshots the steps carried, and turning it back on cannot recapture
	//! them: that record is irreversible and control.undo refuses it. A switch that drops nothing stays reversible.
	void aSettingThatDropsSnapshotsIsNotReversible()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		// Persistence was never on, so no step carries a snapshot: nothing to drop, still reversible.
		const ControlResult quiet = run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("off")}});
		QVERIFY2(quiet.ok, qPrintable(quiet.errorMessage));
		QVERIFY2(lastTransaction().value(QStringLiteral("reversible")).toBool(), qPrintable(compact(lastTransaction())));

		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("one")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("two")}}).ok);

		// Turning it off now drops the snapshots of the two renames: the record must not claim a full inverse.
		const ControlResult off = run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("off")}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		const QJsonObject record = lastTransaction();
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("project.set_undo_history"));
		QVERIFY2(!record.value(QStringLiteral("reversible")).toBool(), qPrintable(compact(record)));
		const ControlResult undo = run(QStringLiteral("control.undo"));
		QCOMPARE(undo.errorKind, ControlErrorKind::Irreversible);
		QCOMPARE(run(QStringLiteral("project.undo_history")).result.value(QStringLiteral("setting")).toString(), QStringLiteral("off"));
	}

	//! The read command declares only the state it reports; `previous_setting` is the setter's
	//! answer (like `device.mpe_set`'s `previous_enabled`), not a field of the readable state.
	void previousSettingBelongsOnlyToTheSetter()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		QCOMPARE(UndoHistory::settingName(UndoHistory::instance().projectSetting()),
			QStringLiteral("default"));

		const ControlRegistry* registry = ControlRegistry::instance();
		const ControlCommand* getter = registry->command(QStringLiteral("project.undo_history"));
		QVERIFY(getter != nullptr);
		QVERIFY2(!getter->resultSchema.value(QStringLiteral("properties")).toObject()
			.contains(QStringLiteral("previous_setting")),
			"project.undo_history declares previous_setting but has no previous value to report");

		const ControlCommand* setter = registry->command(QStringLiteral("project.set_undo_history"));
		QVERIFY(setter != nullptr);
		QVERIFY(setter->resultSchema.value(QStringLiteral("properties")).toObject()
			.contains(QStringLiteral("previous_setting")));

		const ControlResult read = run(QStringLiteral("project.undo_history"));
		QVERIFY2(read.ok, qPrintable(read.errorMessage));
		QVERIFY(!read.result.contains(QStringLiteral("previous_setting")));
		QCOMPARE(read.result.value(QStringLiteral("setting")).toString(), QStringLiteral("default"));

		const ControlResult set = run(QStringLiteral("project.set_undo_history"),
			{{QStringLiteral("setting"), QStringLiteral("on")}});
		QVERIFY2(set.ok, qPrintable(set.errorMessage));
		QCOMPARE(set.result.value(QStringLiteral("previous_setting")).toString(), QStringLiteral("default"));
		QCOMPARE(set.result.value(QStringLiteral("setting")).toString(), QStringLiteral("on"));
	}

	/*! A command that pushes SEVERAL object checkpoints in one edit (each target checkpointed in
	 *  turn) still leaves ONE step, and that step keeps the pre-edit state the edit captured - even
	 *  with the saved-history step limit at 1. Every step of one edit carries the SAME capture, and
	 *  the merge keeps the EARLIEST copy ("earliest capture wins", docs/UNDO-HISTORY-PERSISTENCE.md
	 *  §2), so pruning the earliest copy while the newest step still held it left the command's one
	 *  step with no snapshot although the edit had captured one: the history lost an edit it had. */
	void aMergedStepKeepsTheSnapshotItsEditCaptured()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("settings.set"), {{QStringLiteral("key"), QStringLiteral("undohistory/steps")},
			{QStringLiteral("value"), QStringLiteral("1")}}).ok);
		Track* track = Engine::getSong()->findTrackById(base.trackId);
		QVERIFY(track != nullptr);
		ProjectJournal* journal = Engine::projectJournal();
		QVERIFY(journal != nullptr);
		journal->clearJournal();  // the fixture is not a step: the step is the command below

		// What ControlRegistry::runHandler brackets ONE command with, and what the command's own
		// object checkpoints do: the edit captures once and every step it pushes is given that
		// capture, so all of them carry the same state.
		const quint64 before = journal->topStepSerial();
		journal->beginEdit();
		track->addJournalCheckPoint();
		track->addJournalCheckPoint();
		journal->endEdit();
		journal->mergeCheckpointsSince(before);  // the merge runHandler does when the handler returns
		QCOMPARE(journalDepth(), 1);

		// The user's proof: the one step the command left is saved with the project.
		const QString file = path(QStringLiteral("merged.mmp"));
		const ControlResult saved = run(QStringLiteral("project.save"), {{QStringLiteral("path"), file}});
		QVERIFY2(saved.ok, qPrintable(saved.errorMessage));
		const QJsonObject report = saved.result.value(QStringLiteral("undo_history")).toObject();
		QVERIFY2(report.value(QStringLiteral("saved_steps")).toInt() == 1,
			qPrintable(QStringLiteral("the merged step lost its pre-edit snapshot: ") + compact(report)));
		QCOMPARE(textOf(file).count(QStringLiteral("<z:undostep")), 1);
	}

	//! A self-consistent history whose steps carry NO readable snapshot is
	//! discarded whole: the file's own bytes/sha256/fingerprint can all match
	//! (a crafted or foreign writer computes them over anything), so a step
	//! that does not inflate to a recognisable project document must not be
	//! accepted into undo history for a later undo to fail on - or inflate a
	//! zip bomb against. The history loads as nothing and says why, and a
	//! re-saved project carries no steps from it.
	void aHistoryWithUnreadableSnapshotsIsDiscarded()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("one")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("two")}}).ok);
		const QString file = path(QStringLiteral("crafted.mmp"));
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), file}}).ok);
		QCOMPARE(textOf(file).count(QStringLiteral("<z:undostep")), 2);

		// The payloads are not snapshots at all: plain bytes that no inflate
		// turns into a project document. The step's own bytes/sha256 are
		// rewritten to match, so the history stays self-consistent.
		QDomDocument document;
		{
			QFile in(file);
			QVERIFY(in.open(QIODevice::ReadOnly) && document.setContent(&in));
		}
		QDomElement history = document.documentElement().firstChildElement(QStringLiteral("song"))
			.firstChildElement(QStringLiteral("z:undohistory"));
		QVERIFY(!history.isNull());
		for (QDomElement step = history.firstChildElement(QStringLiteral("z:undostep")); !step.isNull();
			step = step.nextSiblingElement(QStringLiteral("z:undostep")))
		{
			rewriteStepAs(step, QByteArrayLiteral("this is not a snapshot"));
		}
		const QString crafted = path(QStringLiteral("crafted-bad.mmp"));
		{
			QFile out(crafted);
			QVERIFY(out.open(QIODevice::WriteOnly));
			QTextStream stream(&out);
			document.save(stream, 1);
		}
		QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), crafted}}).ok);
		const QJsonObject load = historyState().value(QStringLiteral("last_load")).toObject();
		QVERIFY2(load.value(QStringLiteral("found")).toBool() && load.value(QStringLiteral("loaded_steps")).toInt() == 0
			&& !load.value(QStringLiteral("discarded")).toString().isEmpty(), qPrintable(compact(load)));
		QCOMPARE(journalDepth(), 0);
		const QString resaved = path(QStringLiteral("crafted-resaved.mmp"));
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), resaved}}).ok);
		QCOMPARE(textOf(resaved).count(QStringLiteral("<z:undostep")), 0);
	}

	//! Saves the baseline with a genuine two-step history into \a file and
	//! returns the saved document (with its steps decoded by the caller).
	void saveTwoStepHistory(const Baseline& base, const QString& file)
	{
		QVERIFY(run(QStringLiteral("project.set_undo_history"), {{QStringLiteral("setting"), QStringLiteral("on")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("one")}}).ok);
		QVERIFY(run(QStringLiteral("track.rename"), {{QStringLiteral("track"), base.track}, {QStringLiteral("name"), QStringLiteral("two")}}).ok);
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), file}}).ok);
		QCOMPARE(textOf(file).count(QStringLiteral("<z:undostep")), 2);
	}

	//! Rewrites every step of \a document with \a payload (correctly hashed,
	//! so the history stays self-consistent) and writes \a document to \a to.
	void writeCraftedHistory(QDomDocument& document, const QByteArray& payload, const QString& to)
	{
		const QDomElement history = document.documentElement().firstChildElement(QStringLiteral("song"))
			.firstChildElement(QStringLiteral("z:undohistory"));
		QVERIFY(!history.isNull());
		for (QDomElement step = history.firstChildElement(QStringLiteral("z:undostep")); !step.isNull();
			step = step.nextSiblingElement(QStringLiteral("z:undostep")))
		{
			rewriteStepAs(step, payload);
		}
		QFile out(to);
		QVERIFY(out.open(QIODevice::WriteOnly));
		QTextStream stream(&out);
		document.save(stream, 1);
	}

	//! Requires the history in \a file to be discarded whole on open: found,
	//! no steps loaded, a stated reason, and no steps on the next save (a
	//! refused history is never re-emitted). The open starts from a clean,
	//! saved session, so no Q050-044 checkpoint step is taken; what the load
	//! itself leaves behind is measured on the stripped file first.
	void requireHistoryDiscarded(const QString& file, const QString& resaved)
	{
		// The load's own residue, measured: the same project with no history
		// section at all (what a build that does not know it sees).
		QDomDocument clean;
		{
			QFile in(file);
			QVERIFY(in.open(QIODevice::ReadOnly) && clean.setContent(&in));
		}
		QDomElement song = clean.documentElement().firstChildElement(QStringLiteral("song"));
		QDomElement history = song.firstChildElement(QStringLiteral("z:undohistory"));
		QVERIFY(!history.isNull());
		song.removeChild(history);
		const QString stripped = resaved + QStringLiteral(".stripped.mmp");
		{
			QFile out(stripped);
			QVERIFY(out.open(QIODevice::WriteOnly));
			QTextStream stream(&out);
			clean.save(stream, 1);
		}
		QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), stripped}}).ok);
		const int loadResidue = journalDepth();
		QVERIFY2(loadResidue <= 1,
			qPrintable(QStringLiteral("a history-less load left %1 step(s)").arg(loadResidue)));
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), resaved}}).ok);
		QVERIFY(!Engine::getSong()->isModified());

		QVERIFY(run(QStringLiteral("project.open"), {{QStringLiteral("path"), file}}).ok);
		const QJsonObject load = historyState().value(QStringLiteral("last_load")).toObject();
		QVERIFY2(load.value(QStringLiteral("found")).toBool() && load.value(QStringLiteral("loaded_steps")).toInt() == 0
			&& !load.value(QStringLiteral("discarded")).toString().isEmpty(), qPrintable(compact(load)));
		QVERIFY2(journalDepth() <= loadResidue,
			qPrintable(QStringLiteral("the discarded history added steps: depth %1 over residue %2")
				.arg(journalDepth()).arg(loadResidue)));
		QVERIFY(run(QStringLiteral("project.save"), {{QStringLiteral("path"), resaved}}).ok);
		QCOMPARE(textOf(resaved).count(QStringLiteral("<z:undostep")), 0);
	}

	//! A well-formed snapshot WITHOUT its <head> is refused by the restore
	//! loader (`Song::loadProject`: `dataFile.head().isNull()`), so it must
	//! not be accepted into a saved history either. The payload here is a
	//! genuine snapshot with only <head> removed, recompressed and correctly
	//! hashed: self-consistent, parseable, recognisable - and unrestorable.
	void aHistoryWithoutAHeadIsDiscarded()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		const QString file = path(QStringLiteral("headless.mmp"));
		saveTwoStepHistory(base, file);

		QDomDocument document;
		{
			QFile in(file);
			QVERIFY(in.open(QIODevice::ReadOnly) && document.setContent(&in));
		}
		const QVector<QByteArray> payloads = stepPayloads(document);
		QCOMPARE(payloads.size(), 2);
		QDomDocument snapshot = inflateSnapshot(payloads.first());
		const QDomElement head = snapshot.documentElement().firstChildElement(QStringLiteral("head"));
		QVERIFY(!head.isNull());
		snapshot.documentElement().removeChild(head);
		const QByteArray craftedPayload = deflateSnapshot(snapshot);
		QVERIFY2(!Engine::getSong()->restoreUndoSnapshot(craftedPayload),
			"the loader refuses a snapshot with no head: the case must stay a refusal case");
		writeCraftedHistory(document, craftedPayload, path(QStringLiteral("headless-bad.mmp")));
		requireHistoryDiscarded(path(QStringLiteral("headless-bad.mmp")), path(QStringLiteral("headless-resaved.mmp")));
	}

	//! A well-formed snapshot carrying a `local:` plugin path is refused by
	//! the restore loader (`Song::loadProject`: `dataFile.hasLocalPlugins()`),
	//! so it must not be accepted into a saved history either. The payload
	//! here is a genuine snapshot with a `local:` attribute added, recompressed
	//! and correctly hashed: self-consistent, parseable, recognisable - and
	//! unrestorable.
	void aHistoryWithLocalPluginPathsIsDiscarded()
	{
		const Baseline base = buildBaseline();
		QVERIFY(!base.track.isEmpty());
		const QString file = path(QStringLiteral("local.mmp"));
		saveTwoStepHistory(base, file);

		QDomDocument document;
		{
			QFile in(file);
			QVERIFY(in.open(QIODevice::ReadOnly) && document.setContent(&in));
		}
		const QVector<QByteArray> payloads = stepPayloads(document);
		QCOMPARE(payloads.size(), 2);
		QDomDocument snapshot = inflateSnapshot(payloads.first());
		QDomElement song = snapshot.documentElement().firstChildElement(QStringLiteral("song"));
		QVERIFY(!song.isNull());
		song.setAttribute(QStringLiteral("src"), QStringLiteral("local:evil.dll"));
		const QByteArray craftedPayload = deflateSnapshot(snapshot);
		QVERIFY2(!Engine::getSong()->restoreUndoSnapshot(craftedPayload),
			"the loader refuses local plugin paths: the case must stay a refusal case");
		writeCraftedHistory(document, craftedPayload, path(QStringLiteral("local-bad.mmp")));
		requireHistoryDiscarded(path(QStringLiteral("local-bad.mmp")), path(QStringLiteral("local-resaved.mmp")));
	}
};

QTEST_GUILESS_MAIN(UndoHistoryOptionsTest)
#include "UndoHistoryOptionsTest.moc"
