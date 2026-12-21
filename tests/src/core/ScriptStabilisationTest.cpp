/*
 * ScriptStabilisationTest.cpp - the Lua API stabilisation contract (task #613)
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

/*!
 * Three promises, each proved rather than asserted in prose:
 *
 *  1. the version a script reads (lmms.version()/lmms.apiVersion()) and the
 *     version the loader enforces (`--! lmms-api <major>.<minor>`) both come
 *     from the build, so neither can drift from the other;
 *  2. script output reaches the DAW's logging path - the Qt message handler a
 *     build installs - not merely ScriptEngine's in-memory capture buffer;
 *  3. a script that raises a Lua error (or calls a name that does not exist)
 *     leaves the DAW alive and the engine usable, and says why on the console.
 *
 * docs/LUA-COMPATIBILITY-POLICY.md is the prose half of this contract.
 */

#include <QThread>
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QMutex>

#include <atomic>
#include <QMutexLocker>
#include <QProcess>
#include <QTemporaryDir>

#ifdef __GLIBC__
#include <malloc.h>
#endif

//! glibc's own malloc counter (mallinfo2, glibc 2.33) is what makes the
//! print() leak measurable from inside the process: a buffer whose destructor
//! never ran stays in `uordblks`/`hblkhd`. No other allocator the tests run on
//! exposes such a number, so the leak half of the regression is glibc-only; the
//! contract half (the raise still fails the run) holds everywhere.
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
#define LMMS_TEST_HAVE_MALLOC_COUNTER 1
#endif

#include "Engine.h"
#include "ScriptApiVersion.h"
#include "ScriptConsole.h"
#include "ScriptEngine.h"
#include "ScriptPackage.h"
#include "Song.h"

//! The version the *test* binary was compiled with. Deliberately taken from the
//! build instead of a literal: the engine's copy comes from the lmmsobjs
//! compile line, and comparing the two is what catches a hardcoded version.
static const char* const kExpectedApiVersion = ZENE_LUA_API_MAJOR_MINOR_STRING;
static const char* const kExpectedApiFullVersion = ZENE_LUA_API_VERSION_STRING;

namespace
{

/*! \brief Captures Qt log lines for its lifetime.
 *
 * The console streams from the script worker thread, so the handler can run
 * while this thread waits inside runString(); the mutex is for that, not for
 * style. Removal is in the destructor so an early QVERIFY return cannot leave a
 * dangling handler installed for the next slot.
 */
class LogCapture
{
public:
	LogCapture()
	{
		s_active = this;
		m_previous = qInstallMessageHandler(&LogCapture::handler);
	}

	~LogCapture()
	{
		qInstallMessageHandler(m_previous);
		s_active = nullptr;
	}

	LogCapture(const LogCapture&) = delete;
	LogCapture& operator=(const LogCapture&) = delete;

	QStringList messages() const
	{
		QMutexLocker locker(&m_mutex);
		return m_messages;
	}

private:
	static void handler(QtMsgType type, const QMessageLogContext& context, const QString& message)
	{
		Q_UNUSED(type);
		Q_UNUSED(context);
		if (s_active == nullptr)
		{
			return;
		}
		QMutexLocker locker(&s_active->m_mutex);
		s_active->m_messages.append(message);
	}

	QStringList m_messages;
	mutable QMutex m_mutex;
	QtMessageHandler m_previous{nullptr};

	static LogCapture* s_active;
};

LogCapture* LogCapture::s_active = nullptr;

//! Write \a source to \a path, failing the test when the file cannot be opened.
void writeScript(const QString& path, const QString& source)
{
	QFile file(path);
	QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
	file.write(source.toUtf8());
	file.close();
}

bool createDirectoryLink(const QString& target, const QString& link)
{
#ifdef _WIN32
	const QString command = QStringLiteral("mklink /J \"%1\" \"%2\"")
			.arg(QDir::toNativeSeparators(link), QDir::toNativeSeparators(target));
	QProcess process;
	process.start(QStringLiteral("cmd.exe"), {QStringLiteral("/d"), QStringLiteral("/c"), command});
	return process.waitForStarted() && process.waitForFinished(30000)
			&& process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
#else
	return QFile::link(target, link);
#endif
}

/*! \brief Bytes the process's allocator holds in use right now.
 *
 *  A block whose destructor never ran is still counted here: `uordblks` is the
 *  heap space malloc handed out and never took back, `hblkhd` the same for
 *  mmapped blocks. Returns -1 where no such counter exists (see
 *  LMMS_TEST_HAVE_MALLOC_COUNTER).
 */
long long heapInUseBytes()
{
#ifdef LMMS_TEST_HAVE_MALLOC_COUNTER
	const struct mallinfo2 info = mallinfo2();
	return static_cast<long long>(info.uordblks) + static_cast<long long>(info.hblkhd);
#else
	return -1;
#endif
}

//! Length of the first argument the failing print assembles before the raise.
constexpr int kFailingPrintPayloadChars = 8192;
//! Failing prints driven inside one measurement window.
constexpr int kFailingPrintRuns = 32;
/*! Heap growth one window may leave behind.
 *
 *  One stranded message buffer is already 16 KiB (the payload is UTF-16), so a
 *  window that keeps even four of them crosses 64 KiB; the limit leaves the
 *  allocator's own bookkeeping room below the 512 KiB a leak of all 32 runs
 *  costs.
 */
constexpr long long kFailingPrintGrowthLimit = 128 * 1024;

/*! \brief The print that must not strand the line it was assembling.
 *
 *  The first argument is long, so the message owns a heap buffer; the second
 *  argument's `__tostring` raises, so the conversion never returns.
 */
QString failingTostringPrintScript()
{
	return QStringLiteral("print(string.rep('x', %1), setmetatable({}, "
			"{__tostring = function() error('tostring-failed') end}))")
			.arg(kFailingPrintPayloadChars);
}

/*! \brief Drives \a runs failing prints and returns the heap growth they left.
 *
 *  Two runs warm the window up first: the worker thread's allocator arena, the
 *  engine's retained error string and the console's capture buffer each
 *  allocate once, and none of that is the leak being measured.
 */
long long heapGrowthAcrossFailingPrints(int runs)
{
	using namespace lmms;
	auto* engine = ScriptEngine::instance();
	for (int i = 0; i < 2; ++i)
	{
		QString warmUpError;
		engine->runString(failingTostringPrintScript(), &warmUpError);
	}
	const long long before = heapInUseBytes();
	for (int i = 0; i < runs; ++i)
	{
		QString error;
		engine->runString(failingTostringPrintScript(), &error);
	}
	return heapInUseBytes() - before;
}

} // namespace

class ScriptStabilisationTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		using namespace lmms;
		Engine::init(true);
	}

	void cleanupTestCase()
	{
		using namespace lmms;
		Engine::destroy();
	}

	void init()
	{
		using namespace lmms;
		Engine::getSong()->clearProject();
		ScriptEngine::instance()->takeLogMessages();
		ScriptEngine::instance()->setInstructionBudget(5000000);
		ScriptEngine::instance()->setAutoApply(true);
		ScriptConsole::setEnabled(true);
	}

	// -----------------------------------------------------------------------
	// 1. Versioning: the entry point, the header gate, and the build
	// -----------------------------------------------------------------------

	void versionEntryPointReportsTheBuiltVersion()
	{
		using namespace lmms;

		// C++ side: the values come from include/ScriptApiVersion.h, which is
		// fed by the top-level CMakeLists.txt variables in both compilation
		// units (see tests/CMakeLists.txt).
		QCOMPARE(ScriptApi::version(), QString::fromLatin1(kExpectedApiVersion));
		QCOMPARE(ScriptApi::fullVersion(), QString::fromLatin1(kExpectedApiFullVersion));
		QCOMPARE(ScriptApi::major(), int(ZENE_LUA_API_VERSION_MAJOR));
		QCOMPARE(ScriptApi::minor(), int(ZENE_LUA_API_VERSION_MINOR));
		QVERIFY2(!ScriptApi::stability().isEmpty(), "the API must state where it stands");

		// Lua side: the entry point a script actually calls.
		const QString source = QStringLiteral(R"(
assert(lmms.version() == '%1', 'lmms.version() is ' .. tostring(lmms.version()) .. ', expected %1')
assert(lmms.apiVersion() == '%2', 'lmms.apiVersion() is ' .. tostring(lmms.apiVersion()) .. ', expected %2')
assert(lmms.apiVersionMajor() == %3, 'major mismatch')
assert(lmms.apiVersionMinor() == %4, 'minor mismatch')
assert(type(lmms.apiStability()) == 'string' and #lmms.apiStability() > 0, 'no stability string')
assert(string.match(lmms.version(), '^%3%.%4$') ~= nil, 'version is not major.minor')
)").arg(QString::fromLatin1(kExpectedApiVersion),
		QString::fromLatin1(kExpectedApiFullVersion))
		.arg(ZENE_LUA_API_VERSION_MAJOR)
		.arg(ZENE_LUA_API_VERSION_MINOR);

		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(source, &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
	}

	void versionHeaderGateFollowsTheBuild()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// A script declaring exactly the version this build implements runs.
		const QString currentPath = dir.filePath(QStringLiteral("current.lua"));
		writeScript(currentPath, QStringLiteral("--! lmms-api %1\nprint('current ran')\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));
		QString error;
		QCOMPARE(int(engine->runFile(currentPath, &error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));

		// One minor ahead is refused, and the refusal names the version the
		// engine actually implements - a stale number here sends the author
		// chasing the wrong build.
		const QString aheadPath = dir.filePath(QStringLiteral("ahead.lua"));
		writeScript(aheadPath, QStringLiteral("--! lmms-api %1.%2\nprint('ahead ran')\n")
				.arg(ZENE_LUA_API_VERSION_MAJOR)
				.arg(ZENE_LUA_API_VERSION_MINOR + 1));
		error.clear();
		QCOMPARE(int(engine->runFile(aheadPath, &error)), int(ScriptEngine::RunResult::VersionError));
		QVERIFY2(error.contains(ScriptApi::version()), qPrintable(error));
		QVERIFY2(!engine->takeLogMessages().contains(QStringLiteral("ahead ran")),
			"a script that failed the version gate must not run");

		// A major bump is a break, so it is refused even though the minor is 0.
		const QString majorPath = dir.filePath(QStringLiteral("major.lua"));
		writeScript(majorPath, QStringLiteral("--! lmms-api %1.0\nprint('major ran')\n")
				.arg(ZENE_LUA_API_VERSION_MAJOR + 1));
		error.clear();
		QCOMPARE(int(engine->runFile(majorPath, &error)), int(ScriptEngine::RunResult::VersionError));
		QVERIFY2(!engine->takeLogMessages().contains(QStringLiteral("major ran")),
			"a script that failed the version gate must not run");
	}

	// -----------------------------------------------------------------------
	// 2. Console: script output reaches the DAW's logging path
	// -----------------------------------------------------------------------

	void consoleOutputReachesTheLoggingPath()
	{
		using namespace lmms;
		LogCapture capture;

		QString error;
		const auto result = ScriptEngine::instance()->runString(
			QStringLiteral("print('console-proof-line')\n"
					"lmms.log():info('logged-line')\n"
					"lmms.log():warn('warned-line')"), &error);

		const QStringList streamed = capture.messages();

		QCOMPARE(int(result), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));

		// The proof is the message handler installed above - the same Qt logging
		// path every other qInfo()/qWarning() in the product goes through - not
		// the mere fact that LuaLog::info() was called.
		QVERIFY2(streamed.filter(QStringLiteral("lua: console-proof-line")).size() == 1,
			qPrintable(streamed.join('|')));
		QVERIFY2(streamed.filter(QStringLiteral("lua: [info] logged-line")).size() == 1,
			qPrintable(streamed.join('|')));
		QVERIFY2(streamed.filter(QStringLiteral("lua: [warn] warned-line")).size() == 1,
			qPrintable(streamed.join('|')));

		// The capture buffer still holds the raw lines: the console is an
		// addition to the existing surface, not a replacement for it.
		const QStringList captured = ScriptEngine::instance()->takeLogMessages();
		QVERIFY2(captured.contains(QStringLiteral("console-proof-line")), qPrintable(captured.join('|')));
		QVERIFY2(captured.contains(QStringLiteral("[info] logged-line")), qPrintable(captured.join('|')));
	}

	void consoleStreamingIsSwitchable()
	{
		using namespace lmms;
		LogCapture capture;

		ScriptConsole::setEnabled(false);
		QVERIFY(!ScriptConsole::enabled());
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(QStringLiteral("print('muted-line')"), &error)),
			int(ScriptEngine::RunResult::Ok));

		const QStringList streamed = capture.messages();

		QCOMPARE(static_cast<int>(streamed.filter(QStringLiteral("muted-line")).size()), 0);
		// Turning the console off loses nothing but the streamed copy.
		const QStringList captured = ScriptEngine::instance()->takeLogMessages();
		QVERIFY2(captured.contains(QStringLiteral("muted-line")), qPrintable(captured.join('|')));
	}

	/*! The capture limit is the console's limit too: once the buffer has had to
	 *  drop a line, nothing more is streamed. Otherwise the flood the limit
	 *  exists to stop still reaches Qt's message handler, line by line.
	 *
	 *  Both halves of the output are counted - the installed message handler and
	 *  the engine's own `logged` signal - so a fix cannot cover only one.
	 */
	void streamedOutputStopsAtTheCaptureLimit()
	{
		using namespace lmms;
		LogCapture capture;
		// DirectConnection runs the slot where logMessage() runs, the script
		// worker, so the counter is atomic.
		std::atomic<int> signalled{0};
		const auto connection = QObject::connect(ScriptEngine::instance(), &ScriptEngine::logged,
			ScriptEngine::instance(), [&signalled](const QString&) { signalled.fetch_add(1); },
			Qt::DirectConnection);

		// Far more lines than the capture holds, so the notice is reached inside
		// the run and what follows it is the output a stream must drop.
		QString error;
		const auto result = ScriptEngine::instance()->runString(
			QStringLiteral("for i = 1, 5000 do print('line ' .. i) end"), &error);
		const QStringList captured = ScriptEngine::instance()->takeLogMessages();
		// A new run resets the budget, so streaming has to come back.
		QString freshError;
		const auto fresh = ScriptEngine::instance()->runString(
			QStringLiteral("print('streaming resumed')"), &freshError);
		QObject::disconnect(connection);

		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		QVERIFY2(fresh == ScriptEngine::RunResult::Ok, qPrintable(freshError));
		// Premise: the limit really was reached - the buffer ends with the notice.
		QVERIFY2(!captured.isEmpty()
				&& captured.last() == ScriptConsole::CaptureBuffer::truncationNotice(),
			qPrintable(captured.join('|')));

		QStringList console;
		for (const QString& message : capture.messages())
		{
			if (message.startsWith(QStringLiteral("lua: "))) { console << message; }
		}
		// Every retained line was streamed as it was appended, so was the line
		// whose append produced the notice instead, and the fresh run's one.
		const int expected = static_cast<int>(captured.size()) + 2;
		QCOMPARE(static_cast<int>(console.size()), expected);
		QCOMPARE(signalled.load(), expected);
		QCOMPARE(static_cast<int>(console.count(QStringLiteral("lua: ")
				+ ScriptConsole::CaptureBuffer::truncationNotice())), 1);
		QCOMPARE(console.last(), QStringLiteral("lua: streaming resumed"));
	}

	// -----------------------------------------------------------------------
	// 3. Negative control: a failing script never takes the DAW with it
	// -----------------------------------------------------------------------

	void luaErrorIsSurvivedAndTheEngineStaysUsable()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		LogCapture capture;

		// (a) an explicit error() in the script
		QString error;
		QCOMPARE(int(engine->runString(QStringLiteral("print('before the error')\n"
				"error('deliberate failure')"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("deliberate failure")), qPrintable(error));
		QVERIFY(engine->lastRunFailed());

		// (b) an undefined entry point on the API namespace
		error.clear();
		QCOMPARE(int(engine->runString(QStringLiteral("lmms.thisEntryPointDoesNotExist()"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("thisEntryPointDoesNotExist")), qPrintable(error));

		// (c) an undefined method on a bound class
		error.clear();
		QCOMPARE(int(engine->runString(QStringLiteral("lmms.patternStore():noSuchMethod()"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("noSuchMethod")), qPrintable(error));

		const QStringList streamed = capture.messages();

		// The failures said so on the console: an author debugging by prints
		// must not see output stop with no reason.
		QVERIFY2(!streamed.filter(QStringLiteral("deliberate failure")).isEmpty(),
			qPrintable(streamed.join('|')));
		QVERIFY2(!streamed.filter(QStringLiteral("noSuchMethod")).isEmpty(),
			qPrintable(streamed.join('|')));

		// The engine is still usable ...
		error.clear();
		QCOMPARE(int(engine->runString(QStringLiteral("print('engine still usable')"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(!engine->lastRunFailed());
		QVERIFY(engine->takeLogMessages().contains(QStringLiteral("engine still usable")));

		// ... and the worker thread and the apply-side contract survived all
		// three failures: scripts still run off the calling thread, and engine
		// state is still mutated by the apply side.
		QVERIFY2(engine->workerThread() != QThread::currentThread(),
			"scripts must still run on the dedicated worker thread");
		QVERIFY2(engine->workerThread()->isRunning(), "the script worker thread died");
		engine->setAutoApply(false);
		error.clear();
		// addNoteAt() is queued and never read back, so with autoApply off it
		// stays pending - proof the apply side, not the worker, still owns the
		// queue after the three failures above. (addPattern() alone would prove
		// nothing: it reads the new pattern back, which flushes the queue.)
		QCOMPARE(int(engine->runString(QStringLiteral(
				"local clip = lmms.song():patternStore():addPattern()\n"
				"clip:addNoteAt(60, 0, 10, 100)"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY2(engine->pendingCommandCount() > 0, "the command queue stopped accepting work");
		QVERIFY2(engine->processCommands() > 0, "the queued command could not be applied");
		QCOMPARE(engine->lastApplyThread(), QThread::currentThread());
		engine->setAutoApply(true);
	}

	void failedScriptOutputStopsAtTheFailure()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		// The script prints, then fails. Both facts must be observable: the
		// output before the error is kept, and the run is reported as failed.
		QString error;
		QCOMPARE(int(engine->runString(QStringLiteral("print('reached before failure')\n"
				"local x = nil\nprint(x.field)"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(!error.isEmpty(), "a failed run must explain itself");

		const QStringList captured = engine->takeLogMessages();
		QVERIFY2(captured.contains(QStringLiteral("reached before failure")), qPrintable(captured.join('|')));
		QVERIFY2(captured.contains(error), qPrintable(captured.join('|')));
	}

	/*! A `__tostring` that raises while print() is assembling its line must not
	 *  strand the line's storage.
	 *
	 *  `luaL_tolstring` runs the metamethod unprotected, so the raise is a Lua
	 *  longjmp out of print() past the live QString - and a longjmp runs no C++
	 *  destructor, so the message's buffer stayed allocated for the life of the
	 *  process. The fix converts under a protected call, returns the raise to
	 *  print(), and re-raises it only once the QString is gone.
	 *
	 *  Both halves are asserted, because a "fix" that swallowed the error would
	 *  pass the second one alone: the run must still fail with the
	 *  metamethod's error, and the heap must not grow by the message.
	 */
	void aFailingTostringStrandsNoPrintBuffer()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		// (a) the raise still reaches the script, exactly as before the fix
		QString error;
		QCOMPARE(int(engine->runString(failingTostringPrintScript(), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("tostring-failed")), qPrintable(error));
		const QStringList failedRun = engine->takeLogMessages();
		QVERIFY2(!failedRun.join(QLatin1Char('\n')).contains(QString(64, QLatin1Char('x'))),
			"a print that raised must not log the half-built line");

		// (b) a `__tostring` that works still prints: the protected conversion
		// may not change what print() does on the path that succeeds.
		error.clear();
		QCOMPARE(int(engine->runString(QStringLiteral(
				"print(setmetatable({}, {__tostring = function() return 'well-behaved-tostring' end}))"),
				&error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QCOMPARE(engine->takeLogMessages(), QStringList{QStringLiteral("well-behaved-tostring")});

		// (c) the storage: the runs leave no message buffer behind
#ifdef LMMS_TEST_HAVE_MALLOC_COUNTER
		const long long growth = heapGrowthAcrossFailingPrints(kFailingPrintRuns);
		qInfo("heap growth across %d failing prints: %lld bytes (limit %lld)",
			kFailingPrintRuns, growth, kFailingPrintGrowthLimit);
		QVERIFY2(growth < kFailingPrintGrowthLimit,
			qPrintable(QStringLiteral("%1 failing prints grew the heap by %2 bytes "
				"(limit %3); each message owns a %4-character buffer that must not "
				"outlive the raise").arg(kFailingPrintRuns).arg(growth)
				.arg(kFailingPrintGrowthLimit).arg(kFailingPrintPayloadChars)));
#endif
	}

	// -----------------------------------------------------------------------
	// 4. Package format: naming, discovery, and the entry script
	// -----------------------------------------------------------------------

	void packageNamesAreValidated()
	{
		using namespace lmms;
		QVERIFY(ScriptPackages::isValidName(QStringLiteral("arp")));
		QVERIFY(ScriptPackages::isValidName(QStringLiteral("note-gen_2")));
		QVERIFY(ScriptPackages::isValidName(QString(64, QLatin1Char('a'))));
		QVERIFY(!ScriptPackages::isValidName(QString()));
		QVERIFY2(!ScriptPackages::isValidName(QStringLiteral("Arp")), "names are lowercase");
		QVERIFY2(!ScriptPackages::isValidName(QStringLiteral("2arp")), "a name may not start with a digit");
		QVERIFY2(!ScriptPackages::isValidName(QStringLiteral("..")), "a name is a path component");
		QVERIFY2(!ScriptPackages::isValidName(QStringLiteral("arp/../etc")), "no separators in a name");
		QVERIFY2(!ScriptPackages::isValidName(QStringLiteral("note gen")), "no spaces in a name");
		QVERIFY2(!ScriptPackages::isValidName(QString(65, QLatin1Char('a'))), "65 characters is too long");
	}

	void packagesAreDiscoveredAndTheirEntryScriptsRun()
	{
		using namespace lmms;
		QTemporaryDir root;
		QVERIFY(root.isValid());
		QDir rootDir(root.path());

		// A valid package with a manifest.
		QVERIFY(rootDir.mkpath(QStringLiteral("arp")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("arp/package.lua")),
			QStringLiteral("--! lmms-api %1\n--! lmms-package arp 0.2\nprint('arp package ran')\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));

		// A valid package without a manifest: the version stays empty rather
		// than being invented.
		QVERIFY(rootDir.mkpath(QStringLiteral("drums")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("drums/package.lua")),
			QStringLiteral("--! lmms-api %1\nprint('drums package ran')\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));

		// Skipped, not reported as broken: an invalid directory name, a
		// directory with no entry script, and a loose script file (the product
		// ships loose example scripts beside packages).
		QVERIFY(rootDir.mkpath(QStringLiteral("Bad Name")));
		QVERIFY(rootDir.mkpath(QStringLiteral("empty")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("hello.lua")),
			QStringLiteral("--! lmms-api %1\nprint('loose script')\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));

		const QVector<ScriptPackage> packages = ScriptPackages::scan(root.path());
		QCOMPARE(static_cast<int>(packages.size()), 2);
		QCOMPARE(packages[0].name, QStringLiteral("arp"));
		QCOMPARE(packages[0].version, QStringLiteral("0.2"));
		QVERIFY(packages[0].isValid());
		QCOMPARE(packages[0].entryPath, rootDir.absoluteFilePath(QStringLiteral("arp/package.lua")));
		QCOMPARE(packages[1].name, QStringLiteral("drums"));
		QVERIFY2(packages[1].version.isEmpty(), "an absent manifest must not invent a version");

		// A discovered entry is an ordinary v0 script: the engine runs it.
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runFile(packages[0].entryPath, &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		QVERIFY(ScriptEngine::instance()->takeLogMessages().contains(QStringLiteral("arp package ran")));

		// The package format adds no way around the version gate.
		QVERIFY(rootDir.mkpath(QStringLiteral("future")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("future/package.lua")),
			QStringLiteral("--! lmms-api %1.0\nprint('future ran')\n")
				.arg(ZENE_LUA_API_VERSION_MAJOR + 1));
		QCOMPARE(static_cast<int>(ScriptPackages::scan(root.path()).size()), 3);
		error.clear();
		QCOMPARE(int(ScriptEngine::instance()->runFile(
				rootDir.absoluteFilePath(QStringLiteral("future/package.lua")), &error)),
			int(ScriptEngine::RunResult::VersionError));
		QVERIFY2(!ScriptEngine::instance()->takeLogMessages().contains(QStringLiteral("future ran")),
			"a package must not bypass the version gate");
	}

	//! The scanner must not read a WHOLE entry script to find a manifest that
	//! lives in its first 4 KB: a package script may be megabytes long, and
	//! discovery allocates what it reads.
	void packageScanningReadsOnlyTheManifestWindow()
	{
		using namespace lmms;
		QTemporaryDir root;
		QVERIFY(root.isValid());
		QDir rootDir(root.path());
		QVERIFY(rootDir.mkpath(QStringLiteral("big")));

		// A 4 MB entry script whose manifest sits in the first bytes.
		QByteArray script("--! lmms-api " + QByteArray(kExpectedApiVersion)
			+ "\n--! lmms-package big 1.0\n");
		script.append(QByteArray(4 * 1024 * 1024 - script.size(), 'x'));
		QFile file(rootDir.absoluteFilePath(QStringLiteral("big/package.lua")));
		QVERIFY(file.open(QIODevice::WriteOnly));
		QVERIFY(file.write(script) == script.size());
		file.close();

		const qint64 before = ScriptPackages::entryScriptBytesReadForTesting();
		const QVector<ScriptPackage> packages = ScriptPackages::scan(root.path());
		const qint64 read = ScriptPackages::entryScriptBytesReadForTesting() - before;

		// The package is still found, with its version: bounding the read must
		// not break discovery.
		QCOMPARE(static_cast<int>(packages.size()), 1);
		QCOMPARE(packages[0].name, QStringLiteral("big"));
		QCOMPARE(packages[0].version, QStringLiteral("1.0"));

		QVERIFY2(read <= 4096,
			qPrintable(QStringLiteral("discovery read %1 bytes of a 4 MB entry script").arg(read)));
	}

	//! The manifest window is 4 KB of BYTES, not 4096 characters: a manifest
	//! that starts past byte 4096 is outside the window, however few characters
	//! it takes to get there.
	void manifestWindowIsMeasuredInBytes()
	{
		using namespace lmms;
		// 3000 two-byte characters: 6000 bytes of source, but only 3000
		// characters - the manifest below sits past byte 4096 and inside
		// character 4096.
		const QString far = QString(3000, QChar(0x00E9))
			+ QStringLiteral("\n--! lmms-package my-fx 1.2.3\n");
		const ScriptPackage parsed = ScriptPackages::parseManifest(far);
		QVERIFY2(parsed.name.isEmpty(),
			"the manifest window is 4096 bytes, not 4096 characters");
		QVERIFY(parsed.version.isEmpty());

		// The same manifest inside the byte window is still found: the limit
		// must not swallow a declaration that is there.
		const QString near = QString(1000, QChar(0x00E9))
			+ QStringLiteral("\n--! lmms-package my-fx 1.2.3\n");
		QCOMPARE(ScriptPackages::parseManifest(near).name, QStringLiteral("my-fx"));
		QCOMPARE(ScriptPackages::parseManifest(near).version, QStringLiteral("1.2.3"));

		// Discovery agrees: a package whose manifest is past the byte window
		// is listed, with no version.
		QTemporaryDir root;
		QVERIFY(root.isValid());
		QDir rootDir(root.path());
		QVERIFY(rootDir.mkpath(QStringLiteral("my-fx")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("my-fx/package.lua")), near);
		const QVector<ScriptPackage> packages = ScriptPackages::scan(root.path());
		QCOMPARE(static_cast<int>(packages.size()), 1);
		QCOMPARE(packages[0].name, QStringLiteral("my-fx"));
		QCOMPARE(packages[0].version, QStringLiteral("1.2.3"));

		QTemporaryDir farRoot;
		QVERIFY(farRoot.isValid());
		QDir farRootDir(farRoot.path());
		QVERIFY(farRootDir.mkpath(QStringLiteral("my-fx")));
		writeScript(farRootDir.absoluteFilePath(QStringLiteral("my-fx/package.lua")), far);
		const QVector<ScriptPackage> farPackages = ScriptPackages::scan(farRoot.path());
		QCOMPARE(static_cast<int>(farPackages.size()), 1);
		QCOMPARE(farPackages[0].name, QStringLiteral("my-fx"));
		QVERIFY2(farPackages[0].version.isEmpty(),
			"a manifest past byte 4096 is outside the window");
	}

	//! Discovery stays INSIDE the scripts root: a package directory that is a
	//! symlink to somewhere else would make the package's imports load from
	//! outside the root.
	void packageDiscoveryStaysInsideTheScriptsRoot()
	{
		using namespace lmms;
		QTemporaryDir root;
		QTemporaryDir outside;
		QVERIFY(root.isValid());
		QVERIFY(outside.isValid());
		QDir rootDir(root.path());
		QDir outsideDir(outside.path());

		// A package inside the root: it must still be found.
		QVERIFY(rootDir.mkpath(QStringLiteral("arp")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("arp/package.lua")),
			QStringLiteral("--! lmms-api %1\n--! lmms-package arp 1.0\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));

		// A package outside the root, and a symlink to it inside the root.
		QVERIFY(outsideDir.mkpath(QStringLiteral("evil")));
		writeScript(outsideDir.absoluteFilePath(QStringLiteral("evil/package.lua")),
			QStringLiteral("--! lmms-api %1\n--! lmms-package evil 9.9\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));
		QVERIFY(createDirectoryLink(outsideDir.absoluteFilePath(QStringLiteral("evil")),
			rootDir.absoluteFilePath(QStringLiteral("evil"))));

		// An entry script that is a symlink out of the root: refused as well.
		// File symlinks need privileges on Windows; the directory-link cases
		// above and below still cover root containment there.
	#ifndef _WIN32
		QVERIFY(rootDir.mkpath(QStringLiteral("leak")));
		QVERIFY(QFile::link(outsideDir.absoluteFilePath(QStringLiteral("evil/package.lua")),
			rootDir.absoluteFilePath(QStringLiteral("leak/package.lua"))));
	#endif

		QVector<ScriptPackage> packages = ScriptPackages::scan(root.path());
		QCOMPARE(static_cast<int>(packages.size()), 1);
		QCOMPARE(packages[0].name, QStringLiteral("arp"));

		// A symlink that stays INSIDE the root is still a package: only the
		// escapes are refused.
		QVERIFY(createDirectoryLink(rootDir.absoluteFilePath(QStringLiteral("arp")),
			rootDir.absoluteFilePath(QStringLiteral("alias"))));
		packages = ScriptPackages::scan(root.path());
		QCOMPARE(static_cast<int>(packages.size()), 2);
		QCOMPARE(packages[0].name, QStringLiteral("alias"));
		QCOMPARE(packages[1].name, QStringLiteral("arp"));
	}

	//! A DIRECTORY named package.lua is not a package: the entry must be a file
	//! a script can be loaded from, and QFileInfo::exists() is true for the
	//! directory too, so the scanner listed a package whose entry cannot be run.
	void aDirectoryNamedPackageLuaIsNotAPackage()
	{
		using namespace lmms;
		QTemporaryDir root;
		QVERIFY(root.isValid());
		QDir rootDir(root.path());

		QVERIFY(rootDir.mkpath(QStringLiteral("bundle/package.lua")));
		QVERIFY(QFileInfo(rootDir.absoluteFilePath(QStringLiteral("bundle/package.lua"))).isDir());

		// A second, well-formed package beside it: the scanner must still find
		// that one, so a skip cannot pass by breaking discovery entirely.
		QVERIFY(rootDir.mkpath(QStringLiteral("arp")));
		writeScript(rootDir.absoluteFilePath(QStringLiteral("arp/package.lua")),
			QStringLiteral("--! lmms-api %1\nprint('arp package ran')\n")
				.arg(QString::fromLatin1(kExpectedApiVersion)));

		const QVector<ScriptPackage> packages = ScriptPackages::scan(root.path());
		QCOMPARE(static_cast<int>(packages.size()), 1);
		QCOMPARE(packages[0].name, QStringLiteral("arp"));
	}

	void manifestParsingIsStrict()
	{
		using namespace lmms;
		const ScriptPackage parsed = ScriptPackages::parseManifest(QStringLiteral(
			"--! lmms-api 0.1\n--! lmms-package my-fx 1.2.3\nprint('x')\n"));
		QCOMPARE(parsed.name, QStringLiteral("my-fx"));
		QCOMPARE(parsed.version, QStringLiteral("1.2.3"));

		// A name-only manifest is legal: the version is optional.
		QCOMPARE(ScriptPackages::parseManifest(QStringLiteral("--! lmms-package solo")).name,
			QStringLiteral("solo"));
		// Malformed or invalid declarations yield no package at all.
		QVERIFY(ScriptPackages::parseManifest(QStringLiteral("print('x')")).name.isEmpty());
		QVERIFY(ScriptPackages::parseManifest(QStringLiteral("--! lmms-package Bad Name")).name.isEmpty());
		QVERIFY(ScriptPackages::parseManifest(
			QStringLiteral("--! lmms-package ../escape 1.0")).name.isEmpty());
	}

	//! cluster new-p12-230: the sibling manifest parser has the same defect
	//! shape - a `--! lmms-package` line inside a Lua string must not become
	//! the package declaration, and a declaration after code is not one.
	void manifestIgnoresStringContents()
	{
		using namespace lmms;
		QCOMPARE(ScriptPackages::parseManifest(QStringLiteral(
			"local s = [[\n--! lmms-package fake 9.9\n]]\n--! lmms-package arp 0.2\n")).name,
			QStringLiteral("arp"));
		QVERIFY(ScriptPackages::parseManifest(QStringLiteral(
			"--x[\nlocal s = [[\n--! lmms-package fake 9.9\n]]\n")).name.isEmpty());
		QVERIFY(ScriptPackages::parseManifest(QStringLiteral(
			"-- comment\rlocal s = [[\n--! lmms-package fake 9.9\n]]\n")).name.isEmpty());
		QCOMPARE(ScriptPackages::parseManifest(QStringLiteral(
			"--! lmms-api 0.1\n--! lmms-package arp 0.2\nlocal s = [[\n--! lmms-package evil 9.9\n]]\n")).name,
			QStringLiteral("arp"));
		QVERIFY(ScriptPackages::parseManifest(QStringLiteral(
			"local s = [[\n--! lmms-package evil 9.9\n]]\n")).name.isEmpty());
		// Placement outside strings is unchanged: a manifest after code
		// still declares; only string contents are excluded.
		QCOMPARE(ScriptPackages::parseManifest(QStringLiteral(
			"print(1)\n--! lmms-package evil 9.9\n")).name, QStringLiteral("evil"));
		// Inside a block COMMENT the line is still comment text: it declares.
		QCOMPARE(ScriptPackages::parseManifest(QStringLiteral(
			"--[[ note\n--! lmms-package evil 9.9\n]]\n--! lmms-package arp 0.2\n")).name,
			QStringLiteral("evil"));
	}
};

QTEST_GUILESS_MAIN(ScriptStabilisationTest)
#include "ScriptStabilisationTest.moc"
