/*
 * CrashReporterModulesTest.cpp - the crash report's frames, attributed to modules
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product); it is derived
 * from LMMS - https://lmms.io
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

// Q050-224.3, stage 3 of 4. WHAT IS PROVEN:
//   1. A REAL fault in a forked child leaves a report whose "module[...]" rows
//      come from a table recorded outside the signal, and resolving that report
//      names the module of the faulting frame (frame 0) with an offset that is
//      the address minus the recorded load bias. A second child faults inside a
//      shared library (libc), so a frame is attributed to a library and not
//      only to the test binary.
//   2. An address no recorded module covers is written "unresolved", never
//      dropped and never guessed: both range edges, and the return-address
//      rule (frames after the first are looked up at address - 1).
//   3. Reports without frame data, without a "modules=" row count (written
//      before this step), already resolved, oversized or cut mid-row come back
//      byte-identical, and a resolved report resolves to itself.
//   4. resolvePendingReport() rewrites the report FILE once, leaves the offered
//      sentinel alone and touches nothing when there is nothing to resolve.
//
// The handler half's async-signal-safety (no allocator, no loader) is proven by
// CrashReporterFramesTest::fatal_handler_enters_neither_allocator_nor_loader,
// which runs the same handler that now also writes the rows.
//
// The signal half is POSIX-only; Windows installs no reporter and this file
// asserts that no-op contract there instead.

#include "CrashReporter.h"
#include "CrashReporterModules.h"

#include <QtTest>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>

#include <string>

#ifndef Q_OS_WIN
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{

using namespace lmms::crashreporter;

#ifndef Q_OS_WIN

QByteArray slurp(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return f.readAll();
}

bool spill(const QString& path, const QByteArray& bytes)
{
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return f.write(bytes) == bytes.size();
}

QString reportPathIn(const QTemporaryDir& dir)
{
	return dir.filePath(QStringLiteral("%1/%2")
		.arg(QString::fromUtf8(kReportDirName), QString::fromUtf8(kReportFileName)));
}

// A synthetic report in the shape the handler writes: two modules, three frames.
// 0x400000-0x401000 is "app" (bias 0x400000), 0x7f0000-0x7f2000 is "libfoo.so".
QByteArray syntheticReport(const QByteArray& frames, const QByteArray& modules)
{
	return QByteArray("Zene Studio crash report v1\nsignal=SIGSEGV(11)\nfault_addr=0x1\npc=0x400123\n"
		"thread=7\npid=7\ntime_unix=1\nversion=x\nplatform=Linux x86_64\ncompiler=x\nproject=(none)\n")
		+ frames + modules;
}

const QByteArray kTwoModules(
	"modules=2\n"
	"module[0]=0x400000 0x401000 0x400000 /opt/zene/bin/zene\n"
	"module[1]=0x7f0000 0x7f2000 0x7f0000 /usr/lib/libfoo.so.1\n");

std::string resolved(const QByteArray& report)
{
	return resolveReportText(std::string(report.constData(), static_cast<std::size_t>(report.size())));
}

bool contains(const std::string& text, const char* needle)
{
	return text.find(needle) != std::string::npos;
}

bool waitBounded(pid_t pid, int timeoutMs, int& status)
{
	for (int waited = 0; waited < timeoutMs; waited += 20)
	{
		const pid_t r = ::waitpid(pid, &status, WNOHANG);
		if (r == pid) { return true; }
		if (r < 0) { return false; }
		usleep(20000);
	}
	return false;
}

// A fault in this binary's own code.
__attribute__((noinline)) void faultInTestBinary()
{
	*reinterpret_cast<volatile int*>(static_cast<uintptr_t>(1)) = 1;
}

// A fault inside a shared library: strlen() of an unmapped pointer, reached
// through a volatile pointer so the compiler cannot fold it into the caller.
std::size_t (*volatile s_strlen)(const char*) = &std::strlen;

__attribute__((noinline)) void faultInLibc()
{
	s_strlen(reinterpret_cast<const char*>(static_cast<uintptr_t>(1)));
}

// Fork a child that installs the reporter and calls `fault`. `status` is the
// child's wait status, or -1 when it hung.
void crashInChild(const std::string& workDir, void (*fault)(), int& status)
{
	::fflush(nullptr);
	const pid_t pid = ::fork();
	if (pid == 0)
	{
		install(workDir);
		fault();
		::_exit(76);
	}
	status = 0;
	if (pid < 0 || !waitBounded(pid, 15000, status)) { status = -1; }
}

// "frame[0]=0x<addr> <name>+0x<offset>" -> its pieces; false if it is not that shape.
bool parseResolvedFrame(const std::string& text, int index, unsigned long long& address,
	std::string& name, unsigned long long& offset)
{
	const QString prefix = QStringLiteral("frame[%1]=0x").arg(index);
	const QStringList lines = QString::fromStdString(text).split(QLatin1Char('\n'));
	for (const QString& line : lines)
	{
		if (!line.startsWith(prefix)) { continue; }
		const QStringList parts = line.mid(prefix.size() - 2).split(QLatin1Char(' '));
		if (parts.size() != 2) { return false; }
		bool ok = false;
		address = parts[0].mid(2).toULongLong(&ok, 16);
		if (!ok) { return false; }
		const int plus = parts[1].lastIndexOf(QStringLiteral("+0x"));
		if (plus < 0) { return false; }
		name = parts[1].left(plus).toStdString();
		offset = parts[1].mid(plus + 3).toULongLong(&ok, 16);
		return ok;
	}
	return false;
}

// The bias of the module row whose path ends in `file`, or false.
bool biasOfRow(const QByteArray& report, const QString& file, unsigned long long& bias,
	unsigned long long& start, unsigned long long& end)
{
	const QStringList lines = QString::fromUtf8(report).split(QLatin1Char('\n'));
	for (const QString& line : lines)
	{
		if (!line.startsWith(QStringLiteral("module["))) { continue; }
		const QStringList parts = line.mid(line.indexOf(QStringLiteral("]=")) + 2).split(QLatin1Char(' '));
		if (parts.size() < 4 || !parts[3].endsWith(file)) { continue; }
		bool a = false;
		bool b = false;
		bool c = false;
		start = parts[0].mid(2).toULongLong(&a, 16);
		end = parts[1].mid(2).toULongLong(&b, 16);
		bias = parts[2].mid(2).toULongLong(&c, 16);
		return a && b && c;
	}
	return false;
}

#endif // !Q_OS_WIN

} // namespace


class CrashReporterModulesTest : public QObject
{
	Q_OBJECT

private slots:

#ifdef Q_OS_WIN
	void windows_build_records_no_modules()
	{
		QCOMPARE(recordLoadedModules(), 0);
		char buf[64] = {};
		unsigned long long frames[1] = {0x1234};
		QCOMPARE(appendModules(buf, sizeof(buf), 5UL, frames, 1), 5UL);
		QVERIFY(!resolvePendingReport());
	}
#else

	// -----------------------------------------------------------------------
	// 1. A real fault: rows in the report, names after resolution, frame 0
	//    (the faulting frame) included. (Acceptance criterion 1.)
	// -----------------------------------------------------------------------
	void real_fault_names_the_module_of_the_faulting_frame()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));

		int status = 0;
		crashInChild(workDir, &faultInTestBinary, status);
		QVERIFY2(status != -1, "the crashing child hung: a crash must not deadlock");
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "the child must still die by SIGSEGV");

		const QByteArray report = slurp(reportPathIn(dir));
		QVERIFY2(!report.isEmpty(), "no report was written for a real SIGSEGV");
		QVERIFY2(static_cast<unsigned long>(report.size()) <= kMaxReportBytes,
			"frames plus module rows exceeded kMaxReportBytes");
		// The handler wrote the evidence, with no name resolved by anything but the table.
		QVERIFY2(report.contains("\nmodules="), "the report carries no module row count");
		QVERIFY2(report.contains("\nmodule[0]=0x"), "the report carries no module row");
		QVERIFY2(!report.contains("resolution="), "the handler must not claim a resolution");

		// Post-processing, off the signal.
		const std::string text = resolved(report);
		QVERIFY2(contains(text, "\nresolution=v1\n"), "the report was not marked as resolved");
		const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
		unsigned long long address = 0;
		unsigned long long offset = 0;
		std::string name;
		QVERIFY2(parseResolvedFrame(text, 0, address, name, offset),
			"the faulting frame (frame[0]) was not attributed to a module");
		QCOMPARE(QString::fromStdString(name), self);

		// The offset is the address minus the bias the handler recorded, and the
		// address lies in the recorded range.
		unsigned long long bias = 0;
		unsigned long long start = 0;
		unsigned long long end = 0;
		QVERIFY2(biasOfRow(report, self, bias, start, end), "no row names the test binary");
		QCOMPARE(address - bias, offset);
		QVERIFY(address >= start && address < end);

		// Every frame line is either attributed or explicitly unresolved.
		const QStringList lines = QString::fromStdString(text).split(QLatin1Char('\n'));
		int attributed = 0;
		int unresolvedLines = 0;
		for (const QString& line : lines)
		{
			if (!line.startsWith(QStringLiteral("frame["))) { continue; }
			if (line.endsWith(QStringLiteral(" unresolved"))) { ++unresolvedLines; }
			else if (line.contains(QStringLiteral("+0x"))) { ++attributed; }
			else { QFAIL(qPrintable(QStringLiteral("frame line neither attributed nor unresolved: ") + line)); }
		}
		QVERIFY(attributed >= 1);
		QVERIFY(contains(text, ("\nframes_resolved=" + std::to_string(attributed) + "\nframes_unresolved="
			+ std::to_string(unresolvedLines) + "\n").c_str()));
	}

	// -----------------------------------------------------------------------
	// 1b. A frame inside a SHARED LIBRARY is attributed to that library.
	// -----------------------------------------------------------------------
	void fault_inside_a_shared_library_names_the_library()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));

		int status = 0;
		crashInChild(workDir, &faultInLibc, status);
		QVERIFY2(status != -1, "the crashing child hung: a crash must not deadlock");
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "the child must still die by SIGSEGV");

		const QByteArray report = slurp(reportPathIn(dir));
		QVERIFY2(!report.isEmpty(), "no report was written for a real SIGSEGV");
		const std::string text = resolved(report);
		unsigned long long address = 0;
		unsigned long long offset = 0;
		std::string name;
		QVERIFY2(parseResolvedFrame(text, 0, address, name, offset),
			"the faulting frame inside the library was not attributed");
		// strlen lives in a system library on every POSIX platform (libc.so.6 on Linux,
		// libsystem_platform.dylib on macOS): the faulting frame must be attributed to
		// THAT library, not to this binary, and to the file its own module row names.
		const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
		QVERIFY2(!name.empty() && QString::fromStdString(name) != self,
			qPrintable(QStringLiteral("frame[0] should name a system library, got ") + QString::fromStdString(name)));
		unsigned long long bias = 0;
		unsigned long long start = 0;
		unsigned long long end = 0;
		QVERIFY2(biasOfRow(report, QString::fromStdString(name), bias, start, end),
			"no module row names the library frame[0] was attributed to");
		QVERIFY(address >= start && address < end);
		QCOMPARE(address - bias, offset);
#if defined(__linux__)
		QVERIFY2(QString::fromStdString(name).contains(QStringLiteral("libc")),
			qPrintable(QStringLiteral("frame[0] should name libc, got ") + QString::fromStdString(name)));
#endif
		QVERIFY2(static_cast<unsigned long>(report.size()) <= kMaxReportBytes, "report exceeded its cap");
	}

	// -----------------------------------------------------------------------
	// 2. Unresolvable addresses are explicit. (Acceptance criterion 2, part 1.)
	// -----------------------------------------------------------------------
	void unresolvable_addresses_are_written_unresolved()
	{
		const QByteArray frames(
			"frames=5\n"
			"frame[0]=0x400123\n"   // inside "app"
			"frame[1]=0x7f0010\n"   // inside libfoo
			"frame[2]=0x500000\n"   // covered by nothing
			"frame[3]=0x401000\n"   // return address at the END of app: probes 0x400fff, so app
			"frame[4]=0x7f0000\n");  // return address at the START of libfoo: probes 0x7effff, nothing
		const std::string text = resolved(syntheticReport(frames, kTwoModules));
		QVERIFY2(contains(text, "frame[0]=0x400123 zene+0x123\n"), text.c_str());
		QVERIFY2(contains(text, "frame[1]=0x7f0010 libfoo.so.1+0x10\n"), text.c_str());
		QVERIFY2(contains(text, "frame[2]=0x500000 unresolved\n"), text.c_str());
		QVERIFY2(contains(text, "frame[3]=0x401000 zene+0x1000\n"), text.c_str());
		QVERIFY2(contains(text, "frame[4]=0x7f0000 unresolved\n"), text.c_str());
		QVERIFY2(contains(text, "\nresolution=v1\nframes_resolved=3\nframes_unresolved=2\n"), text.c_str());
		// The raw evidence stays: every address and every module row is still there.
		QVERIFY(contains(text, "module[1]=0x7f0000 0x7f2000 0x7f0000 /usr/lib/libfoo.so.1\n"));
	}

	void faulting_frame_at_a_range_edge_is_exact()
	{
		// Frame 0 is the faulting instruction itself: no "- 1" rule, so a PC at the
		// first byte of a module is in it and one at its end is not.
		const std::string text = resolved(syntheticReport(
			"frames=2\nframe[0]=0x400000\nframe[1]=0x401000\n", kTwoModules));
		QVERIFY2(contains(text, "frame[0]=0x400000 zene+0x0\n"), text.c_str());
		QVERIFY2(contains(text, "frame[1]=0x401000 zene+0x1000\n"), text.c_str());
		const std::string edge = resolved(syntheticReport(
			"frames=1\nframe[0]=0x401000\n", kTwoModules));
		QVERIFY2(contains(edge, "frame[0]=0x401000 unresolved\n"), edge.c_str());
	}

	void a_report_with_no_module_rows_marks_every_frame_unresolved()
	{
		const std::string text = resolved(syntheticReport("frames=2\nframe[0]=0x10\nframe[1]=0x20\n", "modules=0\n"));
		QVERIFY2(contains(text, "frame[0]=0x10 unresolved\nframe[1]=0x20 unresolved\n"), text.c_str());
		QVERIFY2(contains(text, "frames_resolved=0\nframes_unresolved=2\n"), text.c_str());
	}

	void a_hostile_module_name_cannot_reshape_the_report()
	{
		// A report is a file anyone can edit: control bytes in a path are shown as '?',
		// and a long name is cut, so one row cannot forge further lines.
		QByteArray modules("modules=1\nmodule[0]=0x400000 0x401000 0x400000 /x/a\x01\x1b[2Jb");
		modules += QByteArray(200, 'z');
		modules += "\n";
		const std::string text = resolved(syntheticReport("frames=1\nframe[0]=0x400123\n", modules));
		QVERIFY2(contains(text, "frame[0]=0x400123 a?\?[2Jb"), text.c_str());
		// The annotation is what the reporter adds; the raw row it came from is the
		// file's own content and stays as it was.
		const std::size_t frameAt = text.find("frame[0]=");
		const std::size_t frameEnd = text.find('\n', frameAt);
		QVERIFY2(text.substr(frameAt, frameEnd - frameAt).find('\x1b') == std::string::npos,
			"an escape byte reached the annotation");
		QVERIFY2(!contains(text, "zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"
			"+0x123"), "a name longer than the cap was echoed in full");
	}

	// -----------------------------------------------------------------------
	// 3. Existing reports remain readable. (Acceptance criterion 2, part 2.)
	// -----------------------------------------------------------------------
	void reports_without_frame_data_come_back_identical()
	{
		// The shape of a report before Q050-224.2: no frame block at all.
		const QByteArray v1(
			"Zene Studio crash report v1\nsignal=SIGSEGV(11)\nfault_addr=0x1\npc=0x400123\nthread=7\n"
			"pid=7\ntime_unix=1\nversion=x\nplatform=Linux x86_64\ncompiler=x\nproject=(none)\n");
		QCOMPARE(QByteArray::fromStdString(resolved(v1)), v1);
		QCOMPARE(QByteArray::fromStdString(resolveReportText(std::string())), QByteArray());
		// Rows but no frames: nothing to attribute.
		const QByteArray rowsOnly = v1 + "modules=1\nmodule[0]=0x400000 0x401000 0x400000 /x/zene\n";
		QCOMPARE(QByteArray::fromStdString(resolved(rowsOnly)), rowsOnly);
	}

	void reports_from_before_this_step_come_back_identical()
	{
		// Q050-224.2's report: frames, but no "modules=" count - nothing to resolve against.
		const QByteArray stage2 = syntheticReport("frames=2\nframe[0]=0x400123\nframe[1]=0x400200\n", QByteArray());
		QCOMPARE(QByteArray::fromStdString(resolved(stage2)), stage2);
	}

	void resolving_twice_changes_nothing_more()
	{
		const QByteArray raw = syntheticReport("frames=2\nframe[0]=0x400123\nframe[1]=0x500000\n", kTwoModules);
		const std::string once = resolved(raw);
		QVERIFY(once != std::string(raw.constData(), static_cast<std::size_t>(raw.size())));
		QCOMPARE(QByteArray::fromStdString(resolveReportText(once)), QByteArray::fromStdString(once));
	}

	void oversized_input_is_not_treated_as_a_report()
	{
		const QByteArray big = syntheticReport("frames=1\nframe[0]=0x400123\n", kTwoModules)
			+ QByteArray(static_cast<int>(kMaxResolvableReportBytes), 'x');
		QCOMPARE(QByteArray::fromStdString(resolved(big)), big);
	}

	void a_row_cut_by_the_byte_cap_is_not_believed()
	{
		// The cap can cut the last row mid-path. The cut row has no newline, so it is
		// neither parsed nor allowed to claim a frame.
		const QByteArray cut = syntheticReport("frames=1\nframe[0]=0x7f0100\n",
			"modules=2\nmodule[0]=0x400000 0x401000 0x400000 /opt/zene/bin/zene\n"
			"module[1]=0x7f0000 0x7f2000 0x7f0000 /usr/li");
		const std::string text = resolved(cut);
		QVERIFY2(contains(text, "frame[0]=0x7f0100 unresolved\n"), text.c_str());
	}

	// -----------------------------------------------------------------------
	// 4. The file path: rewritten once, sentinel untouched, old reports as-is.
	// -----------------------------------------------------------------------
	void resolve_pending_report_rewrites_the_file_once()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(setReportDirectory(dir.path().toStdString()));
		QVERIFY(QDir(dir.path()).mkpath(QString::fromUtf8(kReportDirName)));
		const QString path = reportPathIn(dir);
		const QString offered = dir.filePath(QStringLiteral("%1/%2")
			.arg(QString::fromUtf8(kReportDirName), QString::fromUtf8(kOfferedMarkerName)));

		const QByteArray raw = syntheticReport("frames=2\nframe[0]=0x400123\nframe[1]=0x500000\n", kTwoModules);
		QVERIFY(spill(path, raw));
		QVERIFY(spill(offered, "offered\n"));

		QVERIFY2(resolvePendingReport(), "a report with frames and rows must be rewritten");
		const QByteArray after = slurp(path);
		QVERIFY(after.contains("frame[0]=0x400123 zene+0x123\n"));
		QVERIFY(after.contains("frame[1]=0x500000 unresolved\n"));
		QCOMPARE(slurp(offered), QByteArray("offered\n"));
		QVERIFY2(!QFileInfo::exists(path + QStringLiteral(".tmp")), "the temporary file was left behind");

		QVERIFY2(!resolvePendingReport(), "an already-resolved report must not be rewritten");
		QCOMPARE(slurp(path), after);
	}

	void resolve_pending_report_leaves_an_old_report_and_a_missing_one_alone()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(setReportDirectory(dir.path().toStdString()));
		QVERIFY2(!resolvePendingReport(), "no report: nothing to do, and not an error");
		QVERIFY(QDir(dir.path()).mkpath(QString::fromUtf8(kReportDirName)));
		const QByteArray old("Zene Studio crash report v1\nsignal=SIGABRT(6)\npc=0x1\nproject=(none)\n");
		QVERIFY(spill(reportPathIn(dir), old));
		QVERIFY(!resolvePendingReport());
		QCOMPARE(slurp(reportPathIn(dir)), old);
	}

	void recording_modules_is_repeatable_and_finds_the_binary()
	{
		const int first = recordLoadedModules();
		const int second = recordLoadedModules();
		QVERIFY2(first > 0, "no loaded module was recorded");
		QCOMPARE(second, first);
		QVERIFY(first <= kMaxLoadedModules);
	}
#endif
};

QTEST_GUILESS_MAIN(CrashReporterModulesTest)
#include "CrashReporterModulesTest.moc"
