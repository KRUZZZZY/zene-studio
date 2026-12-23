/*
 * RevisionTimelineGit.cpp - the project's own git history as revision entries,
 *                          and the bytes of one commit's copy of it
 *                          (feature-list row 76's third artefact).
 *
 * Bounded by RevisionTimelineBounds::GitTimeoutMs, because a control handler
 * runs on the UI thread and an unbounded child would stall the whole surface.
 * ONE deadline covers the whole child: starting it and waiting for it to finish
 * share that bound instead of each taking a full one (cluster 5291), so no git
 * command can hold the caller for nearly twice what the bound advertises.
 * Optional in both directions: a machine without git, a project outside any
 * repository, and a command that fails all produce NO entries and a `git` object
 * that says which - a timeline is never failed by its git half.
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
 * You should have received a copy of the GNU General Public License along
 * with this program (see COPYING); if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include "RevisionTimelineGit.h"

#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTimeZone>

#include <algorithm>
#include <chrono>

namespace lmms
{
namespace control
{
namespace timelineGit
{

namespace
{

using Bounds = RevisionTimelineBounds;

//! The most standard output one command may leave in memory (the `git log` over ten
//! commits and the `cat-file --batch-check` answer are far below it). Over this the
//! child is killed: the output is read WHILE it runs, so the cap bounds memory, not
//! just what is kept afterwards.
constexpr qint64 DefaultMaxOutputBytes = 1024 * 1024;

//! The widest a commit subject is listed, in display columns (`%<(N,trunc)`): the
//! `%s` of `git log` is a commit's whole first line, which has no length limit.
constexpr int MaxSubjectColumns = 200;

#ifdef LMMS_TESTING
//! The hooks setRunHooksForTest() installs. Empty means the product's own
//! `git`, clock and no witness.
RunHooks& runHooks()
{
	static RunHooks hooks;
	return hooks;
}
#endif

//! The `git` to run, resolved once (QStandardPaths caches behind the scenes).
//! Empty when the machine has none, which is one of the reasons a timeline
//! reports no git entries.
QString gitExecutable()
{
#ifdef LMMS_TESTING
	if (runHooks().program) { return runHooks().program(); }
#endif
	static const QString path = QStandardPaths::findExecutable(QStringLiteral("git"));
	return path;
}

//! "Now" on a monotonic clock, in milliseconds: the origin of the ONE deadline a
//! `git` child gets. Replaceable by the test seam, so a regression test can age
//! that deadline instead of waiting for it.
qint64 monotonicNowMs()
{
#ifdef LMMS_TESTING
	if (runHooks().nowMs) { return runHooks().nowMs(); }
#endif
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
}

/*! Milliseconds left of the budget that runs until @a deadline, and never more
 *  than Bounds::GitTimeoutMs: what EACH wait of one child is given, so starting
 *  the child and waiting for it share a single bound instead of each spending a
 *  full one (cluster 5291). Zero once the deadline has passed - QProcess reads 0
 *  as "not at all" - so the child is given up on rather than waited out again. */
int remainingBudgetMs(const qint64 deadline)
{
	const qint64 left = deadline - monotonicNowMs();
	if (left <= 0) { return 0; }
	return static_cast<int>(std::min<qint64>(left, Bounds::GitTimeoutMs));
}

//! One bounded wait on @a process - starting it, or waiting for it to finish -
//! spending only what is left of @a deadline.
bool waitWithin(QProcess& process, const qint64 deadline, const bool startup)
{
	const int budgetMs = remainingBudgetMs(deadline);
#ifdef LMMS_TESTING
	if (runHooks().onWait) { runHooks().onWait(budgetMs, startup); }
#endif
	return startup ? process.waitForStarted(budgetMs) : process.waitForFinished(budgetMs);
}

//! Reads the child's standard output until it finishes, the shared deadline passes
//! or more than \a maxBytes arrive; the last two kill it. True only on a clean finish.
bool collectOutput(QProcess& process, const qint64 deadline, QByteArray* out,
	const qint64 maxBytes)
{
	const int budgetMs = remainingBudgetMs(deadline);
#ifdef LMMS_TESTING
	if (runHooks().onWait) { runHooks().onWait(budgetMs, false); }
#endif
	while (process.state() != QProcess::NotRunning)
	{
		const int left = remainingBudgetMs(deadline);
		if (left <= 0)
		{
			process.kill();
			process.waitForFinished();
			return false;
		}
		process.waitForReadyRead(left);
		out->append(process.readAllStandardOutput());
		if (out->size() > maxBytes)
		{
			process.kill();
			process.waitForFinished();
			return false;
		}
	}
	out->append(process.readAllStandardOutput());
	return out->size() <= maxBytes;
}

//! Runs \a args under \a dir, bounded by ONE deadline: startup and execution
//! share the timeout rather than each taking a full one, and by \a maxBytes of
//! output. False when git is absent, the command could not start, it timed out,
//! it printed more than \a maxBytes, or it exited non-zero - every one of which
//! means "no git entries" and never "a failed timeline".
//! \a input, when set, is written to the child's stdin (cat-file's batch modes
//! read their object list there).
bool runGit(const QString& dir, const QStringList& args, QByteArray* out,
	const QByteArray& input = QByteArray(), qint64 maxBytes = DefaultMaxOutputBytes)
{
	const QString git = gitExecutable();
	if (git.isEmpty()) { return false; }
	const qint64 deadline = monotonicNowMs() + Bounds::GitTimeoutMs;
	QProcess process;
	process.setWorkingDirectory(dir);
	process.setStandardErrorFile(QProcess::nullDevice());
	process.start(git, args);
	if (!waitWithin(process, deadline, true)) { return false; }
	if (!input.isEmpty())
	{
		process.write(input);
		process.closeWriteChannel();
	}
	QByteArray collected;
	if (!collectOutput(process, deadline, &collected, maxBytes)) { return false; }
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) { return false; }
	*out = collected;
	return true;
}

//! The reason a `git` report carries when no history could be read.
QString noHistoryReason(const QString& projectPath)
{
	if (gitExecutable().isEmpty())
	{
		return QStringLiteral("no 'git' executable on this machine: the timeline lists the "
			"artefacts on disk only");
	}
	return QStringLiteral("git could not report a history for %1 (not a repository, no commits "
		"for the file, or the command failed within %2 ms)")
		.arg(projectPath).arg(Bounds::GitTimeoutMs);
}

//! One "git:<short-sha>" entry per line of `git log`'s %h/%H/%ct/%s output, which
//! arrive newest first. The id is the SHORT sha (what a caller reads and passes
//! back) while the entry carries the FULL one: the size lookup and `cat-file`
//! specs use it, and a short sha is only resolvable while it stays unambiguous.
//! A line that does not carry all four fields is skipped rather than guessed at.
QVector<RevisionEntry> parseGitLog(const QByteArray& out)
{
	QVector<RevisionEntry> entries;
	const QStringList lines = QString::fromUtf8(out).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	for (const QString& line : lines)
	{
		const QStringList fields = line.split(QChar(0x1f));
		if (fields.size() < 4) { continue; }
		RevisionEntry entry;
		entry.id = QStringLiteral("git:") + fields.at(0);
		entry.source = QStringLiteral("git");
		entry.commit = fields.at(1);
		entry.timestamp = QDateTime::fromSecsSinceEpoch(fields.at(2).toLongLong()).toUTC();
		entry.note = fields.at(3);
		// `%<(N,trunc)` pads a short subject with spaces to N columns.
		while (entry.note.endsWith(QLatin1Char(' '))) { entry.note.chop(1); }
		entries.append(entry);
	}
	return entries;
}

/*! Fills each entry's `bytes` with the size of the commit's copy of the project.
 *
 *  ONE `git cat-file --batch-check` for the whole list - the batch mode reads the
 *  object specs from stdin and answers one line each, IN THE ORDER THEY WERE
 *  SENT, so ten commits cost one child process rather than ten. The answer's
 *  first field is the BLOB's own object name, not the commit's, which is exactly
 *  why the pairing is positional rather than a name match (measured: matching on
 *  the name left every git entry at 0 bytes, because a blob sha is not a commit
 *  sha). A spec git could not resolve answers "missing": that entry keeps 0 AND
 *  the report says how many were unresolved, rather than reporting an unmeasured
 *  revision as an empty one.
 */
void fillCommitSizes(const QString& projectPath, QVector<RevisionEntry>* entries,
	QJsonObject* report)
{
	if (entries->isEmpty()) { return; }
	const QString dir = QFileInfo(projectPath).absolutePath();
	const QString suffix = QStringLiteral(":./") + QFileInfo(projectPath).fileName();
	QStringList specs;
	for (const RevisionEntry& entry : *entries) { specs.append(entry.commit + suffix); }

	QByteArray out;
	const QStringList args{QStringLiteral("-C"), dir, QStringLiteral("cat-file"),
		QStringLiteral("--batch-check")};
	if (!runGit(dir, args, &out, (specs.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()))
	{
		report->insert(QStringLiteral("sizes"),
			QStringLiteral("unknown: `git cat-file --batch-check` did not answer within %1 ms")
				.arg(Bounds::GitTimeoutMs));
		return;
	}

	const QStringList lines = QString::fromUtf8(out).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
	if (lines.size() != entries->size())
	{
		report->insert(QStringLiteral("sizes"),
			QStringLiteral("unknown: git answered %1 of %2 object specs, so the sizes could not "
				"be paired").arg(lines.size()).arg(entries->size()));
		return;
	}
	int measured = 0;
	int unresolved = 0;
	for (int index = 0; index < lines.size(); ++index)
	{
		const QStringList fields = lines.at(index).split(QLatin1Char(' '));
		bool ok = false;
		const qint64 size = fields.isEmpty() ? 0 : fields.last().toLongLong(&ok);
		if (!ok)
		{
			// "missing" or "ambiguous": what git could not resolve is not size 0.
			++unresolved;
			continue;
		}
		(*entries)[index].bytes = size;
		++measured;
	}
	report->insert(QStringLiteral("sizes_measured"), measured);
	if (unresolved > 0) { report->insert(QStringLiteral("sizes_unresolved"), unresolved); }
}

} // namespace

#ifdef LMMS_TESTING
void setRunHooksForTest(RunHooks hooks)
{
	runHooks() = hooks;
}
#endif

QVector<RevisionEntry> entries(const QString& projectPath, QJsonObject* report)
{
	const QFileInfo project(projectPath);
	const QString dir = project.absolutePath();
	const QStringList args{QStringLiteral("-C"), dir, QStringLiteral("log"),
		QStringLiteral("--max-count=%1").arg(Bounds::MaxGitEntries),
		QStringLiteral("--format=%h%x1f%H%x1f%ct%x1f%<(") + QString::number(MaxSubjectColumns)
			+ QStringLiteral(",trunc)%s"), QStringLiteral("--"),
		project.absoluteFilePath()};

	QByteArray out;
	if (!runGit(dir, args, &out))
	{
		report->insert(QStringLiteral("in_repository"), false);
		report->insert(QStringLiteral("reason"), noHistoryReason(projectPath));
		return QVector<RevisionEntry>();
	}

	QVector<RevisionEntry> listed = parseGitLog(out);
	fillCommitSizes(projectPath, &listed, report);
	report->insert(QStringLiteral("in_repository"), !listed.isEmpty());
	report->insert(QStringLiteral("listed"), listed.size());
	report->insert(QStringLiteral("reason"), !listed.isEmpty()
			? QStringLiteral("the file's own history, as one bounded `git log` over its path "
				"reports it (newest %1 commits)").arg(Bounds::MaxGitEntries)
			: QStringLiteral("the file is in a repository but no commit names it yet"));
	return listed;
}

namespace
{

//! False, with \a error, when \a size is over the revision cap.
bool withinRevisionCap(const QString& spec, qint64 size, QString* error)
{
	if (size <= Bounds::MaxRevisionBytes) { return true; }
	*error = QStringLiteral("the revision in %1 is %2 bytes, over the %3-byte revision cap")
		.arg(spec).arg(size).arg(Bounds::MaxRevisionBytes);
	return false;
}

} // namespace

bool bytesOfCommit(const QString& projectPath, const QString& commit, QByteArray* bytes,
	QString* error)
{
	const QFileInfo project(projectPath);
	const QString dir = project.absolutePath();
	const QString spec = commit + QStringLiteral(":./") + project.fileName();
	// The blob's size first: runGit() reads a child's whole output into memory, so the cap has
	// to be applied before `cat-file blob`, not to what it buffered.
	QByteArray sizeText;
	const QStringList sizeArgs{QStringLiteral("-C"), dir, QStringLiteral("cat-file"), QStringLiteral("-s"), spec};
	const qint64 declared = runGit(dir, sizeArgs, &sizeText) ? sizeText.trimmed().toLongLong() : 0;
	if (!withinRevisionCap(spec, declared, error)) { return false; }
	const QStringList args{QStringLiteral("-C"), dir, QStringLiteral("cat-file"),
		QStringLiteral("blob"), spec};
	if (!runGit(dir, args, bytes, QByteArray(), Bounds::MaxRevisionBytes + 1))
	{
		*error = QStringLiteral("git could not read %1 (the commit, or the project's path in "
			"it, is not in this repository)").arg(spec);
		return false;
	}
	return withinRevisionCap(spec, bytes->size(), error);
}

} // namespace timelineGit
} // namespace control
} // namespace lmms
