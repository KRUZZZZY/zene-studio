/*
 * ScriptEngineTest.cpp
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

#include <QThread>
#include <QtTest>

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <atomic>
#include <cmath>

#include "AutomatableModel.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "ProjectJournal.h"
#include "ScriptEngine.h"
#include "ScriptApiVersion.h"
#include "ScriptConsole.h"
#include "Song.h"
#include "Track.h"

//! Path to data/scripts, injected by tests/CMakeLists.txt.
#ifndef LUA_SCRIPT_DIR
#define LUA_SCRIPT_DIR "data/scripts"
#endif

//! Build-tree plugin dir, injected by tests/CMakeLists.txt.
#ifndef LMMS_TEST_PLUGIN_DIR
#define LMMS_TEST_PLUGIN_DIR "plugins"
#endif

namespace
{

/*!
 * Windows: a test host cannot load a plugin MODULE library at runtime.
 *
 * Every plugin module links the zene executable, so an MSVC module's import
 * descriptor names zene.exe; the Windows loader then fails with
 * ERROR_MOD_NOT_FOUND (126) because the test host is not zene.exe. CI
 * (msvc-x64, QT_FORCE_STDERR_LOGGING=1) shows the loader error verbatim:
 *   QWARN : ... Cannot load library ...\plugins\tripleoscillator.dll:
 *           The specified module could not be found.
 * On Linux/macOS the module's undefined lmms symbols are bound from the
 * loading process's exported symbol table (the test target sets
 * ENABLE_EXPORTS), so the same load succeeds there. The product loads these
 * modules inside zene.exe, where the import resolves by construction: this
 * is a test-host limitation, not a product defect.
 */
constexpr auto testHostCanLoadPluginModules() -> bool
{
#ifdef Q_OS_WIN
	return false;
#else
	return true;
#endif
}

} // namespace

class ScriptEngineTest : public QObject
{
	Q_OBJECT
private slots:
	//! isCompatibleVersion on strings no header could produce - the header's own pattern only
	//! passes digits.digits - which is why runScript's rows never reach these refusals (gate 2,
	//! hosted run 36747963198: both "malformed" branches entered uncovered).
	void aMalformedVersionIsRefusedByName()
	{
		for (const QString& version : {QStringLiteral("1"), QStringLiteral("1.2.3"), QStringLiteral("a.b"),
			QStringLiteral("1.x"), QString()})
		{
			QString reason;
			QVERIFY2(!lmms::ScriptEngine::isCompatibleVersion(version, &reason), qPrintable(version));
			QCOMPARE(reason, QStringLiteral("malformed version '%1'").arg(version));
			QVERIFY(!lmms::ScriptEngine::isCompatibleVersion(version));
		}
	}

	void initTestCase()
	{
		using namespace lmms;
		// Tell PluginFactory where the build-tree plugins live *before* it is
		// first instantiated (it reads LMMS_PLUGIN_DIR in its constructor).
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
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
	}

	// --- G4: API versioning (spec section 6) ---

	void testVersionHeader_data()
	{
		QTest::addColumn<QString>("source");
		QTest::addColumn<int>("expected");

		using Result = lmms::ScriptEngine::RunResult;
		// The versions are DERIVED from the build (include/ScriptApiVersion.h,
		// which this test binary gets from the same CMake variables as the
		// engine - docs/LUA-COMPATIBILITY-POLICY.md §1). They were spelled
		// 1.0 / 0.1 / 0.0 / 0.2 until the DAW-control binding bumped MINOR to
		// 0.2, at which point the "too-new" row named the CURRENT version and
		// the row could only pass by pinning a stale number. The gate is
		// ScriptEngine::isCompatibleVersion: the major must match the build's,
		// and the minor must not exceed it.
		const QString major = QString::number(ZENE_LUA_API_VERSION_MAJOR);
		const QString minor = QString::number(ZENE_LUA_API_VERSION_MINOR);
		const QString nextMajor = QString::number(ZENE_LUA_API_VERSION_MAJOR + 1);
		const QString nextMinor = QString::number(ZENE_LUA_API_VERSION_MINOR + 1);

		QTest::newRow("missing") << "print('x')" << int(Result::VersionError);
		QTest::newRow("too-new-major")
			<< QStringLiteral("--! lmms-api %1.0\nprint('x')").arg(nextMajor)
			<< int(Result::VersionError);
		QTest::newRow("too-new-minor")
			<< QStringLiteral("--! lmms-api %1.%2\nprint('x')").arg(major, nextMinor)
			<< int(Result::VersionError);
		QTest::newRow("malformed")
			<< "--! lmms-api nonsense\nprint('x')" << int(Result::VersionError);
		QTest::newRow("current-ok")
			<< QStringLiteral("--! lmms-api %1.%2\nprint('x')").arg(major, minor)
			<< int(Result::Ok);
		QTest::newRow("older-minor-ok")
			<< QStringLiteral("--! lmms-api %1.0\nprint('x')").arg(major)
			<< int(Result::Ok);
	}

	void testVersionHeader()
	{
		using namespace lmms;
		QFETCH(QString, source);
		QFETCH(int, expected);

		// A private directory per call. QDir::tempPath() is shared with every other
		// process on the box - including a sibling worktree running its own ctest -
		// so a fixed file name there is read back by whoever wrote it last, and the
		// test fails on another process's source. That is the "passes alone, fails
		// under load" shape this file must not have.
		QTemporaryDir versionHeaderDir;
		QVERIFY(versionHeaderDir.isValid());
		const QString path = QDir(versionHeaderDir.path()).absoluteFilePath("lmms-version-test.lua");
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		file.write(source.toUtf8());
		file.close();

		QString error;
		const auto result = ScriptEngine::instance()->runFile(path, &error);
		QFile::remove(path);
		QCOMPARE(int(result), expected);
		if (expected != int(ScriptEngine::RunResult::Ok))
		{
			QVERIFY2(!error.isEmpty(), "a rejected script must explain why");
		}
	}

	void testParseVersionHeader()
	{
		using namespace lmms;
		QCOMPARE(ScriptEngine::parseVersionHeader("--! lmms-api 0.1\n"), QStringLiteral("0.1"));
		QCOMPARE(ScriptEngine::parseVersionHeader("--! lmms-api 2.7\nprint(1)"), QStringLiteral("2.7"));
		QCOMPARE(ScriptEngine::parseVersionHeader("print(1)"), QString());
	}

	//! cluster new-p12-230: a `--! ...-api` line inside a Lua string literal is
	//! string CONTENT, not a header - the parser must not mistake it for one.
	//! The real header still parses from the leading comment area, before any
	//! code; a code-first script whose only "header" lives in a string declares
	//! no version (and the loader must refuse it, not honour the string).
	void versionHeaderIgnoresStringContents()
	{
		using namespace lmms;
		QCOMPARE(ScriptEngine::parseVersionHeader(QStringLiteral(
			"local s = [[\n--! zene-api 9.0\n]]\n--! zene-api 0.1\n")), QStringLiteral("0.1"));
		QCOMPARE(ScriptEngine::parseVersionHeader(QStringLiteral(
			"--x[\nlocal s = [[\n--! zene-api 9.0\n]]\n")), QString());
		QCOMPARE(ScriptEngine::parseVersionHeader(QStringLiteral(
			"-- comment\rlocal s = [[\n--! zene-api 9.0\n]]\n")), QString());
		// The reported shape: valid leading header, then a long string whose
		// second line looks like a 9.0 header. The regex matched the string
		// line first (Multiline ^) and the loader rejected the script.
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("--! zene-api 0.1\nlocal s = [[\n--! zene-api 9.0\n]]\n")),
			QStringLiteral("0.1"));
		// A code-first script: the string is the only candidate, so no header.
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("local s = [[\n--! zene-api 9.0\n]]\nprint(s)\n")),
			QString());
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("local s = [==[\n--! lmms-api 9.0\n]==]\n")),
			QString());
		// A header line after code still declares (placement outside strings
		// is unchanged by this fix); only string contents are excluded.
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("print(1)\n--! zene-api 9.0\n")), QStringLiteral("9.0"));
		// Comments and blank lines before the header are the leading area:
		// the header still parses there.
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("-- a comment\n\n--! zene-api 0.2\nprint(1)\n")),
			QStringLiteral("0.2"));
		// Inside a block COMMENT the line is still comment text: it declares.
		QCOMPARE(ScriptEngine::parseVersionHeader(
			QStringLiteral("--[[ block\n--! zene-api 9.0\n]]\n--! zene-api 0.1\n")),
			QStringLiteral("9.0"));
		// runFile integration: the string-contents case must RUN, not be
		// refused as requiring API 9.0.
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = QDir(dir.path()).absoluteFilePath(QStringLiteral("string-header.lua"));
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		file.write(QStringLiteral("--! zene-api %1\nlocal s = [[\n--! zene-api 9.0\n]]\nprint('string header script ran')\n")
			.arg(QString::fromLatin1(ZENE_LUA_API_MAJOR_MINOR_STRING)).toUtf8());
		file.close();
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runFile(path, &error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
	}

	// --- G1: engine runs a script, output observed via LuaLog ---

	void testHelloScript()
	{
		using namespace lmms;
		QString error;
		const auto result = ScriptEngine::instance()->runFile(
			QStringLiteral(LUA_SCRIPT_DIR) + "/hello.lua", &error);
		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));

		const QStringList log = ScriptEngine::instance()->takeLogMessages();
		for (const QString& line : log) { qInfo().noquote() << "lua:" << line; }
		QVERIFY2(log.filter("Hello from Lua Lua 5.4").size() == 1,
			qPrintable(log.join('|')));
		// hello.lua greets with `zene.version()` (data/scripts/hello.lua), so the
		// expectation is the version THIS build reports - derived from the same
		// CMake variables the engine is compiled with (docs/LUA-COMPATIBILITY-
		// POLICY.md §1). The 0.1 literal this replaced was the pre-DAW-binding
		// value; MINOR moved to 0.2 when zene.mixer() was added.
		QVERIFY2(log.filter(QStringLiteral("Zene Studio Lua API %1")
				.arg(QString::fromLatin1(ZENE_LUA_API_MAJOR_MINOR_STRING))).size() == 1,
			qPrintable(log.join('|')));
		QVERIFY2(log.contains("hello.lua finished"), qPrintable(log.join('|')));
	}

	void testLogCaptureIsBoundedPerRun()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QString error;

		// Keep the regression's large lines out of Qt's test output. The capture
		// API under test remains enabled.
		ScriptConsole::setEnabled(false);
		const auto result = engine->runString(QStringLiteral(
			"local line = string.rep('x', 600000)\n"
			"print(line)\n"
			"print(line)\n"
			"print('after limit')"), &error);
		ScriptConsole::setEnabled(true);

		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		const QStringList captured = engine->takeLogMessages();
		QCOMPARE(captured.size(), 2);
		QCOMPARE(captured.at(0).size(), qsizetype(600000));
		QCOMPARE(captured.at(1),
			QStringLiteral("[script output truncated: further lines dropped]"));

		QVERIFY2(engine->runString(QStringLiteral("print('fresh run')"), &error)
			== ScriptEngine::RunResult::Ok, qPrintable(error));
		QCOMPARE(engine->takeLogMessages(), QStringList{QStringLiteral("fresh run")});
	}

	void printDoesNotAssemblePastTheCaptureLimit()
	{
		using namespace lmms;
		constexpr qsizetype captureLimit = 1024 * 1024;
		auto* engine = ScriptEngine::instance();
		QString error;

		// Record the largest message emitted on the log surface. DirectConnection
		// runs the lambda on the emitting worker, so no event loop is needed.
		std::atomic<qsizetype> largest{0};
		const auto connection = QObject::connect(engine, &ScriptEngine::logged, engine,
			[&largest](const QString& message) {
				const qsizetype size = message.size();
				qsizetype seen = largest.load();
				while (size > seen && !largest.compare_exchange_weak(seen, size)) {}
			},
			Qt::DirectConnection);

		// Keep the large lines out of Qt's test output.
		ScriptConsole::setEnabled(false);
		const auto result = engine->runString(QStringLiteral(
			"local chunk = string.rep('x', 100000)\n"
			"local refs = {}\n"
			"for i = 1, 400 do refs[i] = chunk end\n"
			"print(table.unpack(refs))"), &error);
		ScriptConsole::setEnabled(true);
		QObject::disconnect(connection);

		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		QVERIFY2(largest.load() > 0, "the print did not reach the log surface");
		QVERIFY2(largest.load() <= captureLimit,
			qPrintable(QStringLiteral("print assembled %1 chars; limit is %2")
				.arg(static_cast<qlonglong>(largest.load()))
				.arg(static_cast<qlonglong>(captureLimit))));
	}

	// The scripting namespace and API header were renamed `zene`; both
	// pre-rename spellings must keep working, because that is the contract every
	// script written against the published alpha was written to.
	void testLegacyNamespaceAndHeaderStillRun()
	{
		using namespace lmms;
		QString error;

		const auto legacy = ScriptEngine::instance()->runString(
			"--! lmms-api 0.1\n"
			"lmms.log():info('legacy-namespace-ok ' .. lmms.ticksPerBar())\n",
			&error);
		QVERIFY2(legacy == ScriptEngine::RunResult::Ok, qPrintable(error));
		const QStringList legacyLog = ScriptEngine::instance()->takeLogMessages();
		QVERIFY2(legacyLog.filter("legacy-namespace-ok").size() == 1,
			qPrintable(legacyLog.join('|')));

		error.clear();
		const auto renamed = ScriptEngine::instance()->runString(
			"--! zene-api 0.1\n"
			"zene.log():info('new-namespace-ok ' .. zene.ticksPerBar())\n",
			&error);
		QVERIFY2(renamed == ScriptEngine::RunResult::Ok, qPrintable(error));
		const QStringList renamedLog = ScriptEngine::instance()->takeLogMessages();
		QVERIFY2(renamedLog.filter("new-namespace-ok").size() == 1,
			qPrintable(renamedLog.join('|')));
	}

	// --- G2: Transport/Song + Pattern/Note bound; example 1 on a real project ---

	void testCreatePatternScript()
	{
		using namespace lmms;
		auto* song = Engine::getSong();
		auto* store = Engine::patternStore();
		auto* engine = ScriptEngine::instance();

		QCOMPARE(store->tracks().size(), std::size_t(0));
		QCOMPARE(song->countTracks(Track::Type::Pattern), 0);

		QString error;
		const auto result = engine->runFile(
			QStringLiteral(LUA_SCRIPT_DIR) + "/create-pattern.lua", &error);
		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		engine->processCommands();

		QCOMPARE(store->tracks().size(), std::size_t(1));
		QCOMPARE(song->countTracks(Track::Type::Pattern), 1);
		QCOMPARE(store->numOfPatterns(), 1);

		auto* clip = dynamic_cast<MidiClip*>(store->tracks()[0]->getClip(0));
		QVERIFY2(clip != nullptr, "pattern 0 has no MidiClip on track 0");
		QCOMPARE(clip->name(), QStringLiteral("Hi-Hat 16"));
		QCOMPARE(int(clip->notes().size()), 16);

		const int step = TimePos::ticksPerBar() / 16;
		for (int i = 0; i < 16; ++i)
		{
			const Note* note = clip->notes()[i];
			QCOMPARE(note->key(), 42);
			QCOMPARE(note->pos().getTicks(), i * step);
			QCOMPARE(note->length().getTicks(), step / 2);
			QCOMPARE(int(note->getVolume()), i % 4 == 0 ? 112 : 72);
		}
	}

	void testCreatePatternUndo()
	{
		using namespace lmms;
		auto* store = Engine::patternStore();
		auto* engine = ScriptEngine::instance();

		QString error;
		QVERIFY2(engine->runFile(QStringLiteral(LUA_SCRIPT_DIR) + "/create-pattern.lua",
			&error) == ScriptEngine::RunResult::Ok, qPrintable(error));
		engine->processCommands();

		auto* clip = dynamic_cast<MidiClip*>(store->tracks()[0]->getClip(0));
		QVERIFY(clip != nullptr);
		QCOMPARE(int(clip->notes().size()), 16);

		Engine::projectJournal()->undo();
		QCOMPARE(int(clip->notes().size()), 0);
	}

	// --- G4: example 2 and 3 (spec section 7) ---

	void testGenerativeBassScript()
	{
		using namespace lmms;
		auto* store = Engine::patternStore();
		auto* engine = ScriptEngine::instance();

		QString error;
		QVERIFY2(engine->runFile(QStringLiteral(LUA_SCRIPT_DIR) + "/generative-bass.lua",
			&error) == ScriptEngine::RunResult::Ok, qPrintable(error));
		engine->processCommands();

		auto* clip = dynamic_cast<MidiClip*>(store->tracks()[0]->getClip(0));
		QVERIFY(clip != nullptr);
		QCOMPARE(int(clip->notes().size()), 8 * 16);
		for (const Note* note : clip->notes())
		{
			QVERIFY(note->key() >= 36);
			QVERIFY(note->key() <= 36 + 10 + 12);
		}
	}

	void testMidiRouterScript()
	{
		using namespace lmms;
		auto* store = Engine::patternStore();
		auto* engine = ScriptEngine::instance();

		// Simulate the polled MIDI-in buffer: two note-ons plus a note-off
		// that the script must ignore.
		engine->pushMidiInEvent(0, 60, 100, true);
		engine->pushMidiInEvent(0, 64, 90, true);
		engine->pushMidiInEvent(0, 64, 0, false);

		QString error;
		QVERIFY2(engine->runFile(QStringLiteral(LUA_SCRIPT_DIR) + "/midi-router.lua",
			&error) == ScriptEngine::RunResult::Ok, qPrintable(error));
		engine->processCommands();

		QCOMPARE(engine->midiInPending(), 0);

		auto* clip = dynamic_cast<MidiClip*>(store->tracks()[1]->getClip(0));
		QVERIFY2(clip != nullptr, "transposed clip missing on the destination track");
		QCOMPARE(int(clip->notes().size()), 2);
		QCOMPARE(clip->notes()[0]->key(), 67);   // 60 + 7
		QCOMPARE(clip->notes()[1]->key(), 71);   // 64 + 7

		const QStringList log = engine->takeLogMessages();
		QVERIFY2(log.filter("routed 2 note(s)").size() == 1, qPrintable(log.join('|')));
		QVERIFY2(log.filter("MIDI out: note-on ch0 key67 vel100").size() == 1,
			qPrintable(log.join('|')));
	}

	// --- G3: sandbox ---

	void testSandboxStdlibRemoved()
	{
		using namespace lmms;
		const QString source = QStringLiteral(R"(
assert(os == nil, "os leaked")
assert(io == nil, "io leaked")
assert(require == nil, "require leaked")
assert(load == nil, "load leaked")
assert(loadstring == nil, "loadstring leaked")
assert(dofile == nil, "dofile leaked")
assert(package == nil, "package leaked")
assert(debug ~= nil, "restricted debug table expected")
assert(type(debug.sethook) == "function", "debug.sethook expected")
assert(string ~= nil and table ~= nil and math ~= nil, "safe stdlib missing")
)");
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(source, &error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
	}

	void testSandboxHookCannotRaiseBudget()
	{
		using namespace lmms;
		// The restricted debug.sethook may only lower the budget.
		QString error;
		QCOMPARE(int(ScriptEngine::instance()->runString(
			QStringLiteral("debug.sethook(1000000)"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QCOMPARE(ScriptEngine::instance()->instructionBudget(), quint64(5000000));
	}

	void testSandboxInstructionBudget()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->setInstructionBudget(200000);

		QElapsedTimer timer;
		timer.start();
		QString error;
		const auto result = engine->runString(QStringLiteral("while true do end"), &error);
		const qint64 elapsed = timer.elapsed();

		QCOMPARE(int(result), int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains("instruction budget exceeded"), qPrintable(error));
		QVERIFY2(elapsed < 10000, qPrintable(QStringLiteral("took %1 ms").arg(elapsed)));
		qInfo() << "runaway script halted after" << elapsed << "ms:" << error;

		// The engine must still be usable afterwards (no stall, no deadlock).
		QString secondError;
		QCOMPARE(int(engine->runString(QStringLiteral("print('still alive')"), &secondError)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(engine->takeLogMessages().contains("still alive"), "engine stalled");

		engine->setInstructionBudget(5000000);
	}

	void testSandboxFileAccess()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir project;
		QVERIFY(project.isValid());
		engine->setProjectDir(project.path());

		// In-project write + read must work.
		QString error;
		QCOMPARE(int(engine->runString(QStringLiteral(
			"lmms.projectFile():write('note.txt', 'hello sandbox')\n"
			"assert(lmms.projectFile():read('note.txt') == 'hello sandbox')"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));

		// Escaping the project directory must be rejected.
		error.clear();
		QCOMPARE(int(engine->runString(
			QStringLiteral("lmms.projectFile():read('/etc/passwd')"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains("escapes the project directory"), qPrintable(error));
		qInfo().noquote() << "out-of-project read rejected:" << error;

		error.clear();
		QCOMPARE(int(engine->runString(
			QStringLiteral("lmms.projectFile():write('../../escape.txt', 'x')"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains("escapes the project directory"), qPrintable(error));

		error.clear();
		QCOMPARE(int(engine->runString(
			QStringLiteral("lmms.projectFile():read('../../etc/passwd')"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains("escapes the project directory"), qPrintable(error));

		QVERIFY(!QFile::exists(QDir(project.path()).absoluteFilePath("../escape.txt")));
	}

	//! A DANGLING symlink is not an escape the ancestor walk may step over: its
	//! target does not exist yet, so QFileInfo::exists() is false for it, the
	//! walk climbs to the in-project parent and the write that follows the link
	//! creates a file OUTSIDE the project. The link is inspected as a link, not
	//! only as a path that exists.
	void testSandboxRejectsADanglingSymlinkEscape()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir project;
		QTemporaryDir outside;
		QVERIFY(project.isValid());
		QVERIFY(outside.isValid());
		engine->setProjectDir(project.path());

		const QString target = QDir(outside.path()).absoluteFilePath(QStringLiteral("planted.txt"));
		const QFileInfo targetInfo(target);
		QVERIFY(!targetInfo.exists());

		// escape -> <outside>/planted.txt, which does not exist: a dangling link.
		const QString link = QDir(project.path()).absoluteFilePath(QStringLiteral("escape"));
		QVERIFY2(QFile::link(target, link), "could not create the test symlink");

		QString error;
		QCOMPARE(int(engine->runString(
			QStringLiteral("lmms.projectFile():write('escape', 'planted')"), &error)),
			int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains("escapes the project directory"), qPrintable(error));
		QVERIFY2(!QFile::exists(target),
			"the write followed a dangling symlink and created a file outside the project");
		qInfo().noquote() << "dangling-symlink write rejected:" << error;

		// The tightening must not refuse a link that stays INSIDE the project:
		// an in-project symlink is a legitimate way to name a file.
		const QString inside = QDir(project.path()).absoluteFilePath(QStringLiteral("real.txt"));
		{
			QFile file(inside);
			QVERIFY(file.open(QIODevice::WriteOnly));
			file.write("in project");
		}
		QVERIFY(QFile::link(inside, QDir(project.path()).absoluteFilePath(QStringLiteral("alias.txt"))));
		error.clear();
		QCOMPARE(int(engine->runString(
			QStringLiteral("assert(lmms.projectFile():read('alias.txt') == 'in project')"), &error)),
			int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
	}

	void testWorkerThreadNotAudioThread()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QVERIFY(engine->workerThread() != nullptr);
		QCOMPARE(engine->workerThread()->objectName(), QStringLiteral("zene-lua-script-worker"));
		QVERIFY2(engine->workerThread() != QThread::currentThread(),
			"scripts must not run on the calling (UI/audio) thread");
		QVERIFY2(engine->workerThread() != Engine::audioEngine()->thread(),
			"scripts must never run on the audio thread");
	}

	// --- G3: engine state is only mutated by the apply side ---

	void testApplyRunsOnApplySideThread()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		// Regression: read-side flushes used to apply commands on the worker
		// thread, so Track::create() ran on the wrong thread (Qt warned about
		// children in a different thread). Engine state must only ever be
		// mutated by the apply side (spec section 4 / section 10).
		QString error;
		QVERIFY2(engine->runFile(QStringLiteral(LUA_SCRIPT_DIR) + "/create-pattern.lua",
			&error) == ScriptEngine::RunResult::Ok, qPrintable(error));

		QVERIFY2(engine->lastApplyThread() != nullptr, "no command was applied");
		QCOMPARE(engine->lastApplyThread(), QThread::currentThread());
		QVERIFY2(engine->lastApplyThread() != engine->workerThread(),
			"engine state must never be mutated on the script worker thread");
	}

	// --- G4: Instrument binding (spec section 3) ---

	void testInstrumentParameterReadWrite()
	{
		using namespace lmms;

		// This slot loads the real tripleoscillator module through the normal
		// InstrumentTrack path. On Windows no test host can do that (an MSVC
		// module's import descriptor names zene.exe - see the note on
		// testHostCanLoadPluginModules()), so skip here - and only here - so
		// the rest of this file keeps running on Windows.
		if (!testHostCanLoadPluginModules())
		{
			QSKIP("this slot loads the tripleoscillator module through the normal host path, "
				"and a Windows test host cannot load plugin modules: plugin modules link the "
				"zene executable, so on Windows their import descriptor names zene.exe and a "
				"test host cannot satisfy it; the product loads them inside zene.exe where "
				"that resolves by construction (CI msvc-x64: QLibrary::load -> "
				"ERROR_MOD_NOT_FOUND, 126)");
		}

		auto* engine = ScriptEngine::instance();

		// A real plugin, loaded through the normal InstrumentTrack path. The
		// test binary exports its symbols and knows the build-tree plugin dir
		// (tests/CMakeLists.txt), so plugin modules resolve core symbols the
		// same way they do inside the zene executable - on ELF platforms. On
		// Windows this cannot work at all, hence the skip above.
		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::patternStore()));
		QVERIFY2(track != nullptr, "could not create an instrument track");
		Instrument* instrument = track->loadInstrument("tripleoscillator");
		QVERIFY(instrument != nullptr);
		QCOMPARE(instrument->displayName(), QStringLiteral("TripleOscillator"));

		const int count = instrument->parameterCount();
		QVERIFY2(count > 0, "instrument exposes no named parameters");
		QVERIFY2(!instrument->parameterName(0).isEmpty(), "parameter 0 has no name");
		qInfo() << "C++ side: instrument" << instrument->displayName()
			<< "parameterCount" << count << "parameterName(0)"
			<< instrument->parameterName(0);

		AutomatableModel* model = instrument->parameterModel(0);
		QVERIFY2(model != nullptr, "parameter 0 has no model");
		const float minimum = model->minValue<float>();
		const float maximum = model->maxValue<float>();
		const float before = model->value<float>();
		QVERIFY2(maximum > minimum, "parameter has no usable range");

		// Pick a target inside the range that differs from the current value.
		float target = 40.0f;
		if (target < minimum || target > maximum
			|| qFuzzyCompare(target + 1.0f, before + 1.0f))
		{
			target = (before + maximum) / 2.0f;
		}
		QVERIFY2(!qFuzzyCompare(target + 1.0f, before + 1.0f),
			"target value must differ from the current value");
		qInfo().noquote() << QString("C++ side: %1 = %2 (range %3..%4), target %5")
			.arg(instrument->parameterName(0))
			.arg(double(before), 0, 'f', 4)
			.arg(double(minimum), 0, 'f', 4)
			.arg(double(maximum), 0, 'f', 4)
			.arg(double(target), 0, 'f', 4);

		// Read AND write the same parameter from Lua. Every assert runs inside
		// the script, so a wrong read or a lost write fails the run itself.
		const QString source = QStringLiteral(R"(
local track = lmms.song():patternStore():track(0)
local instrument = track:asInstrumentTrack():instrument()
assert(instrument:isValid(), 'instrument wrapper invalid')
assert(instrument:name() == 'TripleOscillator', 'unexpected instrument: ' .. instrument:name())
local count = instrument:parameterCount()
assert(count > 0, 'instrument exposes no parameters')
local model = instrument:parameterModel(%1)
assert(model:isValid(), 'parameter model invalid')
local read = model:value()
assert(math.abs(read - %3) < 0.0001, string.format('read %.4f, expected %.4f', read, %3))
lmms.log():info(string.format('read  %s (%s) = %.4f range %.4f..%.4f',
    model:name(), model:type(), read, model:minValue(), model:maxValue()))
model:setValue(%2)
local written = model:value()
assert(math.abs(written - %2) < 0.0001, string.format('read-back %.4f, expected %.4f', written, %2))
lmms.log():info(string.format('wrote %s = %.4f', model:name(), written))
lmms.log():info(string.format('parameterCount=%d parameterName(0)=%s',
    count, instrument:parameterName(0)))
)").arg(0)
		.arg(QString::number(double(target), 'f', 4))
		.arg(QString::number(double(before), 'f', 4));

		QString error;
		const auto result = engine->runString(source, &error, QStringLiteral("=(instrument)"));
		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		engine->processCommands();

		const QStringList log = engine->takeLogMessages();
		for (const QString& line : log) { qInfo().noquote() << "lua:" << line; }
		QVERIFY2(log.filter("parameterCount=").size() == 1, qPrintable(log.join('|')));

		// The C++ side observes the Lua write: the model really changed.
		const float after = model->value<float>();
		qInfo() << "C++ side: value after Lua write" << double(after);
		QVERIFY2(std::fabs(after - target) < 1e-3f,
			qPrintable(QString("model value %1 != target %2")
				.arg(double(after)).arg(double(target))));
	}

	void testModelWritesAreQueuedNotDirect()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::patternStore()));
		QVERIFY(track != nullptr);
		const int before = track->getVolume();

		// With autoApply off nothing drains the queue, so the write must stay
		// pending: proof the worker thread never touches the model directly
		// (spec section 4 / section 7 item 5).
		engine->setAutoApply(false);
		QString error;
		const auto result = engine->runString(QStringLiteral(R"(
local track = lmms.song():patternStore():track(0)
local model = track:volumeModel()
model:setValue(42)
lmms.log():info('queued a model write')
)"), &error, QStringLiteral("=(queue)"));
		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));

		qInfo() << "pending commands after script:" << engine->pendingCommandCount()
			<< "track volume:" << track->getVolume();
		QVERIFY2(engine->pendingCommandCount() > 0, "model write must be queued");
		QCOMPARE(track->getVolume(), before);

		engine->processCommands();
		qInfo() << "track volume after apply:" << track->getVolume();
		QCOMPARE(track->getVolume(), 42);
		engine->setAutoApply(true);
	}

	// --- command queue ---

	/*! Cluster new-p12-246: processCommands() must report the number of
	 *  commands drain() actually applied, not a before/after pending()
	 *  delta. When the producer enqueues while the apply side drains, the
	 *  depth difference undercounts: pending() before the drain misses the
	 *  commands added during it.
	 *
	 *  Deterministic seam, no threads or sleeps: the first command renames
	 *  a track, and Track::setName() emits nameChanged() while that command
	 *  is being applied. A one-shot slot connected to nameChanged()
	 *  enqueues one more command - the same interleaving as a script worker
	 *  pushing while the apply side drains, but replayed synchronously on
	 *  this thread. drain() keeps consuming until the queue is empty, so
	 *  BOTH commands are applied by this one processCommands() call: the
	 *  correct report is 2. The old depth-delta report is before(1) -
	 *  after(0) = 1, silently swallowing the second command - it was
	 *  applied, but neither the return value nor commandsApplied says so. */
	void testProcessCommandsCountsCommandsAppliedWhileDraining()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->setAutoApply(false);
		engine->processCommands(); // start from an empty queue
		QCOMPARE(engine->pendingCommandCount(), 0);

		auto* track = dynamic_cast<InstrumentTrack*>(
			Track::create(Track::Type::Instrument, Engine::patternStore()));
		QVERIFY(track != nullptr);

		// Producer-during-drain, replayed synchronously: when the first
		// command's rename is applied, enqueue one more command.
		bool enqueuedDuringDrain = false;
		QObject::connect(track, &Track::nameChanged, engine,
			[engine, &enqueuedDuringDrain]() {
				if (!enqueuedDuringDrain)
				{
					enqueuedDuringDrain = true;
					ScriptCommand extra;
					extra.type = ScriptCommand::Type::AddCheckPoint;
					extra.object0 = nullptr;
					engine->enqueue(extra);
				}
			});

		ScriptCommand rename;
		rename.type = ScriptCommand::Type::SetTrackName;
		setCommandTarget(rename, track);
		QVERIFY(setCommandText(rename, QStringLiteral("drained")));
		QVERIFY(engine->enqueue(rename));
		QCOMPARE(engine->pendingCommandCount(), 1);

		QSignalSpy appliedSpy(engine, &ScriptEngine::commandsApplied);
		QCOMPARE(engine->processCommands(), 2);
		QCOMPARE(appliedSpy.count(), 1);
		QCOMPARE(appliedSpy.at(0).at(0).toInt(), 2);
		QCOMPARE(engine->pendingCommandCount(), 0);
		QCOMPARE(track->name(), QStringLiteral("drained"));
		engine->setAutoApply(true);
	}

	/*! The quiet paths of the same contract: an empty queue applies
	 *  nothing and says nothing, and a plain drain reports exactly the
	 *  commands it took. */
	void testProcessCommandsOnAnEmptyQueueReportsZero()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->setAutoApply(false);
		engine->processCommands();
		QCOMPARE(engine->pendingCommandCount(), 0);

		QSignalSpy appliedSpy(engine, &ScriptEngine::commandsApplied);
		QCOMPARE(engine->processCommands(), 0);
		QCOMPARE(appliedSpy.count(), 0);

		ScriptCommand noOp;
		noOp.type = ScriptCommand::Type::AddCheckPoint;
		noOp.object0 = nullptr;
		QVERIFY(engine->enqueue(noOp));
		QVERIFY(engine->enqueue(noOp));
		QCOMPARE(engine->pendingCommandCount(), 2);
		QCOMPARE(engine->processCommands(), 2);
		QCOMPARE(appliedSpy.count(), 1);
		QCOMPARE(appliedSpy.at(0).at(0).toInt(), 2);
		QCOMPARE(engine->pendingCommandCount(), 0);
		engine->setAutoApply(true);
	}

	void testCommandQueueOverflowDropsWithoutBlocking()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		engine->setAutoApply(false);

		// Flood the queue: every addNote becomes one command. With autoApply
		// off nothing drains it, so overflow must be counted, not fatal.
		QString error;
		const auto result = engine->runString(QStringLiteral(R"(
local clip = lmms.song():patternStore():addPattern()
for i = 1, 20000 do clip:addNoteAt(60, i, 10, 100) end
)"), &error, QStringLiteral("=(flood)"));
		QVERIFY2(result == ScriptEngine::RunResult::Ok, qPrintable(error));
		QVERIFY2(engine->droppedCommandCount() > 0,
			"expected the bounded SPSC queue to drop commands instead of blocking");
		qInfo() << "dropped commands:" << engine->droppedCommandCount()
			<< "pending:" << engine->pendingCommandCount();

		engine->processCommands();
		engine->setAutoApply(true);
	}

	//! A script FILE is read into the host's memory before Lua ever sees it,
	//! and those copies sit OUTSIDE the Lua memory budget: a huge file could
	//! make the host allocate far past the budget before Lua refused the
	//! script. The file is therefore refused on its size, before it is read.
	void testScriptFileAboveTheSourceLimitIsRefused()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		const QString header = QStringLiteral("--! zene-api %1.%2\n")
				.arg(ZENE_LUA_API_VERSION_MAJOR).arg(ZENE_LUA_API_VERSION_MINOR);

		// One byte above the hard limit. The body is padding, and the header
		// is a VALID one: the refusal must be about the size, not about the
		// version or about the syntax.
		const QString hugePath = QDir(dir.path()).absoluteFilePath(QStringLiteral("huge.lua"));
		{
			QFile file(hugePath);
			QVERIFY(file.open(QIODevice::WriteOnly));
			file.write(header.toUtf8());
			file.resize(static_cast<qint64>(MaxScriptSourceBytes) + 1);
		}
		QString error;
		const auto refused = engine->runFile(hugePath, &error);
		QCOMPARE(int(refused), int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("too large")), qPrintable(error));
		qInfo().noquote() << "oversized script refused:" << error;

		// Source length and the Lua allocator budget measure different things:
		// comments are read and parsed but do not occupy the Lua state. A source
		// larger than the budget must still run when its script state fits.
		const QString largeCommentPath =
			QDir(dir.path()).absoluteFilePath(QStringLiteral("large-comment.lua"));
		{
			QFile file(largeCommentPath);
			QVERIFY(file.open(QIODevice::WriteOnly));
			file.write(header.toUtf8());
			file.write("--");
			file.write(QByteArray(2 * 1024 * 1024, 'x'));
			file.write("\nprint('large comment script ran')\n");
		}
		engine->setMemoryBudget(1024 * 1024);
		QString largeCommentError;
		const auto largeComment = engine->runFile(largeCommentPath, &largeCommentError);
		engine->setMemoryBudget(ScriptEngine::DefaultMemoryBudgetBytes);
		qInfo().noquote() << "large comment script result:" << largeCommentError;
		QCOMPARE(int(largeComment), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(largeCommentError.isEmpty(), qPrintable(largeCommentError));

		// A script inside the limit still runs: the limit must not touch the
		// ordinary case.
		const QString okPath = QDir(dir.path()).absoluteFilePath(QStringLiteral("small.lua"));
		{
			QFile file(okPath);
			QVERIFY(file.open(QIODevice::WriteOnly));
			file.write((header + QStringLiteral("print('small script ran')\n")).toUtf8());
		}
		QString okError;
		QCOMPARE(int(engine->runFile(okPath, &okError)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(okError.isEmpty(), qPrintable(okError));
	}

	//! A script FILE whose read FAILS must be refused, not run as a short
	//! script: a read error returns the bytes delivered so far, which are only
	//! a PREFIX, so running them reports a successful run while silently
	//! skipping the rest. /proc/self/mem opens and fails every read with EIO -
	//! the shape a filesystem or network share produces mid-read - and its name
	//! is unrelated to the script, so the refusal can only come from the read's
	//! error state. The case is left out where that device does not exist.
	void testScriptFileWithReadErrorIsRefused()
	{
		using namespace lmms;
		const QString unreadablePath = QStringLiteral("/proc/self/mem");
		if (!QFileInfo::exists(unreadablePath))
		{
			qInfo().noquote() << "no" << unreadablePath << "on this platform: case left out";
			return;
		}
		auto* engine = ScriptEngine::instance();
		QString error;
		const auto result = engine->runFile(unreadablePath, &error);
		qInfo().noquote() << "unreadable script result:" << int(result) << error;
		QCOMPARE(int(result), int(ScriptEngine::RunResult::ScriptError));
		QVERIFY2(error.contains(QStringLiteral("cannot read")), qPrintable(error));
		// Nothing of the file reached Lua: the refusal happens before the
		// worker is asked, so no script ran and no log line was produced.
		QVERIFY2(engine->takeLogMessages().isEmpty(), "a failed read must not reach Lua");
	}

	//! The other half of the same contract: when the read DOES reach the end of
	//! the file, the whole script runs - the tail after the first complete
	//! statement is not skipped. This is the "valid prefix" control for the
	//! refusal above: the same header and first statement, followed by more
	//! script, must both run.
	void testScriptFileSourceIsReadToTheEnd()
	{
		using namespace lmms;
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = QDir(dir.path()).absoluteFilePath(QStringLiteral("whole.lua"));
		{
			QFile file(path);
			QVERIFY(file.open(QIODevice::WriteOnly));
			file.write(QStringLiteral("--! zene-api %1.%2\n"
					"print('prefix ran')\n"
					"print('tail ran')\n")
					.arg(ZENE_LUA_API_VERSION_MAJOR).arg(ZENE_LUA_API_VERSION_MINOR).toUtf8());
		}
		auto* engine = ScriptEngine::instance();
		QString error;
		QCOMPARE(int(engine->runFile(path, &error)), int(ScriptEngine::RunResult::Ok));
		QVERIFY2(error.isEmpty(), qPrintable(error));
		const QString logs = engine->takeLogMessages().join(QLatin1Char('\n'));
		qInfo().noquote() << "whole script logs:" << logs;
		QVERIFY2(logs.contains(QStringLiteral("prefix ran")), qPrintable(logs));
		QVERIFY2(logs.contains(QStringLiteral("tail ran")), qPrintable(logs));
	}

	//! The MIDI-in buffer is a fixed-size ring: when it is full the write is
	//! REFUSED, and a refused event is a LOST event - a dropped note-off
	//! leaves a note sounding. The policy stays non-blocking, but the loss is
	//! counted and the count is readable.
	void testMidiInOverflowIsCounted()
	{
		using namespace lmms;
		auto* engine = ScriptEngine::instance();

		// Drain what an earlier test left behind, so the count below is about
		// this test's own events.
		ScriptMidiEvent drained;
		while (engine->popMidiInEvent(&drained)) { }

		const quint64 droppedBefore = engine->droppedMidiInEventCount();
		constexpr int EventCount = 2000;
		for (int i = 0; i < EventCount; ++i)
		{
			engine->pushMidiInEvent(0, 36 + (i % 60), 100, true);
		}

		const int pending = engine->midiInPending();
		const quint64 dropped = engine->droppedMidiInEventCount() - droppedBefore;
		qInfo() << "midi-in pending:" << pending << "dropped:" << dropped;
		QVERIFY2(pending > 0, "the ring buffer took nothing at all");
		QVERIFY2(dropped > 0, "the overflow was not counted");
		QCOMPARE(dropped, static_cast<quint64>(EventCount - pending));

		// The events that did fit are the FIRST ones: the ring drops the new
		// events, it does not overwrite the old ones (an overwritten note-off
		// would silence a note that should sound).
		ScriptMidiEvent event;
		QVERIFY(engine->popMidiInEvent(&event));
		QCOMPARE(event.channel, 0);
		QCOMPARE(event.key, 36);
	}
};

QTEST_GUILESS_MAIN(ScriptEngineTest)
#include "ScriptEngineTest.moc"
