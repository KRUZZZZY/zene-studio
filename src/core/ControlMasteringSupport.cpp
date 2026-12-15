/*
 * ControlMasteringSupport.cpp - the shared helpers of the `mastering.*` command
 *                              group (SPEC A11-A16). See the header for what
 *                              each one is for.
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

#include "ControlMasteringSupport.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonValue>
#include <QProcess>
#include <QTemporaryDir>

#include "BounceInPlace.h"
#include "ControlDeviceSupport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "MasteringJob.h"
#include "ProjectJournal.h"
#include "TaskCenter.h"

namespace lmms
{
namespace control
{

namespace
{

//! The instance's memory of its own last run (see the header). Process-local
//! on purpose: it is the surface's record of a command's answer, not project
//! state, and loading another project must not resurrect it.
QJsonObject& lastRunStore()
{
	static QJsonObject store;
	return store;
}

/*! The run's state and, when it failed, why (see the header). A pair rather
 *  than one string because a failure has to say what went wrong, and the state
 *  alone cannot: `failed` with no reason is a report nobody can act on.
 */
struct RunState
{
	QString state = QStringLiteral("idle");
	QString error;
	TaskToken task;  //!< the task-area token of the run in flight (setMasteringRunState)
};

RunState& runStateStore()
{
	static RunState store;
	return store;
}

//! True for a name this group's outputs carry: a .wav file, whatever the case
//! of the suffix.
bool isWavName(const QString& name)
{
	return name.endsWith(QLatin1String(".wav"), Qt::CaseInsensitive);
}

} // namespace

QStringList masteringGenreNames()
{
	return {QStringLiteral("ambient"), QStringLiteral("classical"),
		QStringLiteral("contemporary-alt-r-and-b"), QStringLiteral("electronic"),
		QStringLiteral("folk"), QStringLiteral("hip-hop"), QStringLiteral("jazz"),
		QStringLiteral("pop"), QStringLiteral("rock")};
}

QStringList masteringDeliveryTargetNames()
{
	QStringList names;
	for (const MasteringCandidate& candidate : MasteringJob::defaultCandidates())
	{
		if (!names.contains(candidate.target.name)) { names.append(candidate.target.name); }
	}
	return names;
}

int masteringGenreMaxLength()
{
	int longest = 0;
	for (const QString& name : masteringGenreNames())
	{
		longest = std::max(longest, static_cast<int>(name.size()));
	}
	return longest;
}

QJsonValue masteringChoiceJson(const QString& choice)
{
	return choice.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(choice);
}

QStringList masteringWavFiles(const QString& directory)
{
	const QDir dir(directory);
	if (!dir.exists())
	{
		return QStringList();
	}

	QStringList files;
	// NOT filtered by QDir::Readable: an unreadable .wav is still a file this run
	// may overwrite, so it has to be enumerated here and refused by the capture
	// below (which names the file) rather than silently left out - a file missing
	// from the capture is one whose old bytes the inverse does not hold.
	const QStringList entries = dir.entryList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
	for (const QString& name : entries)
	{
		if (isWavName(name))
		{
			files.append(dir.absoluteFilePath(name));
		}
	}
	return files;
}

bool captureMasteringWavDirectory(const QString& directory, QMap<QString, QByteArray>* capture,
	ControlResult* error)
{
	capture->clear();
	const QStringList files = masteringWavFiles(directory);

	// The bound is checked against the SIZES before a byte is read, so an
	// oversized directory is refused without loading any of it.
	qint64 total = 0;
	for (const QString& path : files)
	{
		total += QFileInfo(path).size();
	}
	if (total > MasteringCaptureLimitBytes)
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("%1 already holds %2 bytes of wav files and this command's recorded "
				"inverse is bounded at %3: mastering.run is refused rather than performed "
				"without an inverse. Master into an empty directory, or move those files away "
				"first")
				.arg(QDir::toNativeSeparators(directory)).arg(total)
				.arg(MasteringCaptureLimitBytes));
		return false;
	}

	for (const QString& path : files)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
		{
			*error = ControlResult::failure(ControlErrorKind::Refused,
				QStringLiteral("cannot read %1 to record this command's inverse: %2")
					.arg(path, file.errorString()));
			return false;
		}
		capture->insert(path, file.readAll());
	}
	return true;
}

QJsonArray masteringFileFacts(const QStringList& paths)
{
	QJsonArray facts;
	for (const QString& path : paths)
	{
		const QFileInfo info(path);
		QJsonObject entry;
		entry.insert(QStringLiteral("path"), path);
		entry.insert(QStringLiteral("exists"), info.exists());
		entry.insert(QStringLiteral("bytes"), info.exists() ? info.size() : 0);
		// Measured from the file, not asserted: an empty hash means the file is
		// gone or unreadable, which is exactly what a reader must be able to see.
		entry.insert(QStringLiteral("sha256"),
			info.exists() ? BounceInPlace::sha256OfFile(path) : QString());
		facts.append(entry);
	}
	return facts;
}

QJsonObject masteringCaptureJson(const QString& directory, const QMap<QString, QByteArray>& before,
	const QStringList& created)
{
	QJsonArray held;
	for (auto it = before.constBegin(); it != before.constEnd(); ++it)
	{
		QJsonObject entry;
		entry.insert(QStringLiteral("path"), it.key());
		entry.insert(QStringLiteral("bytes"), it.value().size());
		entry.insert(QStringLiteral("sha256"), controlSha256OfBytes(it.value()));
		held.append(entry);
	}

	QJsonArray createdNames;
	for (const QString& path : created) { createdNames.append(path); }

	QJsonObject out;
	out.insert(QStringLiteral("directory"), directory);
	out.insert(QStringLiteral("held_before"), held);
	out.insert(QStringLiteral("held_before_count"), held.size());
	out.insert(QStringLiteral("created"), createdNames);
	out.insert(QStringLiteral("created_count"), createdNames.size());
	out.insert(QStringLiteral("capture_limit_bytes"), MasteringCaptureLimitBytes);
	return out;
}

namespace
{

/*! Applies one recorded mastering inverse and returns why it could not be
 *  applied completely: an empty string when every operation succeeded, otherwise
 *  the refusals, `'; '`-joined.
 *
 *  The results are the reason this is a function rather than two loops inside the
 *  closure: a journal action is `void` (see control::addUndoStep), so a removal
 *  or a write the filesystem refused has no other way back to the caller. Every
 *  operation is ATTEMPTED - one refused file does not abandon the rest of the
 *  inverse - and each refusal is collected; the closure reports the joined reason
 *  ONCE through recordActionRestoreFailure, which control.undo turns into a typed
 *  `Refused` naming the file. Before this, undo answered `undone: true` over
 *  files that were still on disk (cluster 4056, BUG 8).
 *
 *  UI thread only, like every helper in this file: an undo is never an
 *  audio-thread operation.
 */
QString applyMasteringInverse(const QStringList& created,
	const QMap<QString, QByteArray>& before)
{
	QStringList failures;
	for (const QString& path : created)
	{
		// 1. What the run created is REMOVED. This half is the whole inverse on
		//    a first run into an empty directory: a revision that never existed
		//    cannot be restored, only deleted. A name that is already gone is not
		//    a failure - the inverse's goal (the file is absent) already holds.
		if (!QFile::exists(path)) { continue; }
		QFile file(path);
		if (!file.remove())
		{
			failures.append(QStringLiteral("could not remove %1 that mastering.run created: %2")
				.arg(path, file.errorString()));
		}
	}
	for (auto it = before.constBegin(); it != before.constEnd(); ++it)
	{
		// 2. What the run REPLACED is written back byte for byte. A file the run
		//    left untouched is rewritten with identical bytes, which is a no-op
		//    rather than a decision this step has to make.
		QFile file(it.key());
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		{
			failures.append(QStringLiteral("could not write %1 back as it was before the run: %2")
				.arg(it.key(), file.errorString()));
			continue;
		}
		const qint64 written = file.write(it.value());
		if (written != it.value().size())
		{
			// A SHORT write is a failure too: the file does not hold what it held
			// before the run, and the bytes that are missing are the ones the
			// caller would hear.
			failures.append(QStringLiteral("could not write %1 back as it was before the run: wrote "
				"%2 of %3 bytes: %4")
				.arg(it.key()).arg(written).arg(it.value().size()).arg(file.errorString()));
		}
	}
	return failures.join(QStringLiteral("; "));
}

} // namespace

void recordMasteringUndo(const QStringList& created, const QMap<QString, QByteArray>& before)
{
	if (created.isEmpty() && before.isEmpty())
	{
		// Nothing on disk changed, so there is nothing to take back. Recording a
		// step here would cost the caller one Ctrl+Z for a no-op.
		return;
	}
	const QStringList createdCopy = created;
	const QMap<QString, QByteArray> beforeCopy = before;
	ProjectJournal* journal = Engine::projectJournal();
	const quint64 stepBefore = journal != nullptr ? journal->topStepSerial() : 0;
	addUndoStep([createdCopy, beforeCopy]() {
		// The inverse is applied by applyMasteringInverse, and what it could not do
		// is REPORTED rather than swallowed: the closure is `void`, so
		// recordActionRestoreFailure is the one channel that reaches control.undo
		// (and the GUI's Ctrl+Z), which must not answer "undone" over files that
		// are still there.
		const QString why = applyMasteringInverse(createdCopy, beforeCopy);
		if (!why.isEmpty())
		{
			recordActionRestoreFailure(
				QStringLiteral("the mastering.run outputs were NOT fully taken back - %1").arg(why));
		}
	});
	// The run's record was written from its ACK, before this step existed (it says
	// `step: 0` and `applies: "journal_later"`). This is the step, so the record is told
	// about it and becomes the newest record: without that, the record of a command that
	// ran WHILE the render rendered stays on top and control.undo names this step an
	// "unrecorded edit" instead of the run it takes back (cluster 3052). The serial is
	// read, not assumed: a journal that is not journalling refuses the push, and a step
	// that was not pushed must not be adopted.
	const quint64 step = journal != nullptr ? journal->topStepSerial() : 0;
	if (step != stepBefore && ControlRegistry::instance() != nullptr)
	{
		ControlRegistry::instance()->adoptDeferredStep(QStringLiteral("mastering.run"), step);
	}
}

QJsonObject masteringLastRun()
{
	return lastRunStore();
}

void setMasteringLastRun(const QJsonObject& report)
{
	lastRunStore() = report;
}

QString masteringRunState()
{
	return runStateStore().state;
}

QString masteringRunError()
{
	return runStateStore().error;
}

void setMasteringRunState(const QString& state, const QString& error)
{
	runStateStore().state = state;
	runStateStore().error = error;
	// 0.5.0 theme 24: the one run in flight is listed in the task area. It runs to its end - there is no cancel - and
	// the child process cannot say how far it is. The acknowledgement and its reply are unchanged.
	const void* key = &runStateStore();
	if (state == QLatin1String("running"))
	{
		runStateStore().task = TaskCenter::instance().begin(key, 0, {QStringLiteral("mastering"), QObject::tr("Master the mix"), {}, {}, false});
	}
	else if (state == QLatin1String("completed")) { TaskCenter::instance().finish(runStateStore().task, TaskState::Done); }
	else if (state == QLatin1String("failed")) { TaskCenter::instance().finish(runStateStore().task, TaskState::Failed, error); }
}

bool readMasteringReportFile(const QString& path, QJsonObject* report,
	ControlResult* error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the mastering run wrote no report at %1").arg(path));
		return false;
	}
	const QByteArray bytes = file.readAll();
	QJsonParseError parse{};
	const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse);
	if (parse.error != QJsonParseError::NoError || !document.isObject())
	{
		*error = ControlResult::failure(ControlErrorKind::Refused,
			QStringLiteral("the mastering run's report at %1 is not a JSON object: %2")
				.arg(path, parse.errorString()));
		return false;
	}
	*report = document.object();
	return true;
}

namespace
{

//! How much of a render child's stderr a failure quotes: enough for the
//! engine's own refusal text, bounded so a runaway child cannot fill memory.
constexpr int ChildErrorKeep = 600;

//! The child's own stderr text, bounded (see ChildErrorKeep). It is what a
//! failure quotes: the engine's refusal, not this handler's guess at it.
QString childErrorText(const QString& errorPath)
{
	QFile errorFile(errorPath);
	if (!errorFile.open(QIODevice::ReadOnly)) { return QString(); }
	// Only the tail is read: the bound is on memory too, not just on the quote.
	errorFile.seek(std::max<qint64>(0, errorFile.size() - ChildErrorKeep));
	return QString::fromUtf8(errorFile.read(ChildErrorKeep)).trimmed();
}

/*! The paths one run's report says it wrote: the single source render and every
 *  candidate, each the exact path the child handed its writer
 *  (MasteringReport.cpp's `source_render_file` and `candidates[].file`, both
 *  built by MasteringJob from the directory the caller named).
 */
QStringList reportedRunFiles(const QJsonObject& report)
{
	QStringList files;
	const QString source = report.value(QStringLiteral("source_render_file")).toString();
	if (!source.isEmpty()) { files.append(source); }
	for (const QJsonValue& row : report.value(QStringLiteral("candidates")).toArray())
	{
		const QString file = row.toObject().value(QStringLiteral("file")).toString();
		if (!file.isEmpty()) { files.append(file); }
	}
	return files;
}

//! True for a path a mastering run may own: a .wav directly inside \a directory.
//! That is the only shape its own outputs have (one source render and one file
//! per candidate), and it is the only shape its recorded inverse may remove.
bool isRunOutputPath(const QString& path, const QString& directory)
{
	const QFileInfo info(path);
	// Both sides are cleaned: an accepted out_dir may carry redundant components
	// ("/./" or "/sub/../"), and those are the same directory either way.
	return info.isAbsolute() && isWavName(info.fileName())
		&& QDir::cleanPath(info.absolutePath()) == QDir::cleanPath(directory);
}

/*! What this run created, for its recorded inverse and for
 *  `created`/`created_count`: the files its own report names, minus every path
 *  the before-state capture already held (a replaced revision is what the
 *  capture restores, not something the run created).
 *
 *  OWNERSHIP IS DECLARED, NEVER INFERRED FROM THE DIRECTORY. The pre-fix shape
 *  diffed the directory before and after the run, so any .wav another process
 *  added to out_dir while the child rendered was recorded as this run's output
 *  and REMOVED by control.undo - a file the run never wrote, deleted by its
 *  inverse (cluster new-p8-77). A file the report does not name is never
 *  removed, and only a path the run could own is accepted, so a report that
 *  names something outside the directory cannot reach outside it.
 */
QStringList filesCreatedByRun(const QJsonObject& report, const QString& outDir,
	const QMap<QString, QByteArray>& before)
{
	const QString directory = QDir::cleanPath(QDir(outDir).absolutePath());
	// Comparisons are made on cleaned paths on both sides. The report names the
	// files exactly as the child built them from the accepted out_dir, which may
	// carry redundant components ("<out>/./" or "<out>/sub/../"); the capture
	// keys are the enumeration's clean spelling. Comparing the raw report path
	// against the capture therefore called every rewrite of a prior revision a
	// creation, and the undo would have removed a file it then had to restore.
	QStringList held;
	for (auto it = before.constBegin(); it != before.constEnd(); ++it)
	{
		held.append(QDir::cleanPath(it.key()));
	}
	QStringList created;
	for (const QString& reported : reportedRunFiles(report))
	{
		const QString path = QDir::cleanPath(reported);
		if (!isRunOutputPath(path, directory) || held.contains(path) || created.contains(path))
		{
			continue;
		}
		created.append(path);
	}
	return created;
}

/*! The files the run's OWN report says it wrote: its one source render, which
 *  every run re-renders over the previous one, and each candidate's `file`.
 *
 *  This is the record `replaced_count` is counted from, because the directory
 *  cannot answer that question on its own: a prior revision the run rewrote with
 *  freshly rendered bytes and one it never touched look the same to a size check,
 *  and a run that re-renders identical bytes DID replace the file. The report is
 *  the run's account of what it wrote, and it names every one of them.
 */
QStringList filesWrittenBy(const QJsonObject& report)
{
	QStringList written;
	const QString source = report.value(QStringLiteral("source_render_file")).toString();
	if (!source.isEmpty()) { written.append(QDir::cleanPath(source)); }
	const QJsonArray candidates = report.value(QStringLiteral("candidates")).toArray();
	for (const QJsonValue& candidate : candidates)
	{
		const QString file = candidate.toObject().value(QStringLiteral("file")).toString();
		if (!file.isEmpty()) { written.append(QDir::cleanPath(file)); }
	}
	return written;
}

/*! How many revisions the output directory already held that THIS run wrote
 *  over: the captured files whose path the run reports having written.
 *
 *  NOT the size of the capture. The capture holds every .wav the directory held,
 *  because undo has to be able to write any of them back; a wav the run never
 *  wrote - a take of somebody else's mix that happened to be in the directory -
 *  is captured for that reason and is not a revision this run replaced (cluster
 *  new-p10-74).
 */
int replacedCount(const QMap<QString, QByteArray>& before, const QJsonObject& report)
{
	const QStringList written = filesWrittenBy(report);
	int count = 0;
	for (auto it = before.constBegin(); it != before.constEnd(); ++it)
	{
		// The capture side is cleaned too, for the same reason as in
		// filesCreatedByRun: a key spelled with redundant components is the
		// same file the cleaned report path names.
		if (written.contains(QDir::cleanPath(it.key()))) { ++count; }
	}
	return count;
}

/*! The document the run publishes, and the shape `mastering.get_state`'s
 *  `last_run` has carried since the verb existed: the child's own report
 *  (candidate_count, render_count, the per-candidate measurements) plus the
 *  facts this side measured - the directory, the files as they are now, what the
 *  run created and how many revisions it replaced.
 */
QJsonObject runResultDocument(const QJsonObject& report, const QString& outDir,
	const QStringList& created, const QMap<QString, QByteArray>& before,
	const QString& genre, const QString& deliveryTarget)
{
	QJsonObject result = report;
	result.insert(QStringLiteral("out_dir"), outDir);
	// The child's own choice labels win: they are what the child wrote into its report.
	// This side fills a key only when the child's document lacks it, so the two cannot
	// silently disagree.
	if (!result.contains(QStringLiteral("genre")))
	{
		result.insert(QStringLiteral("genre"), masteringChoiceJson(genre));
	}
	if (!result.contains(QStringLiteral("delivery_target")))
	{
		result.insert(QStringLiteral("delivery_target"), masteringChoiceJson(deliveryTarget));
	}
	// Every candidate row carries the same two labels, so a row read on its own still says
	// what the run was asked for.
	if (result.value(QStringLiteral("candidates")).isArray())
	{
		QJsonArray rows = result.value(QStringLiteral("candidates")).toArray();
		for (int i = 0; i < rows.size(); ++i)
		{
			QJsonObject row = rows.at(i).toObject();
			if (!row.contains(QStringLiteral("genre")))
			{
				row.insert(QStringLiteral("genre"), masteringChoiceJson(genre));
			}
			if (!row.contains(QStringLiteral("delivery_target")))
			{
				row.insert(QStringLiteral("delivery_target"), masteringChoiceJson(deliveryTarget));
			}
			rows.replace(i, row);
		}
		result.insert(QStringLiteral("candidates"), rows);
	}
	result.insert(QStringLiteral("files"), masteringFileFacts(masteringWavFiles(outDir)));
	result.insert(QStringLiteral("created"), QJsonArray::fromStringList(created));
	result.insert(QStringLiteral("created_count"), created.size());
	// The prior revisions THIS run wrote over - not the whole capture, which also
	// holds the wavs the run left alone (replacedCount's comment says why).
	result.insert(QStringLiteral("replaced_count"), replacedCount(before, report));
	result.insert(QStringLiteral("renderer"),
		QStringLiteral("zene master (the shipped CLI action, in a child process on a serialised "
			"copy of the session; the running instance's audio engine is not touched)"));
	result.insert(QStringLiteral("render_sample_rate"), MasteringRenderSampleRate);
	result.insert(QStringLiteral("note"),
		QStringLiteral("%1 candidate files were written into out_dir by ONE project render, and "
			"every one was measured against its own named target. No candidate is preferred and "
			"none is ranked or called best - see mastering.list_candidates' note. The session is "
			"NOT modified: the child renders a serialised copy. UNDO takes the files back (the "
			"created ones are removed, replaced revisions are restored); `mastering.get_state` "
			"reads the same report back, and its `files` field is hashed live, so an edit made "
			"after the run is visible").arg(result.value(QStringLiteral("candidate_count")).toInt()));
	result.insert(QStringLiteral("__transaction"), masteringRunInverse(outDir, created, before));
	return result;
}

} // namespace


MasteringPendingRun::MasteringPendingRun() = default;

/*! Owns both members: `process` (deleting a QProcess that is still running kills
 *  its child, which is what a run cut short needs) and `scratch` (whose
 *  destructor removes the directory). Without this the run's serialised session
 *  and report would stay in the temp directory after the run - the leak the
 *  pre-fix shape had, in a new place.
 */
MasteringPendingRun::~MasteringPendingRun()
{
	delete process;
	delete scratch;
}

namespace
{
//! The one slot: at most one mastering.run is in flight, so the pointer doubles
//! as the busy fact a second concurrent run is refused on.
MasteringPendingRun*& pendingSlot()
{
	static MasteringPendingRun* pending = nullptr;
	return pending;
}
} // namespace

MasteringPendingRun* masteringPendingRun()
{
	return pendingSlot();
}

void setMasteringPendingRun(MasteringPendingRun* run)
{
	pendingSlot() = run;
}

//! The inverse descriptor that travels with the result. There is no command that
//! deletes a candidate set, so the recorded operation is named for what it does
//! and `applies` stays at its default "journal": the action checkpoint on the
//! engine's own undo stack is what control.undo unwinds.
//!
//! \a createdKnown is FALSE for the ACK, and that is the one place this verb's
//! asynchronous shape costs something: the registry records a transaction from
//! the REPLY (ControlRegistry::recordTransactionOf), so the ACK must describe
//! the inverse before the run has created anything. Which files the run creates
//! is known only when its report arrives, and the report NAMES them, so the ACK
//! declares exactly that (`created_not_yet_known`) instead of naming files it
//! has not seen; the completed run's document carries the real
//! `created`/`created_count`.
QJsonObject masteringRunInverse(const QString& outDir, const QStringList& created,
	const QMap<QString, QByteArray>& before, bool createdKnown)
{
	QJsonObject inverseArgs;
	inverseArgs.insert(QStringLiteral("out_dir"), outDir);
	inverseArgs.insert(QStringLiteral("created"), QJsonArray::fromStringList(created));

	QJsonObject inverse;
	inverse.insert(QStringLiteral("op"),
		QStringLiteral("remove the files this run created and write the captured revisions back"));
	inverse.insert(QStringLiteral("args"), inverseArgs);
	// The run answers before it finishes, so its journal step arrives after the record (applies "journal_later").
	inverse.insert(QStringLiteral("applies"), createdKnown ? QStringLiteral("journal") : QStringLiteral("journal_later"));

	QJsonObject capture = masteringCaptureJson(outDir, before, created);
	if (!createdKnown) { capture.insert(QStringLiteral("created_not_yet_known"), true); }

	QJsonObject payload;
	payload.insert(QStringLiteral("before"), capture);
	payload.insert(QStringLiteral("inverse"), inverse);
	payload.insert(QStringLiteral("reversible"), true);
	payload.insert(QStringLiteral("mechanism"),
		QStringLiteral("action checkpoint: the run's outputs are FILES in a directory outside the "
			"project, so no Song checkpoint carries them and no live object restores them. The "
			"recorded step removes every file the run created (before.created) and writes the "
			"revisions the directory already held (before.held_before) back byte for byte, both "
			"captured before the first write and bounded at before.capture_limit_bytes. A "
			"mastering run answers with an ACK before it finishes, so this record is written while "
			"the render is still in flight: `before.created` is empty and `before."
			"created_not_yet_known` says why - the set is the one the child's own report "
			"names when the run completes (never a before/after scan of the directory, which "
			"would claim a wav another process added while the render ran) and is reported as "
			"`created`/`created_count` in the run's own document "
			"(mastering.get_state's `last_run`) - and the recorded undo step is applied on the "
			"engine's undo stack at that same completion, so control.undo must not be asked to "
			"take this run back until mastering.get_state's `state` reads completed. ONE-WAY: "
			"there is no redo half (a faithful redo would have to hold the run's own outputs), so "
			"control.redo has nothing to replay - re-issue mastering.run instead"));
	return payload;
}


/*! Finish one run, on the application thread the child's QProcess lives on: read
 *  the report the child wrote, record the inverse of the files it created, and
 *  publish the result for `mastering.get_state`. A failure is published too - the
 *  ACK has already left the socket, so this is the only place a client can learn
 *  that the run produced no candidate set.
 *
 *  Takes ownership of \a run and deletes it, which kills any surviving child and
 *  removes the run's scratch directory.
 */
void completeMasteringRun(MasteringPendingRun* run, bool finished, int exitCode)
{
	// The one guard that makes the signal lambdas safe: a QProcess is deleted in
	// the same breath as its run, so a signal already queued for a run that has
	// been completed or aborted must be a no-op. Only the POINTER is compared
	// here, so a stale id is ignored without ever being dereferenced.
	if (masteringPendingRun() != run) { return; }
	setMasteringPendingRun(nullptr);

	QJsonObject report;
	ControlResult reportError;
	if (!finished || exitCode != 0
		|| !readMasteringReportFile(run->reportPath, &report, &reportError))
	{
		const QString childError = childErrorText(run->errorPath);
		const QString why = childError.isEmpty() ? reportError.errorMessage : childError;
		setMasteringRunState(QStringLiteral("failed"),
			QStringLiteral("the mastering run failed (exit %1) and the session is unchanged: %2")
				.arg(exitCode)
				.arg(why.isEmpty() ? QStringLiteral("the child process reported no reason") : why));
	}
	else
	{
		const QStringList created = filesCreatedByRun(report, run->outDir, run->before);
		recordMasteringUndo(created, run->before);
		setMasteringLastRun(runResultDocument(report, run->outDir, created, run->before,
			run->genre, run->deliveryTarget));
		setMasteringRunState(QStringLiteral("completed"));
	}

	// `finished` is being emitted BY this process object, so it must not be
	// deleted inside its own emission: hand it to the event loop, and drop the
	// pointer so the run's destructor does not delete it a second time.
	run->process->deleteLater();
	run->process = nullptr;
	delete run;
}

/*! `mastering.run`: validate, capture the inverse, serialise the session, START
 *  the render child and answer. It never waits for the render - see this file's
 *  header for why that is the whole point of the verb's shape.
 */
} // namespace control
} // namespace lmms
