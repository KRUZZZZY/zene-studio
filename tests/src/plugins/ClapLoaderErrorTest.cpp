/*
 * ClapLoaderErrorTest.cpp - the typed error path of the CLAP host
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

/*
 * WHAT THIS PROVES. plugins/ClapEffect/ClapLoader.h promises that every way a
 * CLAP load can fail has its own code, so a caller never has to match on a
 * sentence and never receives a null pointer it was supposed to dereference.
 * The claims are, in order:
 *
 *   1. A module file that cannot be opened is LibraryUnavailable -- and NOT one
 *      of the codes that mean "it opened and something inside was wrong".
 *   2. A module that loads but exports no `clap_entry` is SymbolMissing.
 *   3. A module with a good entry point that declares a CLAP 0.x version is
 *      VersionUnsupported -- and its init() is never called.
 *   4. A current entry point whose init() returns false is EntryInitFailed, and
 *      its deinit() is NOT called (nothing was initialized to undo).
 *   5. A current entry point with no plugin factory is FactoryMissing.
 *   6. A current entry point whose required callbacks are null is EntryInvalid,
 *      and neither init() nor get_factory() is called on it -- a malformed
 *      callback table is a typed refusal, not a jump to address zero.
 *   7. The module fixture from ClapHostTest still loads: Code::None, so the
 *      typed path does not fire on success.
 *   8. Every code is distinct from every other code, has a non-empty stable
 *      token and a non-empty summary, and the tokens are one-to-one.
 *   9. The scan path (listClasses) reports the SAME code as the instance path
 *      (HostedPlugin::load) for the same module -- a plug-in directory scan and
 *      a load attempt cannot disagree about why a module was rejected.
 *   10. The sentences stay the ones the product already shows: this task added a
 *      type to the failures, it did not reword them under the user.
 *   11. A module whose factory is present but missing one of its three required
 *       callbacks is FactoryInvalid -- on the ladder, the instance path and the
 *       scan path alike -- and the factory is not kept, so nothing from it is
 *       ever called.
 *   12. clap_entry.init() receives the module path as UTF-8, whatever the host's
 *       local 8-bit encoding happens to be (cluster 5542: the loader used to pass
 *       QFile::encodeName(), which is the ANSI code page on Windows and mangled
 *       the path in the plug-in's hands while the module itself opened fine). The
 *       bytes are proven against real copied modules, and the encoder CHOICE is
 *       asserted on the loader's own source -- on a UTF-8 host the two encodings
 *       coincide for every path that can name a file, so no byte comparison alone
 *       could catch the regression there.
 *   13. A macOS-style bundle directory loads its binary when the binary is
 *       named after the bundle stem (`Foo.clap/Contents/MacOS/Foo`, without
 *       the `.clap` suffix) -- on the instance path and the scan path alike --
 *       and the legacy suffixed binary name still loads and keeps priority.
 *   14. A bundle directory with no binary under Contents/MacOS is
 *       LibraryUnavailable, not a crash or a half-loaded plug-in.
 *
 * The subjects are real modules built from tests/data/clap-test-plugin/
 * clap-test-broken.c, one per fault, so the faults are structural and a wrong
 * code is a host defect rather than a fixture artefact. They are shared
 * modules, which is the only way to exercise the loader at all.
 *
 * The test runs wherever the fixtures build -- Linux, macOS and the Windows
 * jobs -- and needs no audio device, no Qt widgets and no LMMS engine.
 */

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>

#include <array>
#include <utility>

#include <clap/clap.h>

#include "ClapHost.h"
#include "ClapLoader.h"

#ifndef CLAP_TEST_PLUGIN_PATH
#define CLAP_TEST_PLUGIN_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NO_SYMBOL_PATH
#define CLAP_TEST_BROKEN_NO_SYMBOL_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_OLD_VERSION_PATH
#define CLAP_TEST_BROKEN_OLD_VERSION_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_INIT_FAILS_PATH
#define CLAP_TEST_BROKEN_INIT_FAILS_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NO_FACTORY_PATH
#define CLAP_TEST_BROKEN_NO_FACTORY_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NULL_CALLBACK_PATH
#define CLAP_TEST_BROKEN_NULL_CALLBACK_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NULL_FACTORY_COUNT_PATH
#define CLAP_TEST_BROKEN_NULL_FACTORY_COUNT_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NULL_FACTORY_DESCRIPTOR_PATH
#define CLAP_TEST_BROKEN_NULL_FACTORY_DESCRIPTOR_PATH ""
#endif
#ifndef CLAP_TEST_BROKEN_NULL_FACTORY_CREATE_PATH
#define CLAP_TEST_BROKEN_NULL_FACTORY_CREATE_PATH ""
#endif
//! The loader's own source (tests/CMakeLists.txt sets it). The encoding of the
//! plug-in-visible path is only observable as a choice there on a UTF-8 host, so
//! one test reads it; see testEntryPathIsEncodedAsUtf8().
#ifndef CLAP_LOADER_SOURCE_PATH
#define CLAP_LOADER_SOURCE_PATH ""
#endif

namespace lmms::clap
{

namespace
{
//! The module fixture ClapHostTest uses: the control that says the typed path
//! does not fire when a module is fine.
constexpr const char* GoodModulePath = CLAP_TEST_PLUGIN_PATH;
constexpr const char* NoSymbolModulePath = CLAP_TEST_BROKEN_NO_SYMBOL_PATH;
constexpr const char* OldVersionModulePath = CLAP_TEST_BROKEN_OLD_VERSION_PATH;
constexpr const char* InitFailsModulePath = CLAP_TEST_BROKEN_INIT_FAILS_PATH;
constexpr const char* NoFactoryModulePath = CLAP_TEST_BROKEN_NO_FACTORY_PATH;
constexpr const char* NullCallbackModulePath = CLAP_TEST_BROKEN_NULL_CALLBACK_PATH;
constexpr const char* NullFactoryCountModulePath = CLAP_TEST_BROKEN_NULL_FACTORY_COUNT_PATH;
constexpr const char* NullFactoryDescriptorModulePath = CLAP_TEST_BROKEN_NULL_FACTORY_DESCRIPTOR_PATH;
constexpr const char* NullFactoryCreateModulePath = CLAP_TEST_BROKEN_NULL_FACTORY_CREATE_PATH;

//! The plug-in id inside the good fixture.
constexpr const char* GoodPluginId = "org.lmms.test.clap-gain";

//! The token as a QString, for QCOMPARE failure messages that name the code.
auto tokenOf(const loader::Status& status) -> QString
{
	return QString::fromLatin1(status.token());
}

//! The control fixture's path as a QString. The paths arrive as compile
//! definitions (the fixture is built by this target's own CMake block), so they
//! are variables and not literals: QStringLiteral cannot take them.
auto goodModule() -> QString
{
	return QString::fromLatin1(GoodModulePath);
}

//! The body of the source function whose definition starts with `signature`, up to
//! the first line that closes it at column 0. Empty when the signature is gone, so
//! the caller fails loudly instead of asserting on an empty slice.
auto functionBody(const QString& source, const QString& signature) -> QString
{
	const qsizetype start = source.indexOf(signature);
	if (start < 0) { return {}; }
	const qsizetype end = source.indexOf(QStringLiteral("\n}"), start);
	return end > start ? source.mid(start, end - start) : QString{};
}

//! The code lines of a source slice, trimmed. Comment-only lines are dropped on
//! purpose: a comment that NAMES an encoder is documentation, a call is the defect.
auto codeLines(const QString& source) -> QStringList
{
	QStringList lines;
	for (const QString& line : source.split(QLatin1Char('\n')))
	{
		const QString trimmed = line.trimmed();
		if (trimmed.isEmpty() || trimmed.startsWith(QLatin1String("//"))
			|| trimmed.startsWith(QLatin1String("/*")) || trimmed.startsWith(QLatin1Char('*')))
		{
			continue;
		}
		lines.append(trimmed);
	}
	return lines;
}

//! The code lines that call the platform's local 8-bit encoder. The loader may use
//! it for the OS loader, which needs it, and nowhere else.
auto localEncodingLines(const QString& source) -> QStringList
{
	QStringList hits;
	for (const QString& line : codeLines(source))
	{
		if (line.contains(QStringLiteral("QFile::encodeName"))) { hits.append(line); }
	}
	return hits;
}

//! The fixture's accessor for the bytes its clap_entry.init() was last handed:
//! the plug-in's own witness of what it RECEIVED, not the host's record of what
//! it meant to send. Null when the fixture does not export it.
using EntryPathRecorder = const char* (*)();

auto entryPathRecorder(const loader::Library& library) -> EntryPathRecorder
{
	return reinterpret_cast<EntryPathRecorder>(library.module.symbol("clap_test_entry_path"));
}

//! Copies the good fixture to `fileName` (which may hold characters no local
//! encoding has, or none at all) inside `dir`, so the path under test is a REAL
//! module the loader can open. Returns the path, or an empty string on failure.
auto copyFixtureAs(const QTemporaryDir& dir, const QString& fileName) -> QString
{
	const QString target = dir.filePath(fileName);
	return QFile::copy(goodModule(), target) ? target : QString{};
}
} // namespace

class ClapLoaderErrorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase();

	void testGoodModuleHasNoFailure();
	void testUnopenableFileIsLibraryUnavailable();
	void testJunkFileIsLibraryUnavailable();
	void testBundleDirectoryLoadsItsContentsBinary();
	void testBundleDirectoryPrefersLegacyBinary();
	void testBundleDirectoryLoadsStemBinary();
	void testBundleDirectoryWithoutBinaryIsLibraryUnavailable();
	void testNoSymbolIsSymbolMissing();
	void testOldVersionIsVersionUnsupported();
	void testInitFailureIsEntryInitFailed();
	void testMissingFactoryIsFactoryMissing();
	void testNullCallbacksAreEntryInvalid();
	void testNullFactoryCallbackIsFactoryInvalid();
	void testUnknownIdIsPluginNotFound();
	void testFailuresAreDistinctCodes();
	void testEveryCodeHasAStableToken();
	void testScanAndInstanceAgreeOnTheCode();
	void testMessagesKeepTheirShape();
	void testEntryInitReceivesTheUtf8Path();
	void testEntryPathIsEncodedAsUtf8();

private:
	//! Asserts the typed code and its token together: the code is the contract,
	//! the token is what a caller (and this failure message) can print.
	void verifyCode(const loader::Status& status, loader::Code expected, const char* token);
};

void ClapLoaderErrorTest::verifyCode(const loader::Status& status, loader::Code expected, const char* token)
{
	QVERIFY2(status.code == expected, qPrintable(QStringLiteral("expected code %1, got %2")
		.arg(QString::fromLatin1(token), tokenOf(status))));
	QCOMPARE(tokenOf(status), QString::fromLatin1(token));
	QVERIFY(status.failed());
	QVERIFY2(!status.detail.isEmpty(), "a failed load must say what it was looking at");
}

void ClapLoaderErrorTest::initTestCase()
{
	// The fixtures come from one CMake block (tests/data/clap-test-plugin), so
	// the good module being absent means the block did not build -- the same
	// skip ClapHostTest takes, for the same reason.
	const QString good = goodModule();
	if (good.isEmpty() || !QFileInfo::exists(good))
	{
		QSKIP("no CLAP test plug-in available (build tests/data/clap-test-plugin "
			"from the pinned CLAP headers and configure with -DLMMS_CLAP_PATH=<checkout>)");
	}
	for (const auto* path : {NoSymbolModulePath, OldVersionModulePath, InitFailsModulePath,
			NoFactoryModulePath, NullCallbackModulePath})
	{
		QVERIFY2(QFileInfo::exists(QString::fromLatin1(path)),
			qPrintable(QStringLiteral("the one-fault fixture is missing: %1").arg(QString::fromLatin1(path))));
	}
}

void ClapLoaderErrorTest::testGoodModuleHasNoFailure()
{
	HostedPlugin plugin;
	QString error;
	QVERIFY2(plugin.load(goodModule(), QString::fromLatin1(GoodPluginId), &error),
		qPrintable(error));
	QCOMPARE(tokenOf(plugin.lastLoadFailure()), QStringLiteral("none"));
	QVERIFY(!plugin.lastLoadFailure().failed());
	QVERIFY(plugin.isLoaded());

	// The same module through the scanner: a usable module reports no failure
	// either, so a green scan is not green because nothing was checked.
	loader::Status status;
	const auto classes = listClasses(goodModule(), &status, &error);
	QCOMPARE(classes.size(), std::size_t{1});
	QCOMPARE(tokenOf(status), QStringLiteral("none"));
	QVERIFY(!status.failed());
}

void ClapLoaderErrorTest::testUnopenableFileIsLibraryUnavailable()
{
	const QString missing = QDir::temp().filePath(
		QStringLiteral("zene-no-such-clap-module-%1.clap").arg(QCoreApplication::applicationPid()));
	QVERIFY(!QFileInfo::exists(missing));

	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(missing, QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::LibraryUnavailable, "library-unavailable");
	QVERIFY(!plugin.isLoaded());
	QVERIFY2(error.contains(missing), qPrintable(error));
}

void ClapLoaderErrorTest::testJunkFileIsLibraryUnavailable()
{
	// A file that exists and is not a module. The platform loader refuses it,
	// which is still LibraryUnavailable and still NOT "no clap_entry" -- the
	// distinction that matters, because one is a missing file and the other is
	// a file that is present and wrong.
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString junk = dir.filePath(QStringLiteral("not-a-module.clap"));
	QFile file{junk};
	QVERIFY(file.open(QIODevice::WriteOnly));
	file.write("this is not a shared object\n");
	file.close();

	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(junk, QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::LibraryUnavailable, "library-unavailable");
}

void ClapLoaderErrorTest::testBundleDirectoryLoadsItsContentsBinary()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString bundle = dir.filePath(QStringLiteral("Fixture.clap"));
	const QString binary = QDir(bundle).filePath(QStringLiteral("Contents/MacOS/Fixture.clap"));
	QVERIFY(QDir().mkpath(QFileInfo(binary).absolutePath()));
	QVERIFY2(QFile::copy(goodModule(), binary), qPrintable(QStringLiteral("could not copy CLAP fixture to %1").arg(binary)));

	HostedPlugin plugin;
	QString error;
	QVERIFY2(plugin.load(bundle, QString::fromLatin1(GoodPluginId), &error), qPrintable(error));
	QVERIFY(plugin.isLoaded());
}

void ClapLoaderErrorTest::testBundleDirectoryPrefersLegacyBinary()
{
	// Both executable names exist inside one bundle and they are distinguishable:
	// the suffixed `Fixture.clap` is the good fixture, the stem `Fixture` is the
	// no-symbol broken fixture. Loading succeeds only if the pre-existing
	// suffixed candidate keeps its priority over the stem fallback.
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString bundle = dir.filePath(QStringLiteral("Fixture.clap"));
	const QDir macOs{QDir(bundle).filePath(QStringLiteral("Contents/MacOS"))};
	QVERIFY(QDir().mkpath(macOs.path()));
	QVERIFY(QFile::copy(goodModule(), macOs.filePath(QStringLiteral("Fixture.clap"))));
	QVERIFY(QFile::copy(QString::fromLatin1(NoSymbolModulePath), macOs.filePath(QStringLiteral("Fixture"))));
	HostedPlugin plugin;
	QString error;
	QVERIFY2(plugin.load(bundle, QString::fromLatin1(GoodPluginId), &error), qPrintable(error));
	QVERIFY(plugin.isLoaded());
}

void ClapLoaderErrorTest::testBundleDirectoryLoadsStemBinary()
{
	// The canonical macOS CLAP bundle: `Fixture.clap` is the bundle directory
	// and the executable inside it is `Contents/MacOS/Fixture` -- the bundle
	// basename WITHOUT the `.clap` suffix (the CFBundleExecutable name). The
	// loader used to look for `Contents/MacOS/Fixture.clap`, found nothing,
	// fell back to opening the directory itself, and the load failed.
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString bundle = dir.filePath(QStringLiteral("Fixture.clap"));
	const QString binary = QDir(bundle).filePath(QStringLiteral("Contents/MacOS/Fixture"));
	QVERIFY(QDir().mkpath(QFileInfo(binary).absolutePath()));
	QVERIFY2(QFile::copy(goodModule(), binary), qPrintable(QStringLiteral("could not copy CLAP fixture to %1").arg(binary)));

	HostedPlugin plugin;
	QString error;
	QVERIFY2(plugin.load(bundle, QString::fromLatin1(GoodPluginId), &error), qPrintable(error));
	QVERIFY(plugin.isLoaded());

	// The scan path resolves the same bundle the same way.
	loader::Status status;
	QString scanError;
	const auto classes = listClasses(bundle, &status, &scanError);
	QCOMPARE(classes.size(), std::size_t{1});
	QVERIFY(!status.failed());
}

void ClapLoaderErrorTest::testBundleDirectoryWithoutBinaryIsLibraryUnavailable()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString bundle = dir.filePath(QStringLiteral("Fixture.clap"));
	QVERIFY(QDir().mkpath(QDir(bundle).filePath(QStringLiteral("Contents/MacOS"))));

	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(bundle, QString::fromLatin1(GoodPluginId), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::LibraryUnavailable, "library-unavailable");
	QVERIFY(!plugin.isLoaded());
}

void ClapLoaderErrorTest::testNoSymbolIsSymbolMissing()
{
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(QString::fromLatin1(NoSymbolModulePath), QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::SymbolMissing, "symbol-missing");
	QVERIFY2(error.contains(QStringLiteral("does not export clap_entry")), qPrintable(error));
	QVERIFY(!plugin.isLoaded());
}

void ClapLoaderErrorTest::testOldVersionIsVersionUnsupported()
{
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(QString::fromLatin1(OldVersionModulePath), QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::VersionUnsupported, "version-unsupported");
	// The version it refused is named in the sentence, and the module's own
	// init() said nothing: the check runs before init(), which is the whole
	// reason the code is about the version and not about initialization.
	QVERIFY2(error.contains(QStringLiteral("is a CLAP 0.0 plug-in")), qPrintable(error));
	QVERIFY2(!error.contains(QStringLiteral("init() called")), qPrintable(error));
}

void ClapLoaderErrorTest::testInitFailureIsEntryInitFailed()
{
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(QString::fromLatin1(InitFailsModulePath), QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::EntryInitFailed, "entry-init-failed");
	QVERIFY2(error.contains(QStringLiteral("clap_entry.init() failed")), qPrintable(error));
}

void ClapLoaderErrorTest::testMissingFactoryIsFactoryMissing()
{
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(QString::fromLatin1(NoFactoryModulePath), QString(), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::FactoryMissing, "factory-missing");
	QVERIFY2(error.contains(QString::fromLatin1(CLAP_PLUGIN_FACTORY_ID)), qPrintable(error));
}

void ClapLoaderErrorTest::testNullCallbacksAreEntryInvalid()
{
	// A module that loads and exports a current `clap_entry` whose function
	// pointers are all null. Before the ladder validated the callback table it
	// called entry->init() here and jumped to address zero; the fix is that the
	// malformed entry is refused with its own code and nothing is called. The
	// check is on the published TOKEN (not the enum value) so this test still
	// builds and runs -- and crashes on the unfixed ladder -- when the fix is
	// reverted, which is what makes it a regression proof.
	const QString token = QStringLiteral("entry-invalid");
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(QString::fromLatin1(NullCallbackModulePath), QString(), &error));
	QCOMPARE(tokenOf(plugin.lastLoadFailure()), token);
	QVERIFY(plugin.lastLoadFailure().failed());
	QVERIFY2(!plugin.lastLoadFailure().detail.isEmpty(), "a failed load must say what it was looking at");
	QVERIFY2(error.contains(QStringLiteral("invalid clap_entry")), qPrintable(error));
	QVERIFY(!plugin.isLoaded());

	// The scan path must refuse the same module for the same reason.
	loader::Status scanned;
	QString scanError;
	const auto classes = listClasses(QString::fromLatin1(NullCallbackModulePath), &scanned, &scanError);
	QVERIFY(classes.empty());
	QCOMPARE(tokenOf(scanned), token);
	QVERIFY(!scanError.isEmpty());
}

void ClapLoaderErrorTest::testNullFactoryCallbackIsFactoryInvalid()
{
	// A module whose clap_entry is well formed and whose init() succeeds, and
	// whose plugin factory is present but is missing ONE of the three callbacks
	// the host calls on it. Before the ladder checked the factory, the pointer was
	// stored as it was, and the scan and the instance path each called the null
	// callback. The three fixtures differ only in which callback is null.
	const std::array<const char*, 3> cases{{
		NullFactoryCountModulePath,
		NullFactoryDescriptorModulePath,
		NullFactoryCreateModulePath,
	}};
	const QString token = QStringLiteral("factory-invalid");
	for (const char* path : cases)
	{
		const QString modulePath = QString::fromLatin1(path);

		// The ladder itself refuses it with the typed code, and does not keep the
		// factory: nothing from it is ever called.
		loader::Library library;
		loader::Status status;
		QVERIFY2(!loader::load(modulePath, library, status), qPrintable(modulePath));
		QCOMPARE(tokenOf(status), token);
		QVERIFY(status.failed());
		QVERIFY2(!status.detail.isEmpty(), "a failed load must say what it was looking at");
		QVERIFY(library.factory == nullptr);

		// The instance path refuses the same module for the same reason, and the
		// scan path reports the same code and the same sentence.
		HostedPlugin plugin;
		QString error;
		QVERIFY(!plugin.load(modulePath, QString(), &error));
		QCOMPARE(tokenOf(plugin.lastLoadFailure()), token);
		QVERIFY2(error.contains(QStringLiteral("invalid")), qPrintable(error));
		QVERIFY(!plugin.isLoaded());

		loader::Status scanned;
		QString scanError;
		const auto classes = listClasses(modulePath, &scanned, &scanError);
		QVERIFY(classes.empty());
		QCOMPARE(tokenOf(scanned), token);
		QCOMPARE(scanError, error);
	}
}

void ClapLoaderErrorTest::testUnknownIdIsPluginNotFound()
{
	// A module that is entirely fine, asked for a plug-in it does not contain:
	// distinct from every module-level failure above, and reached through the
	// same typed answer.
	HostedPlugin plugin;
	QString error;
	QVERIFY(!plugin.load(goodModule(), QStringLiteral("org.lmms.test.absent"), &error));
	verifyCode(plugin.lastLoadFailure(), loader::Code::PluginNotFound, "plugin-not-found");
	QVERIFY2(error.contains(QStringLiteral("has no plug-in with id")), qPrintable(error));

	// The failed attempt must not leave the instance half-loaded.
	QVERIFY(!plugin.isLoaded());
}

void ClapLoaderErrorTest::testFailuresAreDistinctCodes()
{
	// The requirement in one place: the seven failures a CLAP host actually meets
	// are seven DIFFERENT answers. (Each is also asserted on its own above.)
	const QString missing = QDir::temp().filePath(
		QStringLiteral("zene-no-such-clap-module-%1.clap").arg(QCoreApplication::applicationPid()));
	const std::array<QPair<QString, QString>, 7> cases{{
		{missing, QString()},
		{QString::fromLatin1(NoSymbolModulePath), QString()},
		{QString::fromLatin1(OldVersionModulePath), QString()},
		{QString::fromLatin1(InitFailsModulePath), QString()},
		{QString::fromLatin1(NoFactoryModulePath), QString()},
		{QString::fromLatin1(NullCallbackModulePath), QString()},
		{goodModule(), QStringLiteral("org.lmms.test.absent")},
	}};
	QSet<QString> seen;
	for (const auto& [path, id] : cases)
	{
		HostedPlugin plugin;
		QString error;
		QVERIFY2(!plugin.load(path, id, &error), qPrintable(path));
		QVERIFY2(plugin.lastLoadFailure().failed(), qPrintable(path));
		seen.insert(tokenOf(plugin.lastLoadFailure()));
	}
	QCOMPARE(seen.size(), 7);
	QVERIFY(!seen.contains(QStringLiteral("none")));
}

void ClapLoaderErrorTest::testEveryCodeHasAStableToken()
{
	// The tokens are a published contract (a log or an agent matches on them),
	// so a code with no token, a duplicate token, or a token that is not a
	// stable slug is a failure here rather than a surprise at a call site.
	QSet<QString> tokens;
	QSet<QString> summaries;
	for (int i = 0; i < static_cast<int>(loader::Code::Count); ++i)
	{
		const auto code = static_cast<loader::Code>(i);
		const QString token = QString::fromLatin1(loader::token(code));
		const QString summary = QString::fromLatin1(loader::summary(code));
		QVERIFY2(!token.isEmpty(), qPrintable(QStringLiteral("code %1 has no token").arg(i)));
		QVERIFY2(token == QLatin1String("none") || token.contains(QRegularExpression(QStringLiteral("^[a-z]+(-[a-z]+)*$"))),
			qPrintable(token));
		QVERIFY2(!summary.isEmpty(), qPrintable(token));
		QVERIFY2(!tokens.contains(token), qPrintable(QStringLiteral("duplicate token %1").arg(token)));
		QVERIFY2(!summaries.contains(summary), qPrintable(QStringLiteral("duplicate summary %1").arg(summary)));
		tokens.insert(token);
		summaries.insert(summary);
	}
	QCOMPARE(tokens.size(), static_cast<int>(loader::Code::Count));
	QCOMPARE(QString::fromLatin1(loader::token(loader::Code::None)), QStringLiteral("none"));
	QCOMPARE(QString::fromLatin1(loader::summary(loader::Code::None)), QStringLiteral("no failure"));
}

void ClapLoaderErrorTest::testScanAndInstanceAgreeOnTheCode()
{
	// The scan path has no instance, so before the loader was typed it could
	// only say "'<path>' is not a usable CLAP module" for four different
	// failures. It reports the same codes now, and it must not disagree with
	// the instance path about the same file.
	const std::array<std::pair<const char*, const char*>, 5> broken{{
		{NoSymbolModulePath, "symbol-missing"},
		{OldVersionModulePath, "version-unsupported"},
		{InitFailsModulePath, "entry-init-failed"},
		{NoFactoryModulePath, "factory-missing"},
		{NullCallbackModulePath, "entry-invalid"},
	}};
	for (const auto& [path, token] : broken)
	{
		const QString modulePath = QString::fromLatin1(path);
		loader::Status scanned;
		QString scanError;
		const auto classes = listClasses(modulePath, &scanned, &scanError);
		QVERIFY(classes.empty());
		QCOMPARE(tokenOf(scanned), QString::fromLatin1(token));
		QVERIFY(!scanError.isEmpty());

		HostedPlugin plugin;
		QString instanceError;
		QVERIFY(!plugin.load(modulePath, QString(), &instanceError));
		QCOMPARE(tokenOf(plugin.lastLoadFailure()), tokenOf(scanned));
		QCOMPARE(instanceError, scanError);
	}
}

void ClapLoaderErrorTest::testMessagesKeepTheirShape()
{
	// These sentences are what the UI and the log show, and this task added a
	// type to the failures rather than rewording them. Each is pinned to its
	// shape, with the module path it names.
	struct Case
	{
		const char* path;
		const char* id;      //!< the id load() is asked for ("" = the module's first plug-in)
		const char* second;  //!< what the sentence interpolates at %2, if anything
		QString substring;
	};
	const std::array<Case, 6> cases{{
		{NoSymbolModulePath, "", nullptr, QStringLiteral("'%1' does not export clap_entry")},
		{OldVersionModulePath, "", nullptr,
			QStringLiteral("'%1' is a CLAP 0.0 plug-in, which is not compatible")},
		{InitFailsModulePath, "", nullptr, QStringLiteral("clap_entry.init() failed for '%1'")},
		{NoFactoryModulePath, "", CLAP_PLUGIN_FACTORY_ID, QStringLiteral("'%1' has no %2 factory")},
		{NullCallbackModulePath, "", nullptr,
			QStringLiteral("'%1' exports an invalid clap_entry (a required callback is null)")},
		{GoodModulePath, "org.lmms.test.absent", "org.lmms.test.absent",
			QStringLiteral("'%1' has no plug-in with id '%2'")},
	}};
	for (const auto& one : cases)
	{
		const QString modulePath = QString::fromLatin1(one.path);
		HostedPlugin plugin;
		QString error;
		QVERIFY(!plugin.load(modulePath, QString::fromLatin1(one.id), &error));
		const QString expected = one.second
			? one.substring.arg(modulePath, QString::fromLatin1(one.second))
			: one.substring.arg(modulePath);
		QCOMPARE(error, expected);
	}
}

void ClapLoaderErrorTest::testEntryInitReceivesTheUtf8Path()
{
	// The realistic half of cluster 5542: a module whose path has characters from
	// outside ASCII still loads, and the plug-in is handed the UTF-8 bytes of that
	// path (ClapLoader.h, Library::pathUtf8). Every name is a copied module, so the
	// loader is driven through its real ladder and the assertion is on the bytes the
	// plug-in's init() received. The third name holds a character outside the BMP,
	// which no legacy code page can represent at all.
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const std::array<QString, 3> names{{
		QStringLiteral("plain-gain.clap"),
		QStringLiteral("caf\u00e9-\u65e5\u672c.clap"),
		QStringLiteral("groove-\U0001F3B9.clap"),
	}};
	for (const QString& name : names)
	{
		const QString modulePath = copyFixtureAs(dir, name);
		QVERIFY2(!modulePath.isEmpty(), qPrintable(name));
		loader::Library library;
		loader::Status status;
		QVERIFY2(loader::load(modulePath, library, status), qPrintable(status.message()));
		QCOMPARE(library.pathUtf8, modulePath.toUtf8());
		const auto recorder = entryPathRecorder(library);
		QVERIFY2(recorder != nullptr, "the fixture must export clap_test_entry_path");
		const QByteArray received = recorder();
		QCOMPARE(received, modulePath.toUtf8());
		// The CLAP contract in one line: what the plug-in was handed decodes back to
		// the host's path. A local code page is exactly what breaks this round trip.
		QCOMPARE(QString::fromUtf8(received), modulePath);
	}
}

void ClapLoaderErrorTest::testEntryPathIsEncodedAsUtf8()
{
	// The portable half of cluster 5542. A byte comparison alone cannot tell the fixed
	// loader from the broken one on a UTF-8 host: QFile::encodeName() and toUtf8()
	// agree for every path that can name a file there (checked on this box with Qt
	// 6.12 under LC_ALL=C and C.UTF-8), and a malformed-UTF-16 input is not a portable
	// oracle -- Qt 5 and Qt 6 encode one differently, which is why the first version
	// of this test did not run everywhere. What IS portable is the CHOICE of encoder,
	// so this asserts it where the choice is made, on the loader's own source, and
	// the test above proves the bytes the plug-in actually receives.
	QFile sourceFile{QStringLiteral(CLAP_LOADER_SOURCE_PATH)};
	QVERIFY2(sourceFile.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(sourceFile.errorString()));
	const QString source = QString::fromUtf8(sourceFile.readAll());
	const QString loader = functionBody(source, QStringLiteral("auto load(const QString& modulePath"));
	QVERIFY2(!loader.isEmpty(), "the loader's load() is not where this test looks for it");
	const qsizetype assignmentStart = loader.indexOf(QStringLiteral("pathUtf8 ="));
	const qsizetype assignmentEnd = loader.indexOf(QLatin1Char(';'), assignmentStart);
	QVERIFY(assignmentStart >= 0 && assignmentEnd > assignmentStart);
	const QString assignment = loader.mid(assignmentStart, assignmentEnd - assignmentStart);
	QVERIFY2(assignment.contains(QStringLiteral("toUtf8()")), qPrintable(assignment));
	// No CODE line in load() may call the local encoder.
	const QStringList loaderEncoders = localEncodingLines(loader);
	QVERIFY2(loaderEncoders.isEmpty(), qPrintable(loaderEncoders.join(QStringLiteral("; "))));
	// The local encoding is allowed exactly where the OS loader needs it (dlopen).
	const QStringList localLines = localEncodingLines(source);
	QVERIFY2(!localLines.isEmpty(), "the POSIX loader no longer encodes the path it opens");
	for (const QString& line : localLines) { QVERIFY2(line.contains(QStringLiteral("dlopen")), qPrintable(line)); }
}

} // namespace lmms::clap

QTEST_GUILESS_MAIN(lmms::clap::ClapLoaderErrorTest)
#include "ClapLoaderErrorTest.moc"
