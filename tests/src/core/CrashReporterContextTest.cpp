/*
 * CrashReporterContextTest.cpp
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio (an LMMS-derived product).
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

// Q050-224.4, stage 4 of 4: the crash context an agent reads through
// crash.list_reports. CrashReporterTest owns the report/offer lifecycle (an
// inherited file at its 500-code-line ratchet), so the fields the report carries
// back out are proven here, in their own binary, the way the frame and module
// stages were. WHAT IS PROVEN:
//   1. The report the handler body writes reads back with every field it was
//      given: signal, fault address, pc, thread id, pid, time, build identity,
//      project, and the frames attributed to the module rows.
//   2. A REAL fault in a forked child reads back with its own faulting frame
//      attributed to this test binary, the fault address and a thread id.
//   3. The reader never believes more than the file says: text that is not a
//      report, a row cut by the byte cap, an unknown line, a number past 64
//      bits, and a hostile module name all come back bounded and inert.
//
// The signal half is POSIX-only; the text reader is the same everywhere, so the
// synthetic cases run on every platform.

#include "CrashReporter.h"
#include "CrashReporterContext.h"
#include "CrashReporterModules.h"

#include <QtTest>
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include <string>

#ifndef Q_OS_WIN
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{

using namespace lmms::crashreporter;

// 0x400000-0x401000 is "zene" (bias 0x400000), 0x7f0000-0x7f2000 is "libfoo.so.1".
const char* kHeader = "Zene Studio crash report v1\nsignal=SIGSEGV(11)\nfault_addr=0xdeadbeef\npc=0x400123\n"
	"thread=4242\npid=77\ntime_unix=1700000000\nversion=0.3.0-alpha\nplatform=Linux x86_64\n"
	"compiler=gcc 13\nproject=/home/someone/my track.mmp\n";
const char* kModules = "modules=2\nmodule[0]=0x400000 0x401000 0x400000 /opt/zene/bin/zene\n"
	"module[1]=0x7f0000 0x7f2000 0x7f0000 /usr/lib/libfoo.so.1\n";

std::string synthetic(const std::string& frames, const std::string& modules = kModules)
{
	return std::string(kHeader) + frames + modules;
}

#ifndef Q_OS_WIN

QByteArray slurp(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) { return QByteArray(); }
	return f.readAll();
}

QString reportPathIn(const QTemporaryDir& dir)
{
	return dir.filePath(QStringLiteral("%1/%2")
		.arg(QString::fromUtf8(kReportDirName), QString::fromUtf8(kReportFileName)));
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

__attribute__((noinline)) void faultInTestBinary()
{
	*reinterpret_cast<volatile int*>(static_cast<uintptr_t>(1)) = 1;
}

// A child that installs the reporter and faults. `status` is its wait status, or -1 on a hang.
void crashInChild(const std::string& workDir, int& status)
{
	::fflush(nullptr);
	const pid_t pid = ::fork();
	if (pid == 0)
	{
		install(workDir);
		faultInTestBinary();
		::_exit(76);
	}
	status = 0;
	if (pid < 0 || !waitBounded(pid, 15000, status)) { status = -1; }
}

#endif // !Q_OS_WIN

} // namespace


class CrashReporterContextTest : public QObject
{
	Q_OBJECT

private slots:

	// -----------------------------------------------------------------------
	// 1. Every field of the report reads back, frames attributed to modules.
	// -----------------------------------------------------------------------
	void every_header_field_reads_back()
	{
		const ReportContext context = parseReportContext(synthetic("frames=0\n"));
		QVERIFY(context.parsed);
		QCOMPARE(context.signal, 11);
		QCOMPARE(QString::fromStdString(context.signalName), QStringLiteral("SIGSEGV"));
		QCOMPARE(context.faultAddress, 0xdeadbeefULL);
		QCOMPARE(context.programCounter, 0x400123ULL);
		QCOMPARE(context.threadId, 4242ULL);
		QCOMPARE(context.processId, 77ULL);
		QCOMPARE(context.unixTime, 1700000000ULL);
		QCOMPARE(QString::fromStdString(context.version), QStringLiteral("0.3.0-alpha"));
		QCOMPARE(QString::fromStdString(context.platform), QStringLiteral("Linux x86_64"));
		QCOMPARE(QString::fromStdString(context.compiler), QStringLiteral("gcc 13"));
		QCOMPARE(QString::fromStdString(context.project), QStringLiteral("/home/someone/my track.mmp"));
		QVERIFY(!context.resolved);
	}

	void frames_are_attributed_from_the_module_rows()
	{
		const ReportContext context = parseReportContext(synthetic(
			"frames=3\nframe[0]=0x400123\nframe[1]=0x7f0801\nframe[2]=0x900000\n"));
		QCOMPARE(int(context.frames.size()), 3);
		QCOMPARE(int(context.modules.size()), 2);
		QVERIFY(context.frames[0].attributed);
		QCOMPARE(QString::fromStdString(context.frames[0].module), QStringLiteral("zene"));
		QCOMPARE(context.frames[0].offset, 0x123ULL);
		QVERIFY(context.frames[1].attributed);
		QCOMPARE(QString::fromStdString(context.frames[1].module), QStringLiteral("libfoo.so.1"));
		QCOMPARE(QString::fromStdString(context.frames[1].modulePath), QStringLiteral("/usr/lib/libfoo.so.1"));
		QCOMPARE(context.frames[1].offset, 0x801ULL);
		QVERIFY2(!context.frames[2].attributed, "an address no row covers must stay unattributed");
		QCOMPARE(context.modules[1].start, 0x7f0000ULL);
		QCOMPARE(context.modules[1].end, 0x7f2000ULL);
	}

	// A return address points one past the call: frame 1 at the first byte of the
	// next module belongs to the module BEFORE it, and frame 0 is exact.
	void return_address_rule_matches_the_resolver()
	{
		const std::string modules = "modules=2\nmodule[0]=0x1000 0x2000 0x1000 /a/first\n"
			"module[1]=0x2000 0x3000 0x2000 /a/second\n";
		const ReportContext context = parseReportContext(synthetic(
			"frames=2\nframe[0]=0x2000\nframe[1]=0x2000\n", modules));
		QCOMPARE(int(context.frames.size()), 2);
		QCOMPARE(QString::fromStdString(context.frames[0].module), QStringLiteral("second"));
		QCOMPARE(QString::fromStdString(context.frames[1].module), QStringLiteral("first"));
	}

	void a_resolved_report_is_marked_and_reads_the_same()
	{
		const std::string plain = synthetic("frames=1\nframe[0]=0x400123\n");
		const std::string annotated = synthetic("frames=1\nframe[0]=0x400123 zene+0x123\n")
			+ "resolution=v1\nframes_resolved=1\nframes_unresolved=0\n";
		const ReportContext before = parseReportContext(plain);
		const ReportContext after = parseReportContext(annotated);
		QVERIFY(!before.resolved);
		QVERIFY(after.resolved);
		QCOMPARE(int(before.frames.size()), 1);
		QCOMPARE(int(after.frames.size()), 1);
		QCOMPARE(after.frames[0].address, before.frames[0].address);
		QCOMPARE(after.frames[0].module, before.frames[0].module);
		QCOMPARE(after.frames[0].offset, before.frames[0].offset);
	}

	// -----------------------------------------------------------------------
	// 3. The reader is bounded and inert on input it did not write.
	// -----------------------------------------------------------------------
	void text_that_is_not_a_report_is_not_parsed()
	{
		QVERIFY(!parseReportContext("").parsed);
		QVERIFY(!parseReportContext("signal=SIGSEGV(11)\nthread=5\n").parsed);
		QVERIFY(!parseReportContext("Zene Studio crash report v1").parsed);
		const ReportContext other = parseReportContext("not a report\nthread=5\nframe[0]=0x1\n");
		QVERIFY(!other.parsed);
		QCOMPARE(other.threadId, 0ULL);
		QVERIFY(other.frames.empty());
	}

	void a_row_cut_by_the_byte_cap_is_not_believed()
	{
		const std::string text = synthetic("frames=2\nframe[0]=0x400123\nframe[1]=0x7f08");
		const ReportContext context = parseReportContext(text.substr(0, text.find("modules=")));
		QCOMPARE(int(context.frames.size()), 1);
		const ReportContext cutModules = parseReportContext(std::string(kHeader)
			+ "module[0]=0x400000 0x401000 0x400000 /opt/zene/bin/ze");
		QVERIFY(cutModules.modules.empty());
	}

	void malformed_numbers_and_unknown_lines_change_nothing()
	{
		const ReportContext context = parseReportContext(std::string(kHeader)
			+ "thread=99999999999999999999999\nfault_addr=0x1ffffffffffffffff\nbogus=1\nno equals sign\n"
			+ "frame[0]=0xzz\nframe[x]=0x1\nmodule[0]=0x2 0x1 0x0 /backwards\n");
		QCOMPARE(context.threadId, 4242ULL);
		QCOMPARE(context.faultAddress, 0xdeadbeefULL);
		QVERIFY(context.frames.empty());
		QVERIFY(context.modules.empty());
	}

	void frames_and_modules_are_capped()
	{
		std::string frames;
		std::string modules;
		for (int i = 0; i < kMaxCrashFrames + 10; ++i) { frames += "frame[" + std::to_string(i) + "]=0x400123\n"; }
		for (int i = 0; i < 40; ++i)
		{
			modules += "module[" + std::to_string(i) + "]=0x400000 0x401000 0x400000 /m" + std::to_string(i) + "\n";
		}
		const ReportContext context = parseReportContext(synthetic(frames, modules));
		QCOMPARE(int(context.frames.size()), kMaxCrashFrames);
		QCOMPARE(int(context.modules.size()), kMaxReportModules);
	}

	void a_hostile_module_name_is_made_printable()
	{
		const ReportContext context = parseReportContext(synthetic("frames=1\nframe[0]=0x400123\n",
			std::string("modules=1\nmodule[0]=0x400000 0x401000 0x400000 /x/ev\x01il\x7f.so\n")));
		QCOMPARE(int(context.frames.size()), 1);
		QCOMPARE(QString::fromStdString(context.frames[0].module), QStringLiteral("ev?il?.so"));
	}

#ifdef Q_OS_WIN
	void windows_installs_no_reporter_so_reads_only_text()
	{
		QVERIFY(!install("C:/does/not/matter"));
		QVERIFY(parseReportContext(synthetic("frames=0\n")).parsed);
	}
#else

	// -----------------------------------------------------------------------
	// 1b. What the handler body wrote reads back, through the real file.
	// -----------------------------------------------------------------------
	void the_handler_body_report_reads_back()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		QVERIFY(install(dir.path().toStdString()));
		setProjectPath("/home/someone/Music/my track.mmp");

		CrashInfo info;
		info.signal = SIGSEGV;
		info.faultAddress = 0xdeadbeefULL;
		info.programCounter = 0x123456ULL;
		info.threadId = 4242;
		info.processId = 77;
		info.unixTime = 1700000000ULL;
		info.frames[0] = 0x123456ULL;
		info.frames[1] = 0x7f0001ULL;
		info.frameCount = 2;
		QVERIFY(writeReportIfIdle(info));

		const QByteArray bytes = slurp(reportPathIn(dir));
		const ReportContext context = parseReportContext(bytes.toStdString());
		QVERIFY(context.parsed);
		QCOMPARE(context.signal, int(SIGSEGV));
		QCOMPARE(context.faultAddress, 0xdeadbeefULL);
		QCOMPARE(context.programCounter, 0x123456ULL);
		QCOMPARE(context.threadId, 4242ULL);
		QCOMPARE(context.processId, 77ULL);
		QCOMPARE(context.unixTime, 1700000000ULL);
		QCOMPARE(QString::fromStdString(context.project), QStringLiteral("/home/someone/Music/my track.mmp"));
		QVERIFY(!context.version.empty());
		QCOMPARE(int(context.frames.size()), 2);
		QCOMPARE(context.frames[0].address, 0x123456ULL);
		QCOMPARE(context.frames[1].address, 0x7f0001ULL);
	}

	// -----------------------------------------------------------------------
	// 2. A real fault: the report's own context names this binary.
	// -----------------------------------------------------------------------
	void real_fault_context_names_the_faulting_frame()
	{
		QTemporaryDir dir;
		QVERIFY2(dir.isValid(), "could not create a temporary working directory");
		const std::string workDir = dir.path().toStdString();
		QVERIFY(install(workDir));

		int status = 0;
		crashInChild(workDir, status);
		QVERIFY2(status != -1, "the crashing child hung: a crash must not deadlock");
		QVERIFY2(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, "the child must still die by SIGSEGV");

		const ReportContext context = parseReportContext(slurp(reportPathIn(dir)).toStdString());
		QVERIFY2(context.parsed, "the real report was not read back");
		QCOMPARE(context.signal, int(SIGSEGV));
		QCOMPARE(context.faultAddress, 1ULL);
		QVERIFY2(context.threadId != 0, "a real report must carry the crashing thread's id");
		QVERIFY2(context.processId != 0, "a real report must carry the process id");
		QVERIFY2(!context.frames.empty(), "a real fault must carry frames");
		QCOMPARE(context.frames[0].address, context.programCounter);
		QVERIFY2(context.frames[0].attributed, "the faulting frame must be attributed to a module");
		const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
		QCOMPARE(QString::fromStdString(context.frames[0].module), self);
		QVERIFY(!context.modules.empty());
	}

#endif // Q_OS_WIN
};

QTEST_GUILESS_MAIN(CrashReporterContextTest)
#include "CrashReporterContextTest.moc"
