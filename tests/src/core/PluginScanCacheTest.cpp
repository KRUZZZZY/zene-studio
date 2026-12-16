/*
 * PluginScanCacheTest.cpp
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
 * \file PluginScanCacheTest.cpp
 *
 * The scan cache and the quarantine list, driven through the real
 * PluginFactory against a real built plugin module (tripleoscillator), so the
 * enumeration path itself - file discovery, QLibrary::load(), symbol
 * resolution - is exercised, not just the JSON layer.
 *
 * Every count asserted here is taken after pinFixtureAndRescan(): the search
 * path is pinned to the fixture directory and the scan is re-run, so the
 * numbers cannot depend on what else lives in the machine's plugin
 * directories.
 *
 * What is covered:
 *   - cache round-trip through the on-disk JSON
 *   - a hit is only a hit for the same path + size + mtime
 *   - a warm cache serves the descriptor without loading the library, and the
 *     library still loads on first use (QLibrary::resolve)
 *   - a changed plugin file is re-scanned
 *   - a file remembered as "no plugin" is not opened again; one that failed to
 *     load is tried again on every scan (its cause may have been repaired)
 *   - the quarantine list hides a plugin from discovery and survives a reload
 *   - a corrupt / missing cache file degrades to a full scan, never to an
 *     empty plugin list
 *   - with no cache file at all, discovery finds exactly what a disabled
 *     cache finds
 *   - constructing the plugin browser does not scan; showing it does
 *
 * What is NOT covered (documented in docs/PLUGIN-SCAN-CACHE.md): third-party
 * plugins whose descriptors carry SubPluginFeatures or compiled-in logo XPMs
 * always take the loading path (no fixture for either here), and no test can
 * time out a plugin that hangs inside dlopen().
 *
 * Windows: the module-loading half is skipped, with the same reasoning as
 * ScriptEngineTest - a Windows test host cannot load a plugin MODULE library
 * (its import descriptor names zene.exe, the executable the modules link).
 * "The module-loading half" means exactly the assertions that need a loaded
 * descriptor (the plugin found in the list, its display name, its library
 * loaded); everything else - the cache file, the fingerprints, the quarantine
 * list, which files the scan counts as candidates, and the scan's own work
 * counters - is asserted on every platform, because none of it needs a load.
 * The module file NAME is the platform's own (see moduleFileName()), and its
 * absence is why the count assertions used to be red on msvc-x64: see the note
 * there.
 */

#include <QtTest>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLibrary>
#include <QTemporaryDir>

#include <memory>

// LMMS_BUILD_WIN32 is only ever defined by the generated build-tree
// lmmsconfig.h, never as a compile definition, so without this include the
// #ifdef in moduleFileName() below is dead code on every platform - and the
// fixture then looks for the Linux module name on Windows, where the scan's own
// candidate filter (PluginFactory.cpp:51-54: "*.dll" under LMMS_BUILD_WIN32,
// "lib*.so" otherwise) looks for *.dll. That is what made msvc-x64 report
// "fixture plugin dir: ... module copied: false" and fail three count
// assertions (job 103724228360, run 34757467632): the fixture module was never
// copied, so the fixture directory held no candidate at all. Included first,
// the way the library TU includes it (PluginFactory.cpp:35), so this test sees
// the same configuration the code under test was compiled with.
#include "lmmsconfig.h"

#include "embed.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "Plugin.h"
#include "PluginBrowser.h"
#include "PluginFactory.h"
#include "PluginScanCache.h"
#include "Song.h"

//! Build-tree plugin directory, injected by tests/CMakeLists.txt.
#ifndef LMMS_TEST_SCAN_PLUGIN_DIR
#define LMMS_TEST_SCAN_PLUGIN_DIR "plugins"
#endif

namespace
{

/*! The module file name the scanner looks for on this platform: the scanner's
    candidate filter is "*.dll" where LMMS_BUILD_WIN32 is set and "lib*.so"
    otherwise (PluginFactory.cpp:51-54), so the fixture has to be copied in under
    the name that filter can see. */
constexpr auto moduleFileName() -> const char*
{
#ifdef LMMS_BUILD_WIN32
	return "tripleoscillator.dll";
#else
	return "libtripleoscillator.so";
#endif
}

//! The effect module Q050-157's reproducer copies, under the scanner's file name.
constexpr auto effectModuleFileName() -> const char*
{
#ifdef LMMS_BUILD_WIN32
	return "amplifier.dll";
#else
	return "libamplifier.so";
#endif
}

constexpr auto testHostCanLoadPluginModules() -> bool
{
#if defined(Q_OS_WIN)
	return false;
#else
	return true;
#endif
}

//! What every Windows skip in this suite says: the proven mechanism, named once
//! (same words as AudioPluginTest.cpp and PluginPortsMigrationTest.cpp).
constexpr const char* PluginModuleHostSkipMessage =
	"a Windows test host cannot load plugin MODULE libraries: plugin modules link the "
	"zene executable, so on Windows their import descriptor names zene.exe and a test "
	"host cannot satisfy it; the product loads them inside zene.exe where that resolves "
	"by construction (CI msvc-x64: QLibrary::load -> ERROR_MOD_NOT_FOUND, 126)";

/*! Descriptor metadata of every instrument plugin, for set comparisons. */
QStringList pluginFingerprints(lmms::PluginFactory& factory)
{
	QStringList out;
	for (const lmms::Plugin::Descriptor* desc : factory.descriptors(lmms::Plugin::Type::Instrument))
	{
		out << QStringLiteral("%1|%2|%3|%4|%5")
				   .arg(QString::fromUtf8(desc->name),
					   QString::fromUtf8(desc->displayName),
					   QString::fromUtf8(desc->author),
					   QString::number(desc->version),
					   QString::number(static_cast<int>(desc->type)));
	}
	out.sort();
	return out;
}

} // namespace


class PluginScanCacheTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		m_pluginDir.reset(new QTemporaryDir(QDir::tempPath() + "/zene-scan-plugins-XXXXXX"));
		QVERIFY2(m_pluginDir->isValid(), "cannot create the plugin directory fixture");
		m_cacheDir.reset(new QTemporaryDir(QDir::tempPath() + "/zene-scan-cache-XXXXXX"));
		QVERIFY2(m_cacheDir->isValid(), "cannot create the cache directory fixture");

		// The scanner only looks at lib*.so (LMMS_BUILD_WIN32: *.dll), so the real
		// module is copied in under its own, discoverable name.
		const QFileInfo module(QDir(QStringLiteral(LMMS_TEST_SCAN_PLUGIN_DIR)).filePath(QLatin1String(moduleFileName())));
		if (module.exists())
		{
			QVERIFY2(QFile::copy(module.absoluteFilePath(), pluginPath()),
				qPrintable(QStringLiteral("cannot copy %1 into the fixture").arg(module.absoluteFilePath())));
		}

		// LMMS_PLUGIN_DIR is deliberately NOT set here: every test pins the search
		// path to the fixture itself (pinFixtureAndRescan), so the factory
		// constructor's scan of the machine's default directories cannot pre-warm
		// the cache the assertions are about. The plugin browser test sets the
		// variable itself, because that is the code path it exercises.

		qInfo() << "fixture plugin dir:" << m_pluginDir->path() << "module copied:" << pluginModuleCopied();
	}
	void cleanupTestCase()
	{
		m_pluginDir.reset();
		m_cacheDir.reset();
	}

	/*! Runs before every test: clear a bad-file fixture a failed earlier slot
	    may have left behind (a failure aborts the slot, not the process). */
	void init()
	{
		// A failed earlier slot aborts before its own cleanup runs; make sure the
		// fixture directory holds exactly what the next slot expects.
		QFile::remove(m_pluginDir->filePath("libnotaplugin.so"));
		QFile::remove(m_pluginDir->filePath("liblazyprobe.so"));
	}

	// --- the cache/quarantine layer itself ---------------------------------
	void testCacheRoundTrip()
	{
		using namespace lmms;

		// A record of each kind: a plugin, and a file that refuses to load. The
		// "broken" file is written for real, so its fingerprint matches a real
		// QFileInfo (a lookup against a file that does not exist can never hit).
		const QString brokenPath = m_cacheDir->filePath("libbroken.so");
		{
			QFile file(brokenPath);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("abc");
		}

		PluginScanRecord plugin;
		plugin.filePath = pluginPath();
		plugin.size = QFileInfo(pluginPath()).size();
		plugin.mtimeMs = QFileInfo(pluginPath()).lastModified().toMSecsSinceEpoch();
		plugin.status = PluginScanRecord::Status::HasDescriptor;
		plugin.name = "tripleoscillator";
		plugin.displayName = "TripleOscillator";
		plugin.description = "Three powerful oscillators";
		plugin.author = "Tobias Doerffel";
		plugin.supportedFileTypes = "";
		plugin.logoName = "tripleoscillator/logo";
		plugin.version = 0x0110;
		plugin.type = static_cast<int>(Plugin::Type::Instrument);
		plugin.hasSubPluginFeatures = false;

		PluginScanRecord broken;
		broken.filePath = brokenPath;
		broken.size = QFileInfo(brokenPath).size();
		broken.mtimeMs = QFileInfo(brokenPath).lastModified().toMSecsSinceEpoch();
		broken.status = PluginScanRecord::Status::LoadFailed;
		broken.error = "invalid ELF header";

		const QString reason = "crashes the host on load";
		{
			PluginScanCache cache(cachePath("roundtrip"));
			QVERIFY(cache.isPersistent());
			cache.store(plugin);
			cache.store(broken);
			cache.addToQuarantine(plugin.filePath, reason);
			QVERIFY(cache.isDirty());
			QVERIFY2(cache.save(), "the cache must be writable in its own directory");
		}

		// Same data, read back by a fresh instance: this is the next process start.
		PluginScanCache reloaded(cachePath("roundtrip"));
		QVERIFY(reloaded.load());
		QCOMPARE(reloaded.fileCount(), 2);
		QCOMPARE(reloaded.quarantineCount(), 1);

		const PluginScanRecord* got = reloaded.lookup(QFileInfo(pluginPath()));
		QVERIFY2(got != nullptr, "the unchanged plugin file must be a cache hit");
		QCOMPARE(got->status, PluginScanRecord::Status::HasDescriptor);
		QCOMPARE(got->name, plugin.name);
		QCOMPARE(got->displayName, plugin.displayName);
		QCOMPARE(got->description, plugin.description);
		QCOMPARE(got->author, plugin.author);
		QCOMPARE(got->logoName, plugin.logoName);
		QCOMPARE(got->version, plugin.version);
		QCOMPARE(got->type, plugin.type);
		QVERIFY(!got->hasSubPluginFeatures);

		const PluginScanRecord* gotBroken = reloaded.lookup(QFileInfo(brokenPath));
		QVERIFY(gotBroken != nullptr);
		QCOMPARE(gotBroken->status, PluginScanRecord::Status::LoadFailed);
		QCOMPARE(gotBroken->error, broken.error);

		QVERIFY(reloaded.isQuarantined(plugin.filePath));
		QCOMPARE(reloaded.quarantineReason(plugin.filePath), reason);
		QCOMPARE(reloaded.quarantineEntries().size(), qsizetype(1));
	}
	void testLookupMissesOnChangedFingerprint()
	{
		using namespace lmms;

		const QFileInfo file(pluginPath());
		QVERIFY(file.exists());

		PluginScanRecord record;
		record.filePath = file.absoluteFilePath();
		record.size = file.size();
		record.mtimeMs = file.lastModified().toMSecsSinceEpoch();
		record.status = PluginScanRecord::Status::NotAPlugin;

		PluginScanCache cache(cachePath("fingerprint"));
		cache.store(record);
		QVERIFY(cache.lookup(file) != nullptr);

		// A same-size lookalike with a different modification time must miss.
		PluginScanRecord older = record;
		older.mtimeMs -= 1000;
		PluginScanCache cache2(cachePath("fingerprint"));
		cache2.store(older);
		QVERIFY2(cache2.lookup(file) == nullptr, "a different mtime must not be served from the cache");

		// Same for a different size.
		PluginScanRecord smaller = record;
		smaller.size -= 1;
		PluginScanCache cache3(cachePath("fingerprint"));
		cache3.store(smaller);
		QVERIFY2(cache3.lookup(file) == nullptr, "a different size must not be served from the cache");
	}
	void testQuarantineSurvivesSaveAndLoad()
	{
		using namespace lmms;

		const QString path = m_pluginDir->filePath("libquarantine-me.so");
		PluginScanCache cache(cachePath("quarantine"));
		QVERIFY(!cache.isQuarantined(path));
		cache.addToQuarantine(path, "hung the host");
		cache.addToQuarantine(path, "a second reason must not overwrite the first");
		QCOMPARE(cache.quarantineCount(), 1);
		QVERIFY(cache.save());

		PluginScanCache reloaded(cachePath("quarantine"));
		QVERIFY(reloaded.load());
		QVERIFY(reloaded.isQuarantined(path));
		QCOMPARE(reloaded.quarantineReason(path), QStringLiteral("hung the host"));

		// Un-quarantining is a real operation, not a file edit.
		QVERIFY(reloaded.removeFromQuarantine(path));
		QVERIFY(!reloaded.isQuarantined(path));
		QVERIFY(reloaded.save());

		PluginScanCache empty(cachePath("quarantine"));
		QVERIFY(empty.load());
		QCOMPARE(empty.quarantineCount(), 0);
	}
	/*! A quarantine entry stored in a relative (or dotted) spelling must still
	    match the candidate's absolute path the scan checks - the scanner asks
	    isQuarantined(file.absoluteFilePath()), so a verbatim relative entry
	    never matches and the quarantined plugin is scanned anyway. Covers the
	    add, load, check and remove paths, each with a relative spelling. */
	void testRelativeQuarantinePathsAreNormalized()
	{
		using namespace lmms;

		const QString savedCwd = QDir::currentPath();
		QVERIFY(QDir::setCurrent(m_cacheDir->path()));
		struct CwdRestore
		{
			QString cwd;
			~CwdRestore() { QDir::setCurrent(cwd); }
		};
		CwdRestore cwdRestore{savedCwd};

		const QString absolutePath = m_cacheDir->filePath("libbad.so");

		// Added relatively, matched absolutely.
		{
			PluginScanCache cache(cachePath("relative-quarantine-add"));
			cache.addToQuarantine("libbad.so", "crashes on load");
			QVERIFY2(cache.isQuarantined(absolutePath),
				"a relatively-added entry must match the absolute path the scan checks");
			QCOMPARE(cache.quarantineCount(), 1);
			QCOMPARE(cache.quarantineEntries().first().first, absolutePath);
			QCOMPARE(cache.quarantineReason(absolutePath), QStringLiteral("crashes on load"));
			// A dotted spelling of the same file is the same entry, not a second one.
			cache.addToQuarantine("./libbad.so", "a second spelling must not duplicate the entry");
			QCOMPARE(cache.quarantineCount(), 1);
			QVERIFY(cache.save());

			PluginScanCache reloaded(cachePath("relative-quarantine-add"));
			QVERIFY(reloaded.load());
			QVERIFY(reloaded.isQuarantined(absolutePath));
		}

		// A hand-written cache file with a relative entry: load normalises it,
		// and the next save stores the normalised (absolute) spelling.
		{
			const QString cacheFile = cachePath("relative-quarantine-legacy");
			{
				QFile file(cacheFile);
				QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
				file.write(R"({"version":1,"files":[],"quarantine":[{"path":"libbad.so","reason":"hand-written entry"}]})");
			}
			PluginScanCache cache(cacheFile);
			QVERIFY(cache.load());
			QVERIFY2(cache.isQuarantined(absolutePath),
				"a relative quarantine entry from disk must match the scanned absolute path");
			QCOMPARE(cache.quarantineReason(absolutePath), QStringLiteral("hand-written entry"));
			QVERIFY(cache.save());

			PluginScanCache reloaded(cacheFile);
			QVERIFY(reloaded.load());
			QVERIFY(reloaded.isQuarantined(absolutePath));
			QCOMPARE(reloaded.quarantineEntries().first().first, absolutePath);
		}

		// A relative lookup and removal reach the same entry.
		{
			PluginScanCache cache(cachePath("relative-quarantine-legacy"));
			QVERIFY(cache.load());
			QVERIFY(cache.isQuarantined("libbad.so"));
			QVERIFY(cache.removeFromQuarantine("./libbad.so"));
			QVERIFY(!cache.isQuarantined(absolutePath));
		}
	}

	/*! The enumeration the control surface's `plugin.scan_cache_list` needs
	    (2026-09-14): every record the cache holds, in PATH ORDER. The order is
	    part of the answer - the hash's iteration order is unspecified, so a
	    report that moved between two reads would make an agent's diff
	    meaningless. */
	void testRecordsAreListedInPathOrder()
	{
		using namespace lmms;

		PluginScanCache cache(cachePath("list"));
		cache.store(recordFor(m_cacheDir->filePath("libzeta.so"), PluginScanRecord::Status::NotAPlugin));
		cache.store(recordFor(m_cacheDir->filePath("libalpha.so"), PluginScanRecord::Status::LoadFailed));
		cache.store(recordFor(m_cacheDir->filePath("libbeta.so"), PluginScanRecord::Status::NotAPlugin));

		QCOMPARE(cache.fileCount(), 3);
		const QList<PluginScanRecord> first = cache.records();
		QCOMPARE(first.size(), 3);
		QStringList paths;
		for (const PluginScanRecord& record : first) { paths << QFileInfo(record.filePath).fileName(); }
		// Built outside the macro: QCOMPARE is a preprocessor macro, and the
		// commas of a braced initialiser list would be read as its arguments.
		const QStringList expected{QStringLiteral("libalpha.so"), QStringLiteral("libbeta.so"),
			QStringLiteral("libzeta.so")};
		QCOMPARE(paths, expected);

		// A second read of the same cache reports the same order.
		const QList<PluginScanRecord> second = cache.records();
		QStringList again;
		for (const PluginScanRecord& record : second) { again << QFileInfo(record.filePath).fileName(); }
		QCOMPARE(again, paths);
	}

	/*! record() is the UNFINGERPRINTED read and lookup() is the fingerprinted
	    one. The scanner serves from lookup(), so a changed file is not served;
	    record() is what tells that file apart from one that was never scanned,
	    which is the distinction `plugin.scan_cache_lookup` reports as `cached`
	    vs `stale` (2026-09-14). */
	void testRecordKeepsTheFingerprintLookupRejects()
	{
		using namespace lmms;

		const QString path = m_cacheDir->filePath("libchanged.so");
		{
			QFile file(path);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("one");
		}

		PluginScanCache cache(cachePath("fingerprint"));
		PluginScanRecord record = recordFor(path, PluginScanRecord::Status::NotAPlugin);
		record.size = QFileInfo(path).size();
		record.mtimeMs = QFileInfo(path).lastModified().toMSecsSinceEpoch();
		cache.store(record);

		QVERIFY2(cache.lookup(QFileInfo(path)) != nullptr,
			"an unchanged file must be served from the record it was stored with");
		QVERIFY(cache.record(path) != nullptr);

		// Replace the file with a longer one: the fingerprint no longer matches,
		// so lookup() refuses it while the record it was stored with is intact.
		{
			QFile file(path);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("a considerably longer body");
		}
		QVERIFY2(cache.lookup(QFileInfo(path)) == nullptr,
			"a changed file must not be served from a record that describes the old one");
		const PluginScanRecord* stored = cache.record(path);
		QVERIFY2(stored != nullptr, "the record itself is still remembered");
		QCOMPARE(stored->size, record.size);
		QVERIFY2(cache.record(m_cacheDir->filePath("libnever-scanned.so")) == nullptr,
			"a path that was never scanned has no record at all");
	}

	void testCorruptCacheDegradesToFullScan()
	{
		using namespace lmms;

		const QString cacheFile = cachePath("corrupt");
		{
			QFile file(cacheFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("{ this is not json, it is a corrupted cache");
		}

		PluginScanCache cache(cacheFile);
		QVERIFY2(!cache.load(), "a corrupt cache must report failure");
		QCOMPARE(cache.fileCount(), 0);
		QCOMPARE(cache.quarantineCount(), 0);

		// ... and the scan itself must not degrade to an empty plugin list. The
		// search path is pinned before construction so the constructor's own scan
		// is the one meeting the corrupt file.
		QDir::setSearchPaths("plugins", QStringList{m_pluginDir->path()});
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());
		PluginFactory factory;
		QCOMPARE(factory.scanStats().candidateFiles, 1);
		QCOMPARE(factory.scanStats().scanned, 1);
		QCOMPARE(factory.scanStats().servedFromCache, 0);
		if (testHostCanLoadPluginModules())
		{
			QVERIFY2(!factory.pluginInfo("tripleoscillator").isNull(),
				"a corrupt cache must never empty the plugin list");
		}
		else
		{
			// The three counts above are the platform-independent half of "the
			// corrupt cache degraded to a real full scan": the file was a
			// candidate, the scan opened it, and nothing was served from the
			// corrupt file. What needs a loaded descriptor - the plugin being in
			// the list afterwards - is UNEXERCISED on this host.
			qWarning("plugin-scan-cache: the descriptor half of this case is UNEXERCISED here: %s",
				PluginModuleHostSkipMessage);
		}

		// The scan wrote a valid cache back, so the next start is warm.
		{
			PluginScanCache rewritten(cacheFile);
			QVERIFY2(rewritten.load(), "the scan must replace a corrupt cache with a valid one");
		}
		PluginFactory second;
		if (testHostCanLoadPluginModules())
		{
			QCOMPARE(second.scanStats().servedFromCache, 1);
			QVERIFY(!second.pluginInfo("tripleoscillator").isNull());
		}
		else
		{
			// "The cache stopped the second scan repeating the work" is the part
			// of this half that holds whoever loaded the module: the rewritten
			// cache answered for the file, so no candidate was opened again.
			// That the answer is durable for a file that FAILS to load is the
			// code's own rule, not a guess: the failed load is remembered as a
			// LoadFailed record keyed by the same fingerprint
			// (PluginFactory.cpp:556-561) and a matching record is planned as
			// Skip, which leaves scanned alone (PluginFactory.cpp:223-239).
			QCOMPARE(second.scanStats().scanned, 0);
			// Whether that answer was a plugin (the module loaded) or a
			// remembered load failure cannot be observed on this host, because
			// the module cannot load here at all - see the note on
			// testHostCanLoadPluginModules(). Said out loud rather than asserted:
			// the descriptor half of this case is UNEXERCISED on this host.
			qWarning("plugin-scan-cache: the descriptor half of this case is UNEXERCISED here: %s",
				PluginModuleHostSkipMessage);
		}
	}

	/*! The read side has a size limit, so a huge cache file is refused before it is
	    loaded whole into memory. The limit is 64 MiB (PluginScanCache.cpp); this test
	    pins that value. Trailing whitespace keeps the JSON valid, so only the size
	    decides: a file of exactly the limit loads, one byte more is refused. */
	void testOversizedCacheDegradesToFullScan()
	{
		using namespace lmms;

		constexpr qint64 limit = 64LL * 1024 * 1024;
		const QString cacheFile = cachePath("oversized");
		const QByteArray json(R"({"version":1,"files":[{"path":"/fixture/libsized.so","size":1,"mtime":1,"status":"not-a-plugin"}],"quarantine":[]})");
		QByteArray atLimit = json;
		atLimit.append(QByteArray(limit - json.size(), ' '));
		{
			QFile file(cacheFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			QCOMPARE(file.write(atLimit), qint64(atLimit.size()));
		}
		{
			PluginScanCache cache(cacheFile);
			QVERIFY2(cache.load(), "a cache of exactly the limit must still load");
			QCOMPARE(cache.fileCount(), 1);
		}
		{
			QFile file(cacheFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Append));
			QCOMPARE(file.write(" ", 1), qint64(1));
		}
		PluginScanCache oversized(cacheFile);
		QVERIFY2(!oversized.load(), "a cache one byte over the limit must be refused");
		QCOMPARE(oversized.fileCount(), 0);
		QCOMPARE(oversized.quarantineCount(), 0);

		// The refused file is replaced by the next save, so the next start is warm.
		oversized.store(recordFor(QStringLiteral("/fixture/libfresh.so"), PluginScanRecord::Status::NotAPlugin));
		QVERIFY2(oversized.save(), "a refused cache must be replaced by a normal save");
		PluginScanCache rewritten(cacheFile);
		QVERIFY2(rewritten.load(), "the replacement cache must load");
		QCOMPARE(rewritten.fileCount(), 1);
	}

	/*! The write side keeps to the same limit: a cache that load() would refuse is
	    never written, and a normal cache still saves. */
	void testOversizedCacheIsNotWritten()
	{
		using namespace lmms;

		constexpr qint64 limit = 64LL * 1024 * 1024;
		const QString cacheFile = cachePath("oversized-write");
		PluginScanCache huge(cacheFile);
		PluginScanRecord record = recordFor(QStringLiteral("/fixture/libhuge.so"), PluginScanRecord::Status::HasDescriptor);
		record.description = QString(limit, QChar('x'));
		huge.store(record);
		QVERIFY2(!huge.save(), "a cache larger than the limit must not be written");
		QVERIFY2(!QFileInfo::exists(cacheFile), "a refused save must leave no file behind");

		PluginScanCache normal(cacheFile);
		normal.store(recordFor(QStringLiteral("/fixture/libsmall.so"), PluginScanRecord::Status::NotAPlugin));
		QVERIFY2(normal.save(), "a normal cache must still be written");
		PluginScanCache reloaded(cacheFile);
		QVERIFY2(reloaded.load(), "the normal cache must load");
		QCOMPARE(reloaded.fileCount(), 1);
	}

	/*! An incomplete HasDescriptor record must be dropped (so the scan loads
	    the file), never served as a fake descriptor with empty names or an
	    invalid type. A record recordToJson() could have written - every
	    descriptor field present with the right JSON type, and flags that
	    force the loading path included - is kept, as are negative records. */
	void testIncompleteDescriptorRecordsAreDropped()
	{
		using namespace lmms;

		QJsonArray files;
		files.append(validDescriptorJson(QStringLiteral("/fixture/libvalid.so")));
		QJsonObject hostRecord = validDescriptorJson(QStringLiteral("/fixture/libhost.so"));
		hostRecord.insert(QStringLiteral("name"), QStringLiteral("hostplug"));
		hostRecord.insert(QStringLiteral("type"), 1);
		hostRecord.insert(QStringLiteral("supportedFileTypes"), QStringLiteral("vst"));
		hostRecord.insert(QStringLiteral("logoName"), QStringLiteral(""));
		hostRecord.insert(QStringLiteral("logoHasInlinePixmap"), true);
		hostRecord.insert(QStringLiteral("subPluginFeatures"), true);
		files.append(hostRecord);
		QJsonObject sparseRecord = validDescriptorJson(QStringLiteral("/fixture/libsparse.so"));
		sparseRecord.insert(QStringLiteral("name"), QStringLiteral("sparseplug"));
		sparseRecord.insert(QStringLiteral("description"), QStringLiteral(""));
		sparseRecord.insert(QStringLiteral("author"), QStringLiteral(""));
		sparseRecord.insert(QStringLiteral("logoName"), QStringLiteral(""));
		files.append(sparseRecord);
		files.append(QJsonObject{{QStringLiteral("path"), QStringLiteral("/fixture/libnot.so")},
			{QStringLiteral("size"), 10}, {QStringLiteral("mtime"), 20},
			{QStringLiteral("status"), QStringLiteral("not-a-plugin")}});
		files.append(QJsonObject{{QStringLiteral("path"), QStringLiteral("/fixture/libbroken.so")},
			{QStringLiteral("size"), 10}, {QStringLiteral("mtime"), 20},
			{QStringLiteral("status"), QStringLiteral("load-failed")},
			{QStringLiteral("error"), QStringLiteral("invalid ELF header")}});

		QJsonObject missing = validDescriptorJson(QStringLiteral("/fixture/libmissing.so"));
		missing.remove(QStringLiteral("name"));
		missing.remove(QStringLiteral("displayName"));
		missing.remove(QStringLiteral("description"));
		missing.remove(QStringLiteral("author"));
		missing.remove(QStringLiteral("version"));
		missing.remove(QStringLiteral("type"));
		missing.remove(QStringLiteral("supportedFileTypes"));
		missing.remove(QStringLiteral("logoName"));
		files.append(missing);
		QJsonObject emptyName = validDescriptorJson(QStringLiteral("/fixture/libempty-name.so"));
		emptyName.insert(QStringLiteral("name"), QStringLiteral(""));
		files.append(emptyName);
		QJsonObject emptyDisplay = validDescriptorJson(QStringLiteral("/fixture/libempty-display.so"));
		emptyDisplay.insert(QStringLiteral("displayName"), QStringLiteral(""));
		files.append(emptyDisplay);
		QJsonObject numericName = validDescriptorJson(QStringLiteral("/fixture/libnumeric-name.so"));
		numericName.insert(QStringLiteral("name"), 42);
		files.append(numericName);
		QJsonObject stringType = validDescriptorJson(QStringLiteral("/fixture/libstring-type.so"));
		stringType.insert(QStringLiteral("type"), QStringLiteral("0"));
		files.append(stringType);
		QJsonObject undefinedType = validDescriptorJson(QStringLiteral("/fixture/libundefined-type.so"));
		undefinedType.insert(QStringLiteral("type"), 255);
		files.append(undefinedType);
		QJsonObject outOfRangeType = validDescriptorJson(QStringLiteral("/fixture/libhuge-type.so"));
		outOfRangeType.insert(QStringLiteral("type"), 999);
		files.append(outOfRangeType);
		QJsonObject negativeType = validDescriptorJson(QStringLiteral("/fixture/libnegative-type.so"));
		negativeType.insert(QStringLiteral("type"), -1);
		files.append(negativeType);
		QJsonObject fractionalVersion = validDescriptorJson(QStringLiteral("/fixture/libfractional.so"));
		fractionalVersion.insert(QStringLiteral("version"), 1.5);
		files.append(fractionalVersion);
		QJsonObject stringVersion = validDescriptorJson(QStringLiteral("/fixture/libstring-version.so"));
		stringVersion.insert(QStringLiteral("version"), QStringLiteral("256"));
		files.append(stringVersion);
		QJsonObject missingSub = validDescriptorJson(QStringLiteral("/fixture/libmissing-sub.so"));
		missingSub.remove(QStringLiteral("subPluginFeatures"));
		files.append(missingSub);
		QJsonObject stringSub = validDescriptorJson(QStringLiteral("/fixture/libstring-sub.so"));
		stringSub.insert(QStringLiteral("subPluginFeatures"), QStringLiteral("false"));
		files.append(stringSub);
		QJsonObject missingLogoFlag = validDescriptorJson(QStringLiteral("/fixture/libmissing-logo.so"));
		missingLogoFlag.remove(QStringLiteral("logoHasInlinePixmap"));
		files.append(missingLogoFlag);
		QJsonObject numericSupported = validDescriptorJson(QStringLiteral("/fixture/libnumeric-supported.so"));
		numericSupported.insert(QStringLiteral("supportedFileTypes"), 42);
		files.append(numericSupported);

		QJsonObject root;
		root.insert(QStringLiteral("version"), 1);
		root.insert(QStringLiteral("files"), files);
		root.insert(QStringLiteral("quarantine"), QJsonArray());
		const QString cacheFile = cachePath("incomplete");
		{
			QFile file(cacheFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			QCOMPARE(file.write(QJsonDocument(root).toJson()), qint64(QJsonDocument(root).toJson().size()));
		}
		PluginScanCache cache(cacheFile);
		QVERIFY(cache.load());
		QCOMPARE(cache.fileCount(), 5);
		const PluginScanRecord* valid = cache.record(QStringLiteral("/fixture/libvalid.so"));
		QVERIFY(valid != nullptr);
		QCOMPARE(valid->name, QStringLiteral("validplug"));
		QCOMPARE(valid->type, 0);
		QVERIFY(!valid->hasSubPluginFeatures);
		QVERIFY(cache.record(QStringLiteral("/fixture/libhost.so")) != nullptr);
		QVERIFY(cache.record(QStringLiteral("/fixture/libsparse.so")) != nullptr);
		QVERIFY(cache.record(QStringLiteral("/fixture/libnot.so")) != nullptr);
		QVERIFY(cache.record(QStringLiteral("/fixture/libbroken.so")) != nullptr);
		const QStringList dropped{QStringLiteral("/fixture/libmissing.so"),
			QStringLiteral("/fixture/libempty-name.so"), QStringLiteral("/fixture/libempty-display.so"),
			QStringLiteral("/fixture/libnumeric-name.so"), QStringLiteral("/fixture/libstring-type.so"),
			QStringLiteral("/fixture/libundefined-type.so"), QStringLiteral("/fixture/libhuge-type.so"),
			QStringLiteral("/fixture/libnegative-type.so"), QStringLiteral("/fixture/libfractional.so"),
			QStringLiteral("/fixture/libstring-version.so"), QStringLiteral("/fixture/libmissing-sub.so"),
			QStringLiteral("/fixture/libstring-sub.so"), QStringLiteral("/fixture/libmissing-logo.so"),
			QStringLiteral("/fixture/libnumeric-supported.so")};
		for (const QString& path : dropped)
		{
			QVERIFY2(cache.record(path) == nullptr,
				qPrintable(QStringLiteral("incomplete record must be dropped: %1").arg(path)));
		}

		// The same malformed shape on a real module must trigger a real scan,
		// not a fake empty descriptor: named subPluginFeatures:false, the
		// other descriptor fields gone.
		if (pluginModuleCopied() && testHostCanLoadPluginModules())
		{
			const QFileInfo module(pluginPath());
			QJsonObject fake = validDescriptorJson(module.absoluteFilePath());
			fake.insert(QStringLiteral("size"), double(module.size()));
			fake.insert(QStringLiteral("mtime"), double(module.lastModified().toMSecsSinceEpoch()));
			fake.remove(QStringLiteral("name"));
			fake.remove(QStringLiteral("displayName"));
			fake.remove(QStringLiteral("description"));
			fake.remove(QStringLiteral("author"));
			fake.remove(QStringLiteral("version"));
			fake.remove(QStringLiteral("type"));
			fake.remove(QStringLiteral("supportedFileTypes"));
			fake.remove(QStringLiteral("logoName"));
			QJsonObject fakeRoot;
			fakeRoot.insert(QStringLiteral("version"), 1);
			fakeRoot.insert(QStringLiteral("files"), QJsonArray{fake});
			fakeRoot.insert(QStringLiteral("quarantine"), QJsonArray());
			const QString fakeCache = cachePath("incomplete-scan");
			{
				QFile file(fakeCache);
				QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
				file.write(QJsonDocument(fakeRoot).toJson());
			}
			qputenv("LMMS_PLUGIN_SCAN_CACHE", fakeCache.toLocal8Bit());
			hideFixtureFromSearchPaths();
			PluginFactory factory;
			pinFixtureAndRescan(factory);
			QCOMPARE(factory.scanStats().candidateFiles, 1);
			QCOMPARE(factory.scanStats().scanned, 1);
			QCOMPARE(factory.scanStats().servedFromCache, 0);
			QVERIFY2(!factory.pluginInfo("tripleoscillator").isNull(),
				"the real module must be scanned and discovered");
			QCOMPARE(QString::fromUtf8(factory.pluginInfo("tripleoscillator").descriptor->displayName),
				QStringLiteral("TripleOscillator"));
		}
		else
		{
			qWarning("plugin-scan-cache: the factory half of this case is UNEXERCISED here: %s",
				PluginModuleHostSkipMessage);
		}
	}

	// --- driven through PluginFactory and a real plugin module --------------
	void testRealPluginIsScannedThenServedFromCache()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		const QString cacheFile = cachePath("warm");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());

		// Cold: the cache file does not exist - a full scan.
		hideFixtureFromSearchPaths();
		PluginFactory cold;
		pinFixtureAndRescan(cold, cacheFile);
		QCOMPARE(cold.scanStats().candidateFiles, 1);
		QCOMPARE(cold.scanStats().scanned, 1);
		QCOMPARE(cold.scanStats().servedFromCache, 0);
		QCOMPARE(cold.scanStats().quarantined, 0);
		const PluginFactory::PluginInfo coldInfo = cold.pluginInfo("tripleoscillator");
		QVERIFY2(!coldInfo.isNull(), "the real module must be discovered");
		QVERIFY(coldInfo.library->isLoaded());
		QCOMPARE(QString::fromUtf8(coldInfo.descriptor->displayName), QStringLiteral("TripleOscillator"));
		QVERIFY2(QFileInfo::exists(cacheFile), "the first scan must write the cache");

		// Warm: same fingerprint, so no file is opened at all.
		hideFixtureFromSearchPaths();
		PluginFactory warm;
		pinFixtureAndRescan(warm);
		QCOMPARE(warm.scanStats().candidateFiles, 1);
		QCOMPARE(warm.scanStats().scanned, 0);
		QCOMPARE(warm.scanStats().servedFromCache, 1);
		QCOMPARE(warm.scanStats().descriptors, 1);
		QCOMPARE(pluginFingerprints(warm), pluginFingerprints(cold));

		const PluginFactory::PluginInfo warmInfo = warm.pluginInfo("tripleoscillator");
		QVERIFY(!warmInfo.isNull());
		QCOMPARE(warmInfo.file.absoluteFilePath(), pluginPath());
		QCOMPARE(warmInfo.descriptor->version, 0x0110);
		QCOMPARE(static_cast<int>(warmInfo.descriptor->type), static_cast<int>(Plugin::Type::Instrument));
		QVERIFY(warmInfo.descriptor->subPluginFeatures == nullptr);
		QVERIFY2(warmInfo.descriptor->logo != nullptr, "the descriptor's logo must survive the cache");
		QCOMPARE(QString::fromStdString(warmInfo.descriptor->logo->pixmapName()),
			QStringLiteral("tripleoscillator/logo"));
	}
	void testChangedPluginFileIsRescanned()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		const QString cacheFile = cachePath("changed");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());

		hideFixtureFromSearchPaths();
		PluginFactory first;
		pinFixtureAndRescan(first, cacheFile);
		QCOMPARE(first.scanStats().scanned, 1);

		hideFixtureFromSearchPaths();
		PluginFactory second;
		pinFixtureAndRescan(second);
		QCOMPARE(second.scanStats().servedFromCache, 1);

		// The file changed under the cache (a replaced build): the size stays the
		// same on purpose, so this proves the mtime half of the fingerprint.
		QFile file(pluginPath());
		QVERIFY(file.open(QIODevice::ReadWrite));
		QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(5), QFileDevice::FileModificationTime));
		file.close();

		hideFixtureFromSearchPaths();
		PluginFactory third;
		pinFixtureAndRescan(third);
		QCOMPARE(third.scanStats().candidateFiles, 1);
		QCOMPARE(third.scanStats().servedFromCache, 0);
		QCOMPARE(third.scanStats().scanned, 1);
		QVERIFY(!third.pluginInfo("tripleoscillator").isNull());

		// Fingerprints agree again from here on.
		hideFixtureFromSearchPaths();
		PluginFactory fourth;
		pinFixtureAndRescan(fourth);
		QCOMPARE(fourth.scanStats().servedFromCache, 1);
	}
	void testCacheHitDoesNotLoadTheLibrary()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		// A copy of the module this process has never opened, with a hand-written
		// cache record standing in for a previous run that scanned it:
		//
		// QLibrary::isLoaded() reports the file's *global* loaded state, so "was it
		// opened?" can only be proven for a file this process has not already
		// dlopen()ed - hence the copy and the seeded record.
		const QString lazyPath = m_pluginDir->filePath("liblazyprobe.so");
		QVERIFY(QFile::copy(pluginPath(), lazyPath));
		const QFileInfo lazy(lazyPath);

		const QString cacheFile = cachePath("lazy");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());
		{
			PluginScanCache seed(cacheFile);
			PluginScanRecord record;
			record.filePath = lazy.absoluteFilePath();
			record.size = lazy.size();
			record.mtimeMs = lazy.lastModified().toMSecsSinceEpoch();
			record.status = PluginScanRecord::Status::HasDescriptor;
			record.name = "lazyprobe";
			record.displayName = "LazyProbe";
			record.description = "a copy of the module, cached by the last run";
			record.author = "the cache";
			record.logoName = "tripleoscillator/logo";
			record.version = 0x0110;
			record.type = static_cast<int>(Plugin::Type::Instrument);
			record.hasSubPluginFeatures = false;
			seed.store(record);
			QVERIFY(seed.save());
		}

		hideFixtureFromSearchPaths();
		PluginFactory factory;
		pinFixtureAndRescan(factory);
		QCOMPARE(factory.scanStats().candidateFiles, 2); // the copy + tripleoscillator
		QCOMPARE(factory.scanStats().scanned, 1);        // only the untouched one is loaded
		QCOMPARE(factory.scanStats().servedFromCache, 1);

		const PluginFactory::PluginInfo info = factory.pluginInfo("lazyprobe");
		QVERIFY(!info.isNull());
		QVERIFY2(!info.library->isLoaded(), "a cache hit must not dlopen the plugin");
		QVERIFY(info.library->fileName() == lazyPath);
		QCOMPARE(QString::fromUtf8(info.descriptor->displayName), QStringLiteral("LazyProbe"));

		// ... but the first real use does, at the exact call Plugin::instantiate
		// makes, and resolves the plugin's entry point.
		QVERIFY2(info.library->resolve("lmms_plugin_main") != nullptr,
			"the deferred library must still load on demand");
		QVERIFY(info.library->isLoaded());
	}

	//! Cached descriptor memory remains valid for rows holding a pointer across a rescan.
	void testCachedDescriptorSurvivesRescan()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built plugin module to fingerprint"); }
		const QString cacheFile = cachePath("descriptor-lifetime");
		QFileInfo file(pluginPath());
		PluginScanRecord first = recordFor(pluginPath(), PluginScanRecord::Status::HasDescriptor);
		first.size = file.size();
		first.mtimeMs = file.lastModified().toMSecsSinceEpoch();
		first.name = QStringLiteral("tripleoscillator");
		first.displayName = QStringLiteral("Before rescan");
		first.description = QStringLiteral("cached descriptor lifetime fixture");
		first.author = QStringLiteral("Zene Studio test");
		first.version = 0x0110;
		first.type = static_cast<int>(Plugin::Type::Instrument);
		first.hasSubPluginFeatures = false;
		{
			PluginScanCache cache(cacheFile);
			cache.store(first);
			QVERIFY(cache.save());
		}
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());
		QDir::setSearchPaths("plugins", QStringList{m_pluginDir->path()});
		PluginFactory factory;
		const Plugin::DescriptorList beforeDescriptors = factory.descriptors(Plugin::Type::Instrument);
		QCOMPARE(beforeDescriptors.size(), 1);
		const Plugin::Descriptor* before = beforeDescriptors.first();
		QCOMPARE(QString::fromUtf8(before->displayName), first.displayName);

		PluginScanRecord second = first;
		second.displayName = QStringLiteral("After rescan");
		{
			PluginScanCache cache(cacheFile);
			cache.store(second);
			QVERIFY(cache.save());
		}
		factory.discoverPlugins();
		const Plugin::DescriptorList afterDescriptors = factory.descriptors(Plugin::Type::Instrument);
		QCOMPARE(afterDescriptors.size(), 1);
		QCOMPARE(QString::fromUtf8(afterDescriptors.first()->displayName), second.displayName);
		QCOMPARE(QString::fromUtf8(before->displayName), first.displayName);
	}
	void testQuarantinedPluginIsHiddenFromDiscovery()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		const QString cacheFile = cachePath("hidden");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());

		{
			PluginFactory warm;
			pinFixtureAndRescan(warm);
			QVERIFY(!warm.pluginInfo("tripleoscillator").isNull());
			warm.scanCache().addToQuarantine(pluginPath(), "hung the host on load");
			QVERIFY(warm.scanCache().save());
		}

		// A new factory is what a restart looks like.
		PluginFactory quarantined;
		pinFixtureAndRescan(quarantined);
		QCOMPARE(quarantined.scanStats().candidateFiles, 1);
		QCOMPARE(quarantined.scanStats().quarantined, 1);
		QCOMPARE(quarantined.scanStats().servedFromCache, 0);
		QCOMPARE(quarantined.scanStats().scanned, 0);
		QVERIFY2(quarantined.pluginInfo("tripleoscillator").isNull(),
			"a quarantined plugin must not be discoverable");
		QVERIFY(quarantined.descriptors(Plugin::Type::Instrument).isEmpty());
		QCOMPARE(quarantined.scanStats().quarantinedPaths, QStringList{pluginPath()});
		QCOMPARE(quarantined.scanStats().quarantinedReasons, QStringList{QStringLiteral("hung the host on load")});
		QVERIFY2(quarantined.scanReport().contains("quarantined"), qPrintable(quarantined.scanReport()));
		QVERIFY2(quarantined.scanReport().contains(pluginPath()), qPrintable(quarantined.scanReport()));

		// And it is still hidden after a save/load cycle.
		PluginScanCache reloaded(cacheFile);
		QVERIFY(reloaded.load());
		QVERIFY(reloaded.isQuarantined(pluginPath()));

		// Un-quarantine for the tests that follow, through the same API.
		PluginScanCache clean(cacheFile);
		QVERIFY(clean.load());
		QVERIFY(clean.removeFromQuarantine(pluginPath()));
		QVERIFY(clean.save());
	}
	void testFailedLoadIsRetriedOnRescan()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		const QString badFile = m_pluginDir->filePath("libnotaplugin.so");
		{
			QFile file(badFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("this file is not a shared object\n");
		}

		const QString cacheFile = cachePath("negative");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());

		hideFixtureFromSearchPaths();
		PluginFactory first;
		pinFixtureAndRescan(first, cacheFile);
		QCOMPARE(first.scanStats().candidateFiles, 2);
		QCOMPARE(first.scanStats().scanned, 2);
		QVERIFY(!first.errorString("libnotaplugin").isEmpty());

		// Second scan: the real plugin comes from the cache; the broken file is
		// opened again, because a remembered load failure says nothing about
		// whether its cause (a missing dependency, a permission) is still there.
		hideFixtureFromSearchPaths();
		PluginFactory second;
		pinFixtureAndRescan(second);
		QCOMPARE(second.scanStats().candidateFiles, 2);
		QCOMPARE(second.scanStats().scanned, 1);
		QCOMPARE(second.scanStats().servedFromCache, 1);
		QCOMPARE(second.scanStats().negativeFromCache, 0);
		QVERIFY(!second.pluginInfo("tripleoscillator").isNull());
		QVERIFY2(!second.errorString("libnotaplugin").isEmpty(),
			"the retried load failure must still explain itself");

		// A changed bad file is tried again too.
		QFile file(badFile);
		QVERIFY(file.open(QIODevice::Append));
		file.write("and now it is longer\n");
		file.close();

		hideFixtureFromSearchPaths();
		PluginFactory third;
		pinFixtureAndRescan(third);
		QCOMPARE(third.scanStats().scanned, 1);

		QVERIFY(QFile::remove(badFile)); // leave the fixture as the other tests expect it
	}
	/*! The finding's scenario with nothing else in the way: a file whose load fails is
	    unchanged on disk (same path, size, mtime), so a rescan must try the load again
	    instead of replaying the remembered failure - the cause may have been repaired. */
	void testUnchangedLoadFailureIsNotReplayedFromTheCache()
	{
		using namespace lmms;

		const QString badFile = m_pluginDir->filePath("libnotaplugin.so");
		{
			QFile file(badFile);
			QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
			file.write("this file is not a shared object\n");
		}
		const QString cacheFile = cachePath("retry-failed");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cacheFile.toLocal8Bit());

		hideFixtureFromSearchPaths();
		PluginFactory first;
		pinFixtureAndRescan(first, cacheFile);
		QVERIFY(!first.errorString("libnotaplugin").isEmpty());

		hideFixtureFromSearchPaths();
		PluginFactory second;
		pinFixtureAndRescan(second);
		QCOMPARE(second.scanStats().negativeFromCache, 0);
		QVERIFY2(second.scanStats().scanned >= 1, "the failed file must be loaded again");
		QVERIFY(!second.errorString("libnotaplugin").isEmpty());

		QVERIFY(QFile::remove(badFile));
	}
	void testCacheDisabledBehavesLikeAColdCache()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		// Today's behaviour, byte for byte: no cache at all. An empty path means
		// "no persistence" (set explicitly: whether the machine happens to have a
		// working directory must not decide what this test asserts).
		qputenv("LMMS_PLUGIN_SCAN_CACHE", "");
		hideFixtureFromSearchPaths();
		PluginFactory noCache;
		pinFixtureAndRescan(noCache);
		QVERIFY2(!noCache.scanCache().isPersistent(), "an empty cache path must mean no persistence");
		QCOMPARE(noCache.scanStats().scanned, 1);
		QVERIFY(!QFileInfo::exists(m_cacheDir->filePath("no-cache.json")));

		// A cache file that does not exist yet (the first run of the new build).
		const QString coldFile = cachePath("no-cache");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", coldFile.toLocal8Bit());
		hideFixtureFromSearchPaths();
		PluginFactory cold;
		pinFixtureAndRescan(cold, coldFile);
		QCOMPARE(cold.scanStats().scanned, 1);
		QCOMPARE(cold.scanStats().servedFromCache, 0);
		QCOMPARE(cold.scanStats().candidateFiles, noCache.scanStats().candidateFiles);
		QCOMPARE(cold.scanStats().descriptors, noCache.scanStats().descriptors);
		QCOMPARE(pluginFingerprints(cold), pluginFingerprints(noCache));
	}

	// --- start-up: discovery must not run before the user asks for it -------
	void testPluginBrowserDefersDiscoveryToFirstShow()
	{
		using namespace lmms;

		// Nothing in this process has asked for a plugin yet.
		QVERIFY2(!PluginFactory::instanceExists(),
			"no earlier code path may have constructed the plugin factory");

		// Constructing the browser (what start-up does) must not scan plugins...
		gui::PluginBrowser browser(nullptr);
		QVERIFY2(!PluginFactory::instanceExists(),
			"constructing the plugin browser must not trigger plugin discovery");

		// ...showing it (what the user does) must.
		qputenv("LMMS_PLUGIN_DIR", m_pluginDir->path().toLocal8Bit());
		browser.resize(320, 240);
		browser.show();
		QTest::qWait(0);
		QVERIFY2(PluginFactory::instanceExists(),
			"showing the plugin browser must trigger plugin discovery");
		QVERIFY(getPluginFactory()->scanStats().candidateFiles >= 1);
		// The candidate count above is the platform-independent half ("showing the
		// browser scanned the plugin directory"); the descriptor below needs the
		// module to LOAD, which a Windows test host cannot do - so it is asserted
		// where it can be, and named out loud where it cannot.
		if (pluginModuleCopied() && testHostCanLoadPluginModules())
		{
			QVERIFY(!getPluginFactory()->pluginInfo("tripleoscillator").isNull());
		}
		else
		{
			qWarning("plugin-scan-cache: the descriptor half of this case is UNEXERCISED here: %s",
				PluginModuleHostSkipMessage);
		}

		browser.hide();
	}

	//! A live plugin instance owns its module after a rescan replaces PluginInfo.
	void testPluginInstanceRetainsLibraryAcrossRescan()
	{
		using namespace lmms;

		if (!pluginModuleCopied()) { QSKIP("no built tripleoscillator module to scan"); }
		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }

		Engine::init(true);
		struct EngineShutdown
		{
			bool active = true;
			~EngineShutdown() { if (active) { Engine::destroy(); } }
			void shutdown() { Engine::destroy(); active = false; }
		} engineShutdown;
		QDir::setSearchPaths("plugins", QStringList{m_pluginDir->path()});
		auto* factory = getPluginFactory();
		factory->discoverPlugins();
		PluginFactory::PluginInfo info = factory->pluginInfo("tripleoscillator");
		QVERIFY(!info.isNull());
		std::weak_ptr<QLibrary> library = info.library;
		info.library.reset();

		auto track = std::make_unique<InstrumentTrack>(Engine::getSong());
		auto instance = std::unique_ptr<Plugin>(Plugin::instantiate(QStringLiteral("tripleoscillator"), track.get(), nullptr));
		QVERIFY(instance != nullptr);
		factory->discoverPlugins();
		QVERIFY2(!library.expired(), "a live plugin instance must keep its code module loaded after rescan");

		instance.reset();
		QVERIFY2(library.expired(), "the instance's module reference must be released with the instance");

		track.reset();
		engineShutdown.shutdown();
		const QString workingDir = ConfigManager::inst()->workingDir();
		QVERIFY2(!workingDir.isEmpty(), "ConfigManager::inst() must recreate the manager after Engine::destroy()");
	}

	/*!
	 * Q050-157: the whole user path on one cache-served effect. The scan serves the
	 * Amplifier's descriptor from the cache; the effect is created on the master
	 * channel the way EffectChain::loadSettings() and the effect browser create it -
	 * with a plug-in key, which Plugin::instantiateWithKey() points at the
	 * factory's descriptor, and an effect keeps that key for its whole life. Rescan
	 * then runs twice (each run retires the store the key's descriptor lives in),
	 * the live effect's key is read and the project saved, the project reloads
	 * (releasing the old effect), and one more rescan runs with nothing holding the
	 * old descriptor. Built with WANT_DEBUG_ASAN=ON this is the ASan reproducer: a
	 * rescan that freed the store under the live effect makes the key reads below a
	 * heap-use-after-free and ASan aborts the process.
	 */
	void testCacheServedEffectSurvivesRescanAndSave()
	{
		using namespace lmms;

		if (!testHostCanLoadPluginModules()) { QSKIP(PluginModuleHostSkipMessage); }
		const QFileInfo built(QDir(QStringLiteral(LMMS_TEST_SCAN_PLUGIN_DIR)).filePath(QLatin1String(effectModuleFileName())));
		if (!built.exists()) { QSKIP("no built amplifier module to scan"); }
		QTemporaryDir effectDir(QDir::tempPath() + "/zene-scan-effect-XXXXXX");
		QVERIFY(effectDir.isValid());
		const QString modulePath = effectDir.filePath(QLatin1String(effectModuleFileName()));
		QVERIFY(QFile::copy(built.absoluteFilePath(), modulePath));

		// A cache record for the copy, carrying a display name only the cache can
		// supply: a key showing it was built from the cache-served descriptor.
		const QFileInfo file(modulePath);
		PluginScanRecord record = recordFor(file.absoluteFilePath(), PluginScanRecord::Status::HasDescriptor);
		record.size = file.size();
		record.mtimeMs = file.lastModified().toMSecsSinceEpoch();
		record.name = QStringLiteral("amplifier");
		record.displayName = QStringLiteral("Cached generation 1");
		record.description = QStringLiteral("cache-served lifetime fixture");
		record.author = QStringLiteral("Zene Studio test");
		record.logoName = QStringLiteral("zene-plugin-logo");
		record.version = 0x0100;
		record.type = static_cast<int>(Plugin::Type::Effect);
		record.hasSubPluginFeatures = false;
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cachePath("served-effect-rescan-save").toLocal8Bit());

		Engine::init(true);
		struct EngineShutdown
		{
			bool active = true;
			~EngineShutdown() { if (active) { Engine::destroy(); } }
			void shutdown() { Engine::destroy(); active = false; }
		} engineShutdown;
		Engine::audioEngine()->audioDev()->stopProcessing();
		// Pinned after Engine::init(), which sets the plugin search paths itself.
		QDir::setSearchPaths("plugins", QStringList{effectDir.path()});
		// The engine's factory is the process-wide one, so its cache file may be the
		// one an earlier slot named; the record goes into whichever file it reads.
		PluginFactory* factory = getPluginFactory();
		const QString cacheFile = factory->scanCache().filePath();
		QVERIFY2(!cacheFile.isEmpty(), "the factory's scan cache must be persistent");
		auto seedCache = [&cacheFile](const PluginScanRecord& r) {
			PluginScanCache cache(cacheFile);
			cache.load();
			cache.store(r);
			return cache.save();
		};
		QVERIFY(seedCache(record));
		factory->discoverPlugins();
		QCOMPARE(factory->scanStats().candidateFiles, 1);
		QCOMPARE(factory->scanStats().servedFromCache, 1);
		QCOMPARE(factory->scanStats().scanned, 0);
		const Plugin::Descriptor* served = factory->pluginInfo("amplifier").descriptor;
		QVERIFY(served != nullptr);

		Song* song = Engine::getSong();
		EffectChain& chain = Engine::mixer()->mixerChannel(0)->m_fxChain;
		// A project's <key> element carries no descriptor; instantiateWithKey fills it in.
		Plugin::Descriptor::SubPluginFeatures::Key projectKey;
		Effect* effect = Effect::instantiate(QStringLiteral("amplifier"), &chain, &projectKey);
		QVERIFY(effect != nullptr);
		chain.appendEffect(effect);
		QVERIFY2(effect->key().desc == served, "the effect's key must hold the cache-served descriptor");
		QCOMPARE(effect->key().displayName(), record.displayName);

		// Rescan twice from a changed cache, through the commands the Plug-in Modules
		// list's "Rescan" and "Rescan in Background" items dispatch: the synchronous
		// run retires the store holding `served`, the background run's commit
		// retires its replacement.
		ControlRegistry::setReady(true);
		PluginScanRecord next = record;
		next.displayName = QStringLiteral("Cached generation 2");
		QVERIFY(seedCache(next));
		const ControlResult rescanned = ControlRegistry::instance()->invoke(QStringLiteral("plugin.rescan"));
		QVERIFY2(rescanned.ok, qPrintable(rescanned.errorMessage));
		const ControlResult started = ControlRegistry::instance()->invoke(QStringLiteral("plugin.scan_start"));
		QVERIFY2(started.ok, qPrintable(started.errorMessage));
		QTRY_VERIFY_WITH_TIMEOUT(!factory->backgroundScanActive(), 10000);
		QCOMPARE(factory->backgroundScanStatus().outcome, QStringLiteral("done"));
		const Plugin::Descriptor* current = factory->pluginInfo("amplifier").descriptor;
		QVERIFY(current != nullptr && current != served);
		QCOMPARE(QString::fromUtf8(current->displayName), next.displayName);

		// The live effect still reads the descriptor its key holds, and the project saves.
		QVERIFY(effect->key().desc == served);
		QCOMPARE(QString::fromUtf8(effect->key().desc->name), QStringLiteral("amplifier"));
		QCOMPARE(effect->key().displayName(), record.displayName);
		QCOMPARE(effect->key().description(), record.description);
		QCOMPARE(QString::fromUtf8(effect->key().desc->author), record.author);
		QVERIFY(effect->key().logo() != nullptr);
		const QString project = m_cacheDir->filePath(QStringLiteral("served-effect-rescan-save.mmp"));
		const ControlResult savedResult = ControlRegistry::instance()->invoke(QStringLiteral("project.save"),
			QJsonObject{{QStringLiteral("path"), project}, {QStringLiteral("format"), QStringLiteral("legacy")}});
		QVERIFY2(savedResult.ok, qPrintable(savedResult.errorMessage));
		QFile saved(project);
		QVERIFY(saved.open(QIODevice::ReadOnly));
		const QByteArray xml = saved.readAll();
		saved.close();
		QVERIFY2(xml.contains("<effect") && xml.contains("name=\"amplifier\""),
			"the saved project must carry the live effect");

		// The saved project loads back onto the current catalogue (the old effect is
		// released), and a rescan with nothing holding the old descriptor is safe.
		song->loadProject(project);
		const EffectChain& reloaded = Engine::mixer()->mixerChannel(0)->m_fxChain;
		QCOMPARE(reloaded.effects().size(), 1);
		QVERIFY2(reloaded.effects().front()->key().desc == current,
			"the reloaded effect takes the current descriptor");
		song->clearProject();
		QVERIFY(ControlRegistry::instance()->invoke(QStringLiteral("plugin.rescan")).ok);
		QVERIFY(!factory->pluginInfo("amplifier").isNull());
		ControlRegistry::setReady(false);
		engineShutdown.shutdown();
	}

	/*! A full scan that loads an LV2 host module must not crash when the Engine was
	 *  never initialized, so `Engine::getLv2Manager()` is null: the module's
	 *  descriptor carries SubPluginFeatures, and PluginFactory::appendLoadedPlugin()
	 *  calls Lv2SubPluginFeatures::listSubPluginKeys(), which dereferenced that null
	 *  manager (SEGFAULT, src/core/lv2/Lv2SubPluginFeatures.cpp:253). The rule it now
	 *  follows is the one the sibling catalogue walk states
	 *  (src/core/ControlDeviceHosted.cpp:264-266): a missing manager means "no LV2
	 *  devices". Load-bearing: without the guard the PROCESS dies here, not just an
	 *  assertion.
	 */
	void testFullScanOfAnLv2ModuleWithoutAManagerDoesNotCrash()
	{
#ifdef LMMS_HAVE_LV2
#	ifdef LMMS_BUILD_WIN32
		QSKIP(PluginModuleHostSkipMessage);
#	else
		using namespace lmms;
		// The LV2 host module is the file that reaches the call; without it this build
		// cannot exercise the path, and passing quietly would be a lie.
		const QString module = QDir(QStringLiteral(LMMS_TEST_SCAN_PLUGIN_DIR))
			.filePath(QStringLiteral("liblv2instrument.so"));
		QVERIFY2(QFileInfo::exists(module), "PluginScanCacheTest must build the LV2 host module it scans");
		// The pre-condition this regression is about: no Engine::init() in this host.
		QVERIFY2(Engine::getLv2Manager() == nullptr,
			"this host must not have initialized the LV2 manager");
		qputenv("LMMS_PLUGIN_SCAN_CACHE", cachePath("lv2").toLocal8Bit());
		QDir::setSearchPaths("plugins", QStringList{QStringLiteral(LMMS_TEST_SCAN_PLUGIN_DIR)});
		PluginFactory factory;
		QVERIFY2(factory.scanStats().candidateFiles >= 1,
			"the scan must have walked this build's plugin directory");
		QVERIFY2(!factory.pluginInfo("lv2instrument").isNull(),
			qPrintable(QStringLiteral("the LV2 host module was not discovered: %1")
				.arg(factory.errorString("lv2instrument"))));
#	endif
#else
		QSKIP("this build has no LV2 support");
#endif
	}

private:
	QString cachePath(const QString& name) const { return m_cacheDir->filePath(name + ".json"); }
	QString pluginPath() const { return m_pluginDir->filePath(QLatin1String(moduleFileName())); }
	bool pluginModuleCopied() const { return QFileInfo::exists(pluginPath()); }

	/*! A complete HasDescriptor JSON record, exactly as recordToJson() writes
	    one: every descriptor field present. Tests mutate copies of it. */
	QJsonObject validDescriptorJson(const QString& path) const
	{
		QJsonObject obj;
		obj.insert(QStringLiteral("path"), path);
		obj.insert(QStringLiteral("size"), 10);
		obj.insert(QStringLiteral("mtime"), 20);
		obj.insert(QStringLiteral("status"), QStringLiteral("has-descriptor"));
		obj.insert(QStringLiteral("name"), QStringLiteral("validplug"));
		obj.insert(QStringLiteral("displayName"), QStringLiteral("Valid Plug"));
		obj.insert(QStringLiteral("description"), QStringLiteral("a valid descriptor record"));
		obj.insert(QStringLiteral("author"), QStringLiteral("Zene Studio test"));
		obj.insert(QStringLiteral("version"), 256);
		obj.insert(QStringLiteral("type"), 0);
		obj.insert(QStringLiteral("supportedFileTypes"), QStringLiteral(""));
		obj.insert(QStringLiteral("logoName"), QStringLiteral("validplug/logo"));
		obj.insert(QStringLiteral("logoHasInlinePixmap"), false);
		obj.insert(QStringLiteral("subPluginFeatures"), false);
		return obj;
	}

	/*! A minimal record for a path that need not exist. The enumeration tests
	 *  are about the records a cache HOLDS and the order they come back in, so
	 *  they need the fingerprint fields and a non-empty path (store() ignores a
	 *  record without one) and nothing else. */
	lmms::PluginScanRecord recordFor(const QString& path,
		lmms::PluginScanRecord::Status status) const
	{
		lmms::PluginScanRecord record;
		record.filePath = path;
		record.status = status;
		return record;
	}

	/*!
	 * Pin the plugin search path to the fixture directory and re-run the scan.
	 * Test assertions on candidate/served/scanned counts are only meaningful
	 * after this: the factory constructor has already scanned whatever the
	 * machine's default plugin directories contain.
	 *
	 * With \a coldCacheFile the cache file is deleted first, so this run is a
	 * first run (the search paths are process-global and persist across slots,
	 * which is why the constructor's own scan cannot be used as the "cold" step).
	 */
	void pinFixtureAndRescan(lmms::PluginFactory& factory, const QString& coldCacheFile = QString())
	{
		if (!coldCacheFile.isEmpty()) { QFile::remove(coldCacheFile); }
		QDir::setSearchPaths("plugins", QStringList{m_pluginDir->path()});
		factory.discoverPlugins();
	}

	/*!
	 * Keep the fixture out of the search paths until a test explicitly pins it:
	 * the list is process-global, so a factory constructor would otherwise
	 * scan the fixture before the scan the test is actually about (and warm
	 * the cache it is about to assert on).
	 */
	void hideFixtureFromSearchPaths() { QDir::setSearchPaths("plugins", QStringList{}); }

	QScopedPointer<QTemporaryDir> m_pluginDir;
	QScopedPointer<QTemporaryDir> m_cacheDir;
};

QTEST_MAIN(PluginScanCacheTest)
#include "PluginScanCacheTest.moc"
