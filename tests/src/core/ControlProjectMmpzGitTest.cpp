/*
 * ControlProjectMmpzGitTest.cpp - the conflict count the mmpz-git commands report
 *
 * project.conflicts and project.merge both answer "how many conflicts does this
 * file carry", and both read it out of the driver's own report header
 * ("mmpz-git: N conflict(s) ..."). Exit 0 is the driver's "none marked" answer;
 * exit 1 is the driver saying the file DOES carry conflicts. This test pins the
 * three answers those exits can produce - 0 for a clean read, N when the report
 * names N, and -1 (unknown) when a conflicted exit's report names no number at
 * all - because 0 is the one value the surface documents as "not conflicted":
 * a caller told 0 for a conflicted file has been told the file is clean
 * (cluster new-p21-52).
 *
 * A fake driver, named by MMPZ_GIT_TOOL (findMmpzGitTool honours it ahead of the
 * discovered tool), makes each answer depend only on the text it writes and the
 * exit code it uses - no timing, no real merge, no machine-specific report.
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

#include <QtTest>

#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! Invoke a command through the registry, exactly as the socket does.
ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! @a text as a single-quoted Python literal, so a fake driver writes exactly
//! the bytes a test asked for.
QString pythonQuoted(const QString& text)
{
	QString out = text;
	out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
	out.replace(QLatin1Char('\''), QStringLiteral("\\'"));
	out.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
	return QStringLiteral("'%1'").arg(out);
}

/*! A fake mmpz-git inside @a dir: it ignores its arguments, writes @a outText on
 *  stdout and @a errText on stderr, then exits with @a code.
 */
QString writeFakeTool(const QTemporaryDir& dir, const QString& name, const QString& outText,
	const QString& errText, int code)
{
	const QString path = dir.filePath(name);
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return QString(); }
	const QString script = QStringLiteral("import sys\n"
		"sys.stdout.write(%1)\n"
		"sys.stderr.write(%2)\n"
		"sys.exit(%3)\n").arg(pythonQuoted(outText), pythonQuoted(errText)).arg(code);
	if (file.write(script.toUtf8()) <= 0) { return QString(); }
	return path;
}

//! An existing merge input: prepareRun() refuses a file that is not there, and
//! the fake driver never reads what it is given.
bool writeEmptyFile(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(" ", 1) == 1;
}

//! MMPZ_GIT_TOOL pointed at @a tool while this object lives, restored after.
class ToolOverride
{
public:
	explicit ToolOverride(const QString& tool)
		: m_had(qEnvironmentVariableIsSet("MMPZ_GIT_TOOL")), m_saved(qgetenv("MMPZ_GIT_TOOL"))
	{
		qputenv("MMPZ_GIT_TOOL", tool.toUtf8());
	}
	~ToolOverride()
	{
		if (m_had) { qputenv("MMPZ_GIT_TOOL", m_saved); }
		else { qunsetenv("MMPZ_GIT_TOOL"); }
	}
	ToolOverride(const ToolOverride&) = delete;
	ToolOverride& operator=(const ToolOverride&) = delete;

private:
	bool m_had;
	QByteArray m_saved;
};

//! True when @a result carries all four numbers project.diff declares. A
//! missing key reads back as 0 through toInt(), so presence must be checked
//! itself - that is the defect these slots pin.
bool hasDiffSummary(const QJsonObject& result)
{
	return result.contains(QStringLiteral("added")) && result.contains(QStringLiteral("removed"))
		&& result.contains(QStringLiteral("changed")) && result.contains(QStringLiteral("moved"));
}

//! A project file saved through the command a client would use; empty on failure.
QString saveProject(const QTemporaryDir& dir, const QString& name)
{
	const QString path = dir.filePath(name);
	return run(QStringLiteral("project.save"), {{QStringLiteral("path"), path}}).ok ? path : QString();
}

} // namespace

class ControlProjectMmpzGitTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
		QVERIFY2(m_dir.isValid(), "no temporary directory for the mmpz-git fixtures");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! The count a conflicted file's report names is the count the reply states:
	 *  exit 1 with "mmpz-git: 2 conflict(s) to resolve in <file>" answers 2, and
	 *  exit 0 - the driver's "no conflicts marked in <file>", which names no
	 *  number because there is none to name - answers 0.
	 */
	void projectConflictsReportsTheCountItsReportNames()
	{
		const QString project = saveProject(m_dir, QStringLiteral("counted.mmp"));
		QVERIFY(!project.isEmpty());
		const QString marked = writeFakeTool(m_dir, QStringLiteral("fake-counted.py"),
			QStringLiteral("mmpz-git: 2 conflict(s) to resolve in counted.mmp\n\n"
				"  1. keep ours: the tempo 140 -> 128\n"), QString(), 1);
		QVERIFY(!marked.isEmpty());
		{
			const ToolOverride over(marked);
			const ControlResult reply = run(QStringLiteral("project.conflicts"),
				{{QStringLiteral("file"), project}});
			QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.conflicts: ") + reply.errorMessage));
			QCOMPARE(reply.result.value(QStringLiteral("conflict_count")).toInt(), 2);
		}
		const QString clean = writeFakeTool(m_dir, QStringLiteral("fake-clean.py"),
			QStringLiteral("mmpz-git: no conflicts marked in counted.mmp\n"), QString(), 0);
		QVERIFY(!clean.isEmpty());
		{
			const ToolOverride over(clean);
			const ControlResult reply = run(QStringLiteral("project.conflicts"),
				{{QStringLiteral("file"), project}});
			QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.conflicts: ") + reply.errorMessage));
			QCOMPARE(reply.result.value(QStringLiteral("conflict_count")).toInt(), 0);
		}
	}

	/*! Finding new-p21-52: exit 1 from the driver IS the answer "this file
	 *  carries conflicts", and the reply's conflict_count is the number its
	 *  report names. For a report that names none - a driver whose header moved,
	 *  a report cut short - the count is unknown (-1 out of
	 *  conflictCountFromReport) and the handler clamped it to 0, the one value
	 *  the command's own description defines as "the file is not conflicted": a
	 *  caller was told a conflicted file was clean. The unknown count now stays
	 *  -1, and the report it read is still in the reply.
	 */
	void projectConflictsDoesNotReportAnUnnamedCountAsClean()
	{
		const QString project = saveProject(m_dir, QStringLiteral("uncounted.mmp"));
		QVERIFY(!project.isEmpty());
		const QString tool = writeFakeTool(m_dir, QStringLiteral("fake-uncounted.py"),
			QStringLiteral("  1. keep ours: the note at bar 3 (the header is missing)\n"),
			QString(), 1);
		QVERIFY(!tool.isEmpty());
		const ToolOverride over(tool);
		const ControlResult reply = run(QStringLiteral("project.conflicts"),
			{{QStringLiteral("file"), project}});
		QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.conflicts: ") + reply.errorMessage));
		QVERIFY2(reply.result.value(QStringLiteral("report")).toString().contains(
				QStringLiteral("the header is missing")),
			"the reply dropped the report it read");
		QCOMPARE(reply.result.value(QStringLiteral("conflict_count")).toInt(), -1);
	}

	/*! The same rule on the merge sibling, whose report is the driver's stderr:
	 *  'conflicts' is 0 for a clean merge and the number the report names
	 *  otherwise (mmpz_git.py's render_report writes the header to stderr and
	 *  exits 1 when it marked conflicts), so a report that names none must not be
	 *  answered with 0 either.
	 */
	void projectMergeDoesNotReportAnUnnamedConflictCountAsClean()
	{
		const QString base = m_dir.filePath(QStringLiteral("merge-base.mmp"));
		const QString ours = m_dir.filePath(QStringLiteral("merge-ours.mmp"));
		const QString theirs = m_dir.filePath(QStringLiteral("merge-theirs.mmp"));
		QVERIFY(writeEmptyFile(base) && writeEmptyFile(ours) && writeEmptyFile(theirs));
		const QJsonObject args{{QStringLiteral("base"), base}, {QStringLiteral("ours"), ours},
			{QStringLiteral("theirs"), theirs}};

		const QString marked = writeFakeTool(m_dir, QStringLiteral("fake-merge-counted.py"), QString(),
			QStringLiteral("mmpz-git: 3 conflict(s); resolve in merge-ours.mmp\n"), 1);
		QVERIFY(!marked.isEmpty());
		{
			const ToolOverride over(marked);
			const ControlResult reply = run(QStringLiteral("project.merge"), args);
			QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.merge: ") + reply.errorMessage));
			QCOMPARE(reply.result.value(QStringLiteral("conflicts")).toInt(), 3);
		}
		const QString unnamed = writeFakeTool(m_dir, QStringLiteral("fake-merge-uncounted.py"),
			QString(), QStringLiteral("keep ours: the tempo (the header is missing)\n"), 1);
		QVERIFY(!unnamed.isEmpty());
		{
			const ToolOverride over(unnamed);
			const ControlResult reply = run(QStringLiteral("project.merge"), args);
			QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.merge: ") + reply.errorMessage));
			QCOMPARE(reply.result.value(QStringLiteral("conflicts")).toInt(), -1);
		}
	}

	/*! Normal path: the header is the summary. "# operations: 2 added, 1
	 *  removed, 3 changed, 4 moved" answers those four numbers, with the
	 *  operation lines beneath it.
	 */
	void projectDiffReportsTheSummaryItsHeaderNames()
	{
		const QString a = m_dir.filePath(QStringLiteral("diff-a.mmp"));
		const QString b = m_dir.filePath(QStringLiteral("diff-b.mmp"));
		QVERIFY(writeEmptyFile(a) && writeEmptyFile(b));
		const QString tool = writeFakeTool(m_dir, QStringLiteral("fake-diff-header.py"),
			QStringLiteral("# mmpz-git diff: diff-a.mmp -> diff-b.mmp\n"
				"# operations: 2 added, 1 removed, 3 changed, 4 moved\n"
				"  + /lmms/note (added)\n"), QString(), 0);
		QVERIFY(!tool.isEmpty());
		const ToolOverride over(tool);
		const ControlResult reply = run(QStringLiteral("project.diff"),
			{{QStringLiteral("a"), a}, {QStringLiteral("b"), b}});
		QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.diff: ") + reply.errorMessage));
		QVERIFY2(hasDiffSummary(reply.result), "the reply dropped part of its summary");
		QCOMPARE(reply.result.value(QStringLiteral("added")).toInt(), 2);
		QCOMPARE(reply.result.value(QStringLiteral("removed")).toInt(), 1);
		QCOMPARE(reply.result.value(QStringLiteral("changed")).toInt(), 3);
		QCOMPARE(reply.result.value(QStringLiteral("moved")).toInt(), 4);
		QCOMPARE(reply.result.value(QStringLiteral("operations")).toArray().size(), 1);
	}

	/*! Finding new-p8-49-port: the real driver writes no "# operations:"
	 *  header when nothing changed - it writes "# no semantic changes"
	 *  (tools/mmpz-git/mmpz_git.py:502-503) and exits 0. The handler omitted
	 *  all four counts for that success, so a reply could succeed without
	 *  the summary its resultSchema declares, and a missing key read back
	 *  as 0 anyway. The no-changes marker names the counts: all zero.
	 */
	void projectDiffReportsNoSemanticChangesAsZeroes()
	{
		const QString a = m_dir.filePath(QStringLiteral("same-a.mmp"));
		const QString b = m_dir.filePath(QStringLiteral("same-b.mmp"));
		QVERIFY(writeEmptyFile(a) && writeEmptyFile(b));
		const QString tool = writeFakeTool(m_dir, QStringLiteral("fake-diff-same.py"),
			QStringLiteral("# mmpz-git diff: same-a.mmp -> same-b.mmp\n"
				"# no semantic changes\n"), QString(), 0);
		QVERIFY(!tool.isEmpty());
		const ToolOverride over(tool);
		const ControlResult reply = run(QStringLiteral("project.diff"),
			{{QStringLiteral("a"), a}, {QStringLiteral("b"), b}});
		QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.diff: ") + reply.errorMessage));
		QVERIFY2(hasDiffSummary(reply.result), "the reply dropped part of its summary");
		QCOMPARE(reply.result.value(QStringLiteral("added")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("removed")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("changed")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("moved")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("operations")).toArray().size(), 0);
	}

	/*! A pure reordering is the other headerless success the real driver
	 *  produces: an empty operation list suppresses the header
	 *  (mmpz_git.py:495-501), leaving only "# position/order changes:" and
	 *  its ">" move lines. Nothing was added, removed or changed, and the
	 *  move lines name the moved count.
	 */
	void projectDiffReportsAMovesOnlySummary()
	{
		const QString a = m_dir.filePath(QStringLiteral("moved-a.mmp"));
		const QString b = m_dir.filePath(QStringLiteral("moved-b.mmp"));
		QVERIFY(writeEmptyFile(a) && writeEmptyFile(b));
		const QString tool = writeFakeTool(m_dir, QStringLiteral("fake-diff-moved.py"),
			QStringLiteral("# mmpz-git diff: moved-a.mmp -> moved-b.mmp\n"
				"# position/order changes:\n"
				"  > /lmms/note-one: pos 0 -> 192\n"
				"  > /lmms/note-two: pos 192 -> 0\n"), QString(), 0);
		QVERIFY(!tool.isEmpty());
		const ToolOverride over(tool);
		const ControlResult reply = run(QStringLiteral("project.diff"),
			{{QStringLiteral("a"), a}, {QStringLiteral("b"), b}});
		QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.diff: ") + reply.errorMessage));
		QVERIFY2(hasDiffSummary(reply.result), "the reply dropped part of its summary");
		QCOMPARE(reply.result.value(QStringLiteral("added")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("removed")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("changed")).toInt(), 0);
		QCOMPARE(reply.result.value(QStringLiteral("moved")).toInt(), 2);
		QCOMPARE(reply.result.value(QStringLiteral("operations")).toArray().size(), 2);
	}

	/*! Output that names no count and no headerless marker - a truncated
	 *  report, a driver whose format moved - must still carry the summary
	 *  keys, with the honest -1 the summary struct defaults to (the same
	 *  unknown sentinel project.conflicts/project.merge report), never
	 *  omitted and never invented. The operation lines stay in the reply.
	 */
	void projectDiffReportsAnUnknownSummaryWhenNoHeaderNamesOne()
	{
		const QString a = m_dir.filePath(QStringLiteral("unknown-a.mmp"));
		const QString b = m_dir.filePath(QStringLiteral("unknown-b.mmp"));
		QVERIFY(writeEmptyFile(a) && writeEmptyFile(b));
		const QString tool = writeFakeTool(m_dir, QStringLiteral("fake-diff-unknown.py"),
			QStringLiteral("# mmpz-git diff: unknown-a.mmp -> unknown-b.mmp\n"
				"  + /lmms/note (added)\n"), QString(), 0);
		QVERIFY(!tool.isEmpty());
		const ToolOverride over(tool);
		const ControlResult reply = run(QStringLiteral("project.diff"),
			{{QStringLiteral("a"), a}, {QStringLiteral("b"), b}});
		QVERIFY2(reply.ok, qPrintable(QStringLiteral("project.diff: ") + reply.errorMessage));
		QVERIFY2(hasDiffSummary(reply.result), "the reply dropped part of its summary");
		QCOMPARE(reply.result.value(QStringLiteral("added")).toInt(), -1);
		QCOMPARE(reply.result.value(QStringLiteral("removed")).toInt(), -1);
		QCOMPARE(reply.result.value(QStringLiteral("changed")).toInt(), -1);
		QCOMPARE(reply.result.value(QStringLiteral("moved")).toInt(), -1);
		QCOMPARE(reply.result.value(QStringLiteral("operations")).toArray().size(), 1);
	}

private:
	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN(ControlProjectMmpzGitTest)
#include "ControlProjectMmpzGitTest.moc"
