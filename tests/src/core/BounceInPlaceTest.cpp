/*
 * BounceInPlaceTest.cpp - the trim half of a bounce, which is the half that can
 *                          be exercised without a render.
 *
 * BounceInPlace::renderTracks runs the product's own CLI render as a CHILD
 * PROCESS, so it cannot be driven from a test binary; trimWav is the piece the
 * range half of a bounce is made of, and its header says it is public for
 * exactly this reason. The fixture WAV is the byte-written one the browser
 * tests use, so the file under test is one libsndfile's assertions in those
 * tests already validate.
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

#include <QtTest>

#ifdef _WIN32
#include <filesystem>
#include <system_error>
#else
#include <csignal>
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <cstring>
#include <limits>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "BounceInPlace.h"
#include "BrowserTestSupport.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Song.h"
#include "TempoMap.h"
#include "Track.h"

#if defined(__linux__)
#include <dlfcn.h>
// libsndfile's include directory is private to lmmsobjs, so <sndfile.h> is not reachable from a test source:
// the two opaque types are forward-declared (C linkage carries no types, so the symbol still interposes).
struct sf_private_tag;
struct SF_INFO;
namespace
{
//! While set, sf_open behaves like libsndfile's narrow-path entry point on Windows, where the name goes
//! through the ANSI code page: a name with a byte outside ASCII arrives '?'-mangled and names no file.
bool s_narrowPathLikeWindows = false;
}
// The test executable's definition interposes the shared libsndfile's for every caller in this process.
extern "C" sf_private_tag* sf_open(const char* path, int mode, SF_INFO* info)
{
	using OpenFn = sf_private_tag* (*)(const char*, int, SF_INFO*);
	static const auto real = reinterpret_cast<OpenFn>(dlsym(RTLD_NEXT, "sf_open"));
	if (s_narrowPathLikeWindows)
	{
		for (const char* c = path; *c != '\0'; ++c)
		{
			if (static_cast<unsigned char>(*c) >= 0x80) { return nullptr; }
		}
	}
	return real(path, mode, info);
}
#endif

using namespace lmms;
using namespace browserfixture;

namespace
{
constexpr qint64 kFixtureFrames = 2048;

//! Arms the narrow-path simulation above for its lifetime; a no-op where the real narrow API is exercised.
struct NarrowPathLikeWindows
{
#if defined(__linux__)
	NarrowPathLikeWindows() { s_narrowPathLikeWindows = true; }
	~NarrowPathLikeWindows() { s_narrowPathLikeWindows = false; }
#else
	NarrowPathLikeWindows() {}
	~NarrowPathLikeWindows() {}
#endif
};

#ifndef _WIN32
//! Caps the size of any file this process writes, and ignores the SIGXFSZ that crossing the cap would raise,
//! so the write fails with an error instead (deterministic: no disk is filled, nothing is timed). Restores both.
class FileSizeCap
{
public:
	explicit FileSizeCap(rlim_t bytes)
	{
		m_applied = getrlimit(RLIMIT_FSIZE, &m_saved) == 0;
		m_previous = std::signal(SIGXFSZ, SIG_IGN);
		if (!m_applied) { return; }
		rlimit capped = m_saved;
		capped.rlim_cur = bytes;
		m_applied = setrlimit(RLIMIT_FSIZE, &capped) == 0;
	}
	~FileSizeCap()
	{
		if (m_applied) { setrlimit(RLIMIT_FSIZE, &m_saved); }
		std::signal(SIGXFSZ, m_previous);
	}
	bool applied() const { return m_applied; }

private:
	rlimit m_saved{};
	bool m_applied = false;
	void (*m_previous)(int) = SIG_DFL;
};
#endif

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The stand-in for `zene render <project> -o <out> ...`.
int fakeRender(int argc, char** argv)
{
	QString out;
	for (int i = 1; i + 1 < argc; ++i)
	{
		if (std::strcmp(argv[i], "-o") == 0) { out = QString::fromLocal8Bit(argv[i + 1]); }
	}
	if (qEnvironmentVariableIsSet("ZENE_FAKE_RENDER_PARTIAL"))
	{
		QFile partial(out);
		if (partial.open(QIODevice::WriteOnly | QIODevice::Truncate)) { partial.write("partial render"); }
		return 3;
	}
	return writeWave(out, WaveSpec()) ? 0 : 4;
}

//! An instrument track holding one clip (a bounce of a track with no clip is refused).
Track* trackWithClip(const QString& name)
{
	Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
	track->setName(name);
	track->createClip(TimePos(0));
	return track;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(bytes) == bytes.size();
}

QByteArray readFile(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

int trackCount() { return static_cast<int>(Engine::getSong()->tracks().size()); }
}

class BounceInPlaceTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	QString out(const QString& name) const { return QDir(m_dir.path()).filePath(name); }

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		qunsetenv("ZENE_FAKE_RENDER_PARTIAL");
		Engine::getSong()->clearProject();
	}

	//! A render that dies after writing part of its output leaves an existing destination untouched.
	void failedBounceKeepsAnExistingDestination()
	{
		Track* source = trackWithClip(QStringLiteral("Lead"));
		const QString id = control::trackIdOf(source);
		const QString wav = out(QStringLiteral("existing.wav"));
		QVERIFY(writeFile(wav, "previous output"));
		const int before = trackCount();

		qputenv("ZENE_FAKE_RENDER_PARTIAL", "1");
		const ControlResult landed = run(QStringLiteral("bounce.land"), {{QStringLiteral("track"), id}, {QStringLiteral("out"), wav}});
		qunsetenv("ZENE_FAKE_RENDER_PARTIAL");

		QCOMPARE(landed.errorKind, ControlErrorKind::Refused);
		QVERIFY2(landed.errorMessage.contains(QStringLiteral("render failed")), qPrintable(landed.errorMessage));
		QCOMPARE(trackCount(), before);
		QCOMPARE(readFile(wav), QByteArray("previous output"));
		QCOMPARE(QDir(QFileInfo(wav).absolutePath()).entryList({QStringLiteral("existing.wav.part.*")}, QDir::Files), QStringList());
	}

	//! The positive control: a successful bounce replaces the existing destination and leaves no staging debris.
	void successfulBounceReplacesAnExistingDestination()
	{
		Track* source = trackWithClip(QStringLiteral("Lead"));
		const QString id = control::trackIdOf(source);
		const QString wav = out(QStringLiteral("replace.wav"));
		QVERIFY(writeFile(wav, "previous output"));

		const ControlResult landed = run(QStringLiteral("bounce.land"), {{QStringLiteral("track"), id}, {QStringLiteral("out"), wav}});
		QVERIFY2(landed.ok, qPrintable(landed.errorMessage));
		QVERIFY(BounceInPlace::wavFrameCount(wav) > 0);
		QVERIFY(readFile(wav) != QByteArray("previous output"));
		QCOMPARE(QDir(QFileInfo(wav).absolutePath()).entryList({QStringLiteral("replace.wav.part.*")}, QDir::Files), QStringList());
	}

	/*! The install path's own failure branch: when the previous output CAN be put back, nothing about the
	 *  contract changes - the old bytes are at the destination again, the state is cleared and the verdict is
	 *  the one the callers already match on.
	 */
	void failedInstallPutsThePreviousOutputBack()
	{
		BounceInPlace::PreparedRender prepared;
		prepared.outputPath = out(QStringLiteral("install.wav"));
		// Never written: rename() from a name that does not exist fails, which is the install failure.
		prepared.stagedPath = out(QStringLiteral("install.wav.part.missing.wav"));
		QVERIFY(writeFile(prepared.outputPath, "previous output"));

		QString error;
		QVERIFY2(!BounceInPlace::installPreparedOutput(&prepared, &error), "the install reported success");
		QCOMPARE(error, QStringLiteral("could not install the completed render"));
		QCOMPARE(readFile(prepared.outputPath), QByteArray("previous output"));
		QVERIFY2(prepared.backupPath.isEmpty(), "a completed restore left the backup name behind");
		QVERIFY(!prepared.replacedPrevious);
		QVERIFY(!prepared.installed);
		// Nothing was left beside the destination either.
		QCOMPARE(QDir(QFileInfo(prepared.outputPath).absolutePath())
				 .entryList({QStringLiteral("install.wav.backup.*")}, QDir::Files),
			QStringList());
	}

	/*! A rollback that cannot happen must not lose the previous output. It removes the new render first and
	 *  puts the preserved take back; while either step cannot be done, the backup path and the replacement
	 *  flag have to survive, because they are the only record of where the previous output is - clearing
	 *  them left the old take under `<out>.backup.<uuid>` with nobody knowing the name, and the retry below
	 *  could never happen.
	 *
	 *  The failure is forced with a NON-EMPTY DIRECTORY at the destination: QFile::remove cannot remove it,
	 *  so the rollback reports that the render could not be removed and keeps the installed flag, on Linux,
	 *  macOS and Windows alike. No second process, no thread and no timing is involved. Clearing it is the
	 *  same fix a user makes before retrying.
	 */
	void rollbackKeepsThePreviousOutputWhenItCannotBePutBack()
	{
		BounceInPlace::PreparedRender prepared;
		prepared.outputPath = out(QStringLiteral("keep.wav"));
		prepared.stagedPath = out(QStringLiteral("keep.wav.part.staged.wav"));
		QVERIFY(writeFile(prepared.outputPath, "previous output"));
		QVERIFY(writeFile(prepared.stagedPath, "new render"));

		QString error;
		QVERIFY2(BounceInPlace::installPreparedOutput(&prepared, &error), qPrintable(error));
		QVERIFY(prepared.installed);
		QVERIFY(prepared.replacedPrevious);
		QVERIFY(!prepared.backupPath.isEmpty());
		QCOMPARE(readFile(prepared.outputPath), QByteArray("new render"));

		// Block the destination: a non-empty directory cannot be replaced by the restored file, and it
		// cannot be removed either, so the installed render is still there and stays marked installed.
		QVERIFY(QFile::remove(prepared.outputPath));
		QVERIFY(QDir().mkpath(prepared.outputPath));
		QVERIFY(writeFile(QDir(prepared.outputPath).filePath(QStringLiteral("blocker")), "x"));

		QVERIFY2(!BounceInPlace::rollbackPreparedOutput(&prepared, &error), "the rollback removed a directory");
		QVERIFY2(error.contains(prepared.outputPath), qPrintable(error));
		QVERIFY2(prepared.installed, "the render is still at the destination, so the rollback must keep the flag");
		QVERIFY2(!prepared.backupPath.isEmpty(), "the rollback forgot where the previous output went");
		QVERIFY2(prepared.replacedPrevious, "the rollback forgot that the output had been replaced");
		QCOMPARE(readFile(prepared.backupPath), QByteArray("previous output"));

		// The destination is usable again: the retained state is enough to put the previous output back.
		QVERIFY(QDir(prepared.outputPath).removeRecursively());
		error.clear();
		QVERIFY2(BounceInPlace::rollbackPreparedOutput(&prepared, &error), qPrintable(error));

		QCOMPARE(readFile(prepared.outputPath), QByteArray("previous output"));
		QVERIFY(prepared.backupPath.isEmpty());
		QVERIFY(!prepared.replacedPrevious);
		QVERIFY(!prepared.installed);
	}

	/*! A retry must not delete a file that appeared at the destination after a failed rollback. The
	 *  render is removed first, so the flag that arms that removal has to go with it: when the restore
	 *  then cannot happen, a file written at the destination since belongs to the user, and the retry
	 *  has to refuse to overwrite it while still naming the backup that holds the previous output.
	 *
	 *  Both states are made with the filesystem alone - the preserved take is missing, then a plain
	 *  file stands where it should go - so there is no second process, no thread and no timing. */
	void retryAfterAFailedRestoreKeepsAFileCreatedSince()
	{
		BounceInPlace::PreparedRender prepared;
		prepared.outputPath = out(QStringLiteral("late.wav"));
		prepared.stagedPath = out(QStringLiteral("late.wav.part.staged.wav"));
		QVERIFY(writeFile(prepared.outputPath, "previous output"));
		QVERIFY(writeFile(prepared.stagedPath, "new render"));

		QString error;
		QVERIFY2(BounceInPlace::installPreparedOutput(&prepared, &error), qPrintable(error));
		QVERIFY(prepared.installed);
		QVERIFY(prepared.replacedPrevious);
		const QString backup = prepared.backupPath;
		QVERIFY(!backup.isEmpty());

		// The preserved take is not there any more, so the restore cannot happen; the render still goes.
		QVERIFY(QFile::remove(backup));
		QVERIFY2(!BounceInPlace::rollbackPreparedOutput(&prepared, &error), "the rollback reported a restore");
		QVERIFY2(error.contains(backup), qPrintable(error));
		QVERIFY2(!prepared.installed, "the render was removed, so the rollback must not claim it is installed");
		QVERIFY(prepared.replacedPrevious);
		QCOMPARE(prepared.backupPath, backup);

		// Work written at the destination after the failure is not ours: the retry must keep it.
		QVERIFY(writeFile(prepared.outputPath, "written after the failure"));
		error.clear();
		QVERIFY2(!BounceInPlace::rollbackPreparedOutput(&prepared, &error), "the retry reported a restore");
		QCOMPARE(readFile(prepared.outputPath), QByteArray("written after the failure"));
		QVERIFY2(error.contains(prepared.outputPath), qPrintable(error));
		QVERIFY2(error.contains(backup), qPrintable(error));
		QVERIFY(prepared.replacedPrevious);
		QCOMPARE(prepared.backupPath, backup);

		// With the take back where the value object names it, the retained state restores it.
		QVERIFY(writeFile(backup, "previous output"));
		QVERIFY(QFile::remove(prepared.outputPath));
		error.clear();
		QVERIFY2(BounceInPlace::rollbackPreparedOutput(&prepared, &error), qPrintable(error));
		QCOMPARE(readFile(prepared.outputPath), QByteArray("previous output"));
		QVERIFY(prepared.backupPath.isEmpty());
		QVERIFY(!prepared.replacedPrevious);
	}

	void outputPathAbsoluteSyntaxFollowsThePlatform()
	{
#ifdef Q_OS_WIN
		QVERIFY(BounceInPlace::isAbsoluteOutputPath(QStringLiteral("C:/Bounces/track.wav")));
		QVERIFY(BounceInPlace::isAbsoluteOutputPath(QStringLiteral("\\\\server\\share\\track.wav")));
#else
		QVERIFY(BounceInPlace::isAbsoluteOutputPath(QStringLiteral("/tmp/track.wav")));
		QVERIFY(!BounceInPlace::isAbsoluteOutputPath(QStringLiteral("relative/track.wav")));
#endif
	}

	//! The trim itself: a range of the source, copied to another file, and the
	//! window clamped to what the source actually has. This is the positive
	//! control - a guard that refuses a self-trim must not refuse a real one.
	void trimWavCopiesTheRangeToAnotherFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = QDir(dir.path()).filePath(QStringLiteral("source.wav"));
		QVERIFY(writeWave(source, WaveSpec()));

		const QString target = QDir(dir.path()).filePath(QStringLiteral("range.wav"));
		qint64 written = -1;
		QString error;
		QVERIFY2(BounceInPlace::trimWav(source, target, 512, 1024, &written, &error),
			qPrintable(error));
		QVERIFY(error.isEmpty());
		QCOMPARE(written, qint64(1024));
		QCOMPARE(BounceInPlace::wavFrameCount(target), qint64(1024));
		// The source is untouched by a trim to somewhere else.
		QCOMPARE(BounceInPlace::wavFrameCount(source), kFixtureFrames);
	}

	//! A path no single Windows ANSI code page covers (Greek, Japanese and Latin-1 together) still opens: the
	//! frame count and the trim reach the file by its real name, not by a narrowed copy of it. On Linux a guard
	//! simulates the Windows narrow path API (sf_open refuses any name with a non-ASCII byte) around the calls
	//! under test; on Windows the real API is exercised.
	void framesAndTrimOpenAPathOutsideAnyCodePage()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString src = QDir(dir.path()).filePath(QString::fromUtf8("render-Ωμέγα-日本語-ü.wav"));
		QVERIFY(writeWave(src, WaveSpec()));
		const NarrowPathLikeWindows narrowPath;
		QCOMPARE(BounceInPlace::wavFrameCount(src), kFixtureFrames);

		const QString target = QDir(dir.path()).filePath(QString::fromUtf8("trimmed-Ωμέγα-日本語.wav"));
		qint64 written = -1;
		QString error;
		QVERIFY2(BounceInPlace::trimWav(src, target, 512, 1024, &written, &error), qPrintable(error));
		QCOMPARE(written, qint64(1024));
		QCOMPARE(BounceInPlace::wavFrameCount(target), qint64(1024));
	}

	/*! Trimming a file ONTO ITSELF: the source is opened for reading and the
	 *  target is then opened for writing, which truncates the very file still
	 *  being read. The call cannot recover the audio, so it has to refuse
	 *  instead - and it has to refuse WITHOUT touching the file, because the
	 *  caller asked for a copy and lost the original otherwise.
	 */
	void trimWavRefusesToWriteOntoItsOwnSource()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = QDir(dir.path()).filePath(QStringLiteral("source.wav"));
		QVERIFY(writeWave(source, WaveSpec()));
		const QString before = BounceInPlace::sha256OfFile(source);
		QVERIFY(!before.isEmpty());

		qint64 written = -1;
		QString error;
		QVERIFY2(!BounceInPlace::trimWav(source, source, 0, 1024, &written, &error),
			"trimming a WAV onto itself reported success");
		QVERIFY2(!error.isEmpty(), "the refusal carried no reason");
		QCOMPARE(written, qint64(0));
		// The source audio is still there: not truncated, not rewritten.
		QCOMPARE(BounceInPlace::wavFrameCount(source), kFixtureFrames);
		QCOMPARE(BounceInPlace::sha256OfFile(source), before);
	}

	/*! The same file reached by a DIFFERENT name is still the same file: a
	 *  relative path, a "./" spelling or a symlink resolve to the one file
	 *  libsndfile would truncate. Unix-only, because on Windows QFile::link
	 *  writes a .lnk shortcut, which is a different object.
	 */
	void trimWavRefusesASymlinkThatNamesTheSource()
	{
#ifndef Q_OS_UNIX
		QSKIP("symlinks are exercised on Unix only: QFile::link writes a .lnk shortcut on Windows");
#else
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = QDir(dir.path()).filePath(QStringLiteral("source.wav"));
		QVERIFY(writeWave(source, WaveSpec()));
		const QString before = BounceInPlace::sha256OfFile(source);

		const QString link = QDir(dir.path()).filePath(QStringLiteral("link.wav"));
		QFile::link(source, link);
		QVERIFY2(QFileInfo(link).isSymLink(), "the fixture symlink was not created");

		qint64 written = -1;
		QString error;
		QVERIFY2(!BounceInPlace::trimWav(source, link, 0, 1024, &written, &error),
			"trimming onto a symlink of the source reported success");
		QVERIFY(!error.isEmpty());
		QCOMPARE(BounceInPlace::sha256OfFile(source), before);
		QCOMPARE(BounceInPlace::wavFrameCount(source), kFixtureFrames);
#endif
	}

	/*! A HARD link is a second name for the same inode: its canonical path is its
	 *  own, so a path comparison alone lets the trim open it for writing and
	 *  truncate the audio still being read. std::filesystem::create_hard_link
	 *  works on Unix and NTFS alike; a filesystem that refuses it is skipped.
	 */
	void trimWavRefusesAHardLinkOfTheSource()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = QDir(dir.path()).filePath(QStringLiteral("source.wav"));
		QVERIFY(writeWave(source, WaveSpec()));
		const QString before = BounceInPlace::sha256OfFile(source);
		QVERIFY(!before.isEmpty());

		const QString link = QDir(dir.path()).filePath(QStringLiteral("hardlink.wav"));
#ifdef _WIN32
		std::error_code ec;
		std::filesystem::create_hard_link(source.toLocal8Bit().constData(), link.toLocal8Bit().constData(), ec);
		const bool linked = !ec;
#else
		// link(2): std::filesystem is unavailable below the macOS 10.15 deployment target of the hosted macos-x86_64 job.
		const bool linked = ::link(QFile::encodeName(source).constData(), QFile::encodeName(link).constData()) == 0;
#endif
		if (!linked) { QSKIP("this filesystem cannot make a hard link, so the case cannot be exercised here"); }

		qint64 written = -1;
		QString error;
		QVERIFY2(!BounceInPlace::trimWav(source, link, 0, 1024, &written, &error),
			"trimming onto a hard link of the source reported success");
		QVERIFY2(!error.isEmpty(), "the refusal carried no reason");
		QCOMPARE(written, qint64(0));
		QCOMPARE(BounceInPlace::sha256OfFile(source), before);
		QCOMPARE(BounceInPlace::wavFrameCount(source), kFixtureFrames);
	}

	/*! A trim that fails PART WAY must leave an existing target as it was. The target used to be opened for
	 *  writing straight away, which truncates it, so a write that then failed (a full disk, a quota) left
	 *  the previous good file destroyed and a partial one in its place. The failure is forced by capping the
	 *  file size the process may write (RLIMIT_FSIZE), which makes the copy fail deterministically after the
	 *  target has been opened. Unix-only, as the cap is a POSIX limit.
	 */
	void trimWavFailureLeavesAnExistingTargetIntact()
	{
#ifdef _WIN32
		QSKIP("the write failure is forced with RLIMIT_FSIZE, which is POSIX only");
#else
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = QDir(dir.path()).filePath(QStringLiteral("source.wav"));
		const QString target = QDir(dir.path()).filePath(QStringLiteral("range.wav"));
		QVERIFY(writeWave(source, WaveSpec()));
		QVERIFY(writeWave(target, WaveSpec()));
		const QString before = BounceInPlace::sha256OfFile(target);
		QVERIFY(!before.isEmpty());

		bool trimmed = true;
		QString error;
		qint64 written = -1;
		{
			FileSizeCap cap(1024);
			QVERIFY2(cap.applied(), "could not cap the file size");
			trimmed = BounceInPlace::trimWav(source, target, 0, kFixtureFrames, &written, &error);
		}
		QVERIFY2(!trimmed, "the trim reported success although the write was capped");
		QVERIFY2(!error.isEmpty(), "the failure carried no reason");
		QCOMPARE(BounceInPlace::sha256OfFile(target), before);
		QCOMPARE(BounceInPlace::wavFrameCount(target), kFixtureFrames);
		// No half-written sibling is left behind either.
		QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 2);
#endif
	}

	/*! The tick span from INT32_MIN to INT32_MAX is 2^32 - 1, which a tick_t cannot hold: the subtraction
	 *  used to happen in tick_t before the frame conversion, so it wrapped to -1 tick (undefined behaviour
	 *  in the signed form). The span must come out as its full frame count, and the reverse span as the
	 *  negated count. Ordinary ticks are unchanged, bit for bit.
	 */
	void framesBetweenTicksSpansTheWholeTickRange()
	{
		constexpr float framesPerTick = 100.0f;
		const TempoMap inactive;
		constexpr tick_t lowest = std::numeric_limits<tick_t>::min();
		constexpr tick_t highest = std::numeric_limits<tick_t>::max();
		constexpr double span = 4294967295.0;  // highest - lowest, exactly
		const double expected = span * framesPerTick;

		const double forward = BounceInPlace::framesBetweenTicks(lowest, highest, framesPerTick, inactive, 120, 44100);
		QVERIFY2(forward > 0.0, qPrintable(QString::number(forward)));
		QVERIFY2(std::abs(forward - expected) <= expected * 1e-6, qPrintable(QString::number(forward)));

		const double backward = BounceInPlace::framesBetweenTicks(highest, lowest, framesPerTick, inactive, 120, 44100);
		QVERIFY2(backward < 0.0, qPrintable(QString::number(backward)));
		QVERIFY2(std::abs(backward + expected) <= expected * 1e-6, qPrintable(QString::number(backward)));

		QCOMPARE(BounceInPlace::framesBetweenTicks(24, 120, framesPerTick, inactive, 120, 44100), 96.0 * framesPerTick);
	}

	/*! Ordinary audio is unchanged: a 2048-frame whole-track render at the engine's default rate and
	 *  tempo still ends where the same rounded division puts it (2048 / 393.75 = 5.2 ticks).
	 */
	void finishedRenderRangeIsUnchangedForOrdinaryAudio()
	{
		constexpr int sampleRate = 44100;
		const float framesPerTick = Engine::framesPerTick(sampleRate);
		const QString render = out(QStringLiteral("ordinary.wav"));
		WaveSpec spec;
		spec.sampleRate = sampleRate;
		QVERIFY(writeWave(render, spec));

		BounceInPlace::PreparedRender prepared;
		prepared.renderPath = render;  // untrimmed: the child's output IS the staged file
		prepared.stagedPath = render;
		prepared.outputPath = out(QStringLiteral("ordinary-out.wav"));
		prepared.sampleRate = sampleRate;
		prepared.framesPerTick = framesPerTick;

		QString error;
		const BounceInPlace::Result rendered = BounceInPlace::finishPreparedRender(prepared, &error);
		QVERIFY2(rendered.ok, qPrintable(error));
		QCOMPARE(rendered.frames, kFixtureFrames);
		QCOMPARE(rendered.sampleRate, sampleRate);
		QCOMPARE(rendered.range.start, tick_t(0));
		QCOMPARE(rendered.range.end, tick_t(5));
	}

	/*! A render whose audio outlasts the tick range used to narrow its duration to `tick_t` and add it
	 *  to the range start, so `Result::range.end` came back NEGATIVE - a range that ends before the tick
	 *  it was measured from. It must saturate at the last tick instead.
	 *
	 *  Every input is the one prepareRenderTracks() builds for the configuration below: `framesPerTick`
	 *  is Engine::framesPerTick() itself, the frame window of the trimmed case is framesBetweenTicks()'
	 *  own answer, and the frame count is MEASURED from the written file. Only the child render is
	 *  replaced by a file of that length, which is the seam the header documents for a test:
	 *  finishPreparedRender() contains no Engine or Track access.
	 */
	void finishedRenderKeepsItsRangeInsideTheTickRange()
	{
		Engine::getSong()->setTempo(MaxTempo);  // clearProject() resets it before the next slot
		// prepareRenderTracks() accepts any sample rate above zero: at the slowest one the engine
		// allows, a frame is worth many ticks.
		constexpr int sampleRate = 1;
		const float framesPerTick = Engine::framesPerTick(sampleRate);
		QVERIFY2(framesPerTick > 0.0f, "the engine reported no frames per tick");
		constexpr tick_t lastTick = std::numeric_limits<tick_t>::max();

		// A little more audio than the whole tick range holds.
		const qint64 renderedFrames =
			static_cast<qint64>(std::ceil(static_cast<double>(lastTick) * framesPerTick)) + 1024;
		QVERIFY(renderedFrames > 0 && renderedFrames < std::numeric_limits<int>::max());
		WaveSpec spec;
		spec.sampleRate = sampleRate;
		spec.channels = 1;
		spec.frames = static_cast<int>(renderedFrames);
		spec.burstFrames = 0;
		const QString render = out(QStringLiteral("over-long.wav"));
		QVERIFY2(writeWave(render, spec), "could not write the long render fixture");
		QCOMPARE(BounceInPlace::wavFrameCount(render), renderedFrames);

		BounceInPlace::PreparedRender prepared;
		prepared.renderPath = render;
		prepared.stagedPath = render;
		prepared.outputPath = out(QStringLiteral("over-long-out.wav"));
		prepared.sampleRate = sampleRate;
		prepared.framesPerTick = framesPerTick;
		prepared.globalTempo = MaxTempo;

		// The whole-track bounce starts at tick 0, so the narrowing alone is what used to wrap.
		QString error;
		const BounceInPlace::Result whole = BounceInPlace::finishPreparedRender(prepared, &error);
		QVERIFY2(whole.ok, qPrintable(error));
		QCOMPARE(whole.frames, renderedFrames);
		QCOMPARE(whole.range.start, tick_t(0));
		QVERIFY2(whole.range.end >= whole.range.start, qPrintable(QString::number(whole.range.end)));
		QCOMPARE(whole.range.end, lastTick);

		// The same conversion with a start of its own: a trimmed range at the tick limit whose rounded
		// duration pushes its end past the last tick.
		const TempoMap inactive;
		BounceInPlace::PreparedRender trimmed = prepared;
		trimmed.range.start = lastTick - 500;
		trimmed.range.end = lastTick;
		trimmed.trimmed = true;
		trimmed.stagedPath = out(QStringLiteral("over-long-trimmed.wav"));
		trimmed.startFrame = static_cast<qint64>(std::llround(BounceInPlace::framesBetweenTicks(
			0, trimmed.range.start, framesPerTick, inactive, MaxTempo, sampleRate)));
		trimmed.wantedFrames = static_cast<qint64>(std::llround(BounceInPlace::framesBetweenTicks(
			trimmed.range.start, trimmed.range.end, framesPerTick, inactive, MaxTempo, sampleRate)));
		QVERIFY2(trimmed.wantedFrames >= 1, qPrintable(QString::number(trimmed.wantedFrames)));
		QVERIFY2(trimmed.startFrame + trimmed.wantedFrames <= renderedFrames,
			qPrintable(QStringLiteral("%1 + %2 > %3")
				.arg(trimmed.startFrame).arg(trimmed.wantedFrames).arg(renderedFrames)));
		error.clear();
		const BounceInPlace::Result cut = BounceInPlace::finishPreparedRender(trimmed, &error);
		QVERIFY2(cut.ok, qPrintable(error));
		QCOMPARE(cut.range.start, trimmed.range.start);
		QVERIFY2(cut.range.end >= cut.range.start, qPrintable(QString::number(cut.range.end)));
		QCOMPARE(cut.range.end, lastTick);
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	BounceInPlaceTest test;
	return QTest::qExec(&test, argc, argv);
}
#include "BounceInPlaceTest.moc"
