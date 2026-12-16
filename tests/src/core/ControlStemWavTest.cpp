/*
 * ControlStemWavTest.cpp - the stem WAV writer's header and its refusals.
 *
 * stemWriteWavFile writes the float32 RIFF/WAVE a stem is delivered as. Its
 * byte rate is a 32-bit header field computed from the sample rate, and the
 * rate used to reach that arithmetic unchecked, as an int: a zero or negative
 * rate wrote a header that describes no real stream, and a rate whose byte rate
 * does not fit 32 bits wrapped silently. These tests pin the header of a valid
 * rate, the refusal of an unusable one (nothing is written and an existing file
 * is left as it was), and the exact boundary of what is accepted.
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

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <limits>
#include <memory>
#include <vector>

#include "ControlStemSupport.h"
#include "SampleBuffer.h"
#include "SampleFrame.h"

using namespace lmms;

namespace
{

//! The little-endian 32-bit field at \a offset of \a bytes.
quint32 fieldAt(const QByteArray& bytes, int offset)
{
	const auto byteAt = [&](int i) { return static_cast<quint32>(static_cast<quint8>(bytes.at(offset + i))); };
	return byteAt(0) | (byteAt(1) << 8) | (byteAt(2) << 16) | (byteAt(3) << 24);
}

//! Two frames of audio: the writer's payload is 2 * 8 bytes.
SampleBuffer twoFrames()
{
	static const std::vector<SampleFrame> data(2, SampleFrame(0.25f, -0.25f));
	return SampleBuffer(data.data(), data.size(), 44100);
}

//! A set of four stems that all hold \a frames frames.
StemSet fourStems(int frames)
{
	StemSet set;
	const std::vector<SampleFrame> data(static_cast<size_t>(frames), SampleFrame(0.5f, -0.5f));
	for (auto& stem : set)
	{
		stem = std::make_shared<const SampleBuffer>(data.data(), data.size(), 44100);
	}
	return set;
}

QString stemPath(const QTemporaryDir& dir, const char* name)
{
	return dir.filePath(QString::fromLatin1(name) + QStringLiteral(".wav"));
}

QByteArray readAll(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

//! Writes the three earlier-generation stems that precede vocals.
void writeOldGeneration(const QTemporaryDir& dir, const QByteArray& previous)
{
	for (const char* name : { "drums", "bass", "other" })
	{
		QFile file(stemPath(dir, name));
		QVERIFY(file.open(QIODevice::WriteOnly));
		QCOMPARE(file.write(previous), qint64(previous.size()));
	}
}

//! The three earlier files hold exactly \a previous, and nothing else is in \a dir.
void verifyOldGenerationKept(const QTemporaryDir& dir, const QByteArray& previous, const QStringList& others)
{
	for (const char* name : { "drums", "bass", "other" })
	{
		QCOMPARE(readAll(stemPath(dir, name)), previous);
	}
	QStringList expected = QStringList{ "bass.wav", "drums.wav", "other.wav" } + others;
	expected.sort();
	QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::Name), expected);
}

//! Files and a directory of the user's whose names are the ones an export might pick for its
//! staging and backup files. They must come out of every export exactly as they went in.
const QStringList kDecoyFiles{ "drums.wav.staging", "other.wav.staging", "vocals.wav.previous" };
const QString kDecoyDir = QStringLiteral("drums.wav.previous");
const QString kDecoyInner = QStringLiteral("keep.txt");
constexpr auto kExportEntries = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

void writeFile(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	QVERIFY(file.open(QIODevice::WriteOnly));
	QCOMPARE(file.write(bytes), qint64(bytes.size()));
}

void writeFourOldAndDecoys(const QTemporaryDir& dir, const QByteArray& previous)
{
	for (const char* name : { "drums", "bass", "other", "vocals" })
	{
		writeFile(stemPath(dir, name), previous);
	}
	for (const QString& name : kDecoyFiles)
	{
		writeFile(dir.filePath(name), "user " + name.toLatin1());
	}
	QVERIFY(QDir().mkdir(dir.filePath(kDecoyDir)));
	writeFile(dir.filePath(kDecoyDir + QLatin1Char('/') + kDecoyInner), "user data");
}

void verifyDecoys(const QTemporaryDir& dir)
{
	for (const QString& name : kDecoyFiles)
	{
		QCOMPARE(readAll(dir.filePath(name)), "user " + name.toLatin1());
	}
	QVERIFY(QFileInfo(dir.filePath(kDecoyDir)).isDir());
	QCOMPARE(readAll(dir.filePath(kDecoyDir + QLatin1Char('/') + kDecoyInner)), QByteArray("user data"));
}

//! Nothing in \a dir but the four stems and the decoys: no staging or backup file of the export.
void verifyOnlyStemsAndDecoys(const QTemporaryDir& dir)
{
	QStringList expected{ "bass.wav", "drums.wav", "other.wav", "vocals.wav", kDecoyDir };
	expected += kDecoyFiles;
	expected.sort();
	QCOMPARE(QDir(dir.path()).entryList(kExportEntries, QDir::Name), expected);
}

void verifyFourOld(const QTemporaryDir& dir, const QByteArray& previous)
{
	for (const char* name : { "drums", "bass", "other", "vocals" })
	{
		QCOMPARE(readAll(stemPath(dir, name)), previous);
	}
	verifyDecoys(dir);
	verifyOnlyStemsAndDecoys(dir);
}

//! Counts the operations of a set write and fails exactly the one numbered g_failAt.
int g_calls = 0;
int g_failAt = 0;

bool failingRename(const QString& from, const QString& to)
{
	return ++g_calls != g_failAt && QFile::rename(from, to);
}

QString g_otherBackup;
const QByteArray kBlockingFile("a file that appeared during publication");

bool blockThirdPublishAndRestore(const QString& from, const QString& to)
{
	++g_calls;
	if (g_calls == 5) { g_otherBackup = to; } // Third backup.
	if (g_calls == 6) { writeFile(to, kBlockingFile); } // Before third publish.
	return QFile::rename(from, to);
}

bool failingWrite(const QString& path, const SampleBuffer& buffer, int rate, QString* error)
{
	if (++g_calls == g_failAt)
	{
		*error = QStringLiteral("injected: no space left writing %1").arg(path);
		return false;
	}
	return control::stemWriteWavFile(path, buffer, rate, error);
}

//! Installs \a ops for the scope and restores the previous ones.
struct OpsScope
{
	explicit OpsScope(const control::StemSetFileOps& ops) : previous(control::stemSetFileOpsForTest(ops)) {}
	~OpsScope() { control::stemSetFileOpsForTest(previous); }
	control::StemSetFileOps previous;
};

//! Runs a four-stem set write over an earlier generation (plus decoys) with operation \a failAt
//! failing, and checks it was refused and left the earlier generation and the decoys whole.
void failedWriteKeepsEverything(const control::StemSetFileOps& ops, int failAt)
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QByteArray previous("the stem from before");
	writeFourOldAndDecoys(dir, previous);
	g_calls = 0;
	g_failAt = failAt;
	QString error;
	{
		const OpsScope scope(ops);
		QVERIFY(!control::stemWriteStemSet(fourStems(2), 44100, dir.path(), &error));
	}
	QVERIFY(!error.isEmpty());
	QVERIFY2(!error.contains(QLatin1String("is kept as")), qPrintable(error));
	verifyFourOld(dir, previous);
}

} // namespace

class ControlStemWavTest : public QObject
{
	Q_OBJECT

private slots:
	//! 44100 Hz: the 44-byte header the reference CLI writes, field by field.
	void aValidRateWritesTheReferenceHeader();
	//! Zero and negative rates are not rates: refused with a message, and an existing
	//! stem at the path is left as it was.
	void aZeroOrNegativeRateIsRefusedBeforeAnyWrite();
	//! A byte rate past 32 bits cannot be described: refused, and no file is created.
	void aByteRatePastThirtyTwoBitsIsRefusedBeforeAnyWrite();
	//! The largest rate whose byte rate still fits 32 bits is written, with that byte rate.
	void theLargestRepresentableRateIsWritten();
	//! A complete set is written as four files and nothing else.
	void aStemSetWritesFourFilesAndNoStagingFile();
	//! The fourth stem cannot be written (a directory holds its name): the three files of the
	//! earlier generation are untouched, not replaced by the new ones.
	void aFailedFourthStemLeavesTheEarlierGenerationWhole();
	//! The third stem is missing: nothing is replaced.
	void aMissingThirdStemLeavesTheEarlierGenerationWhole();
	//! The third staged write fails: nothing was published, no staging file is left, and the
	//! user's files named like staging and backup files are untouched.
	void aFailedStagedWriteKeepsTheEarlierGenerationAndTheUsersFiles();
	//! The backup rename of the third stem fails: its untouched original is not removed, and a
	//! directory named like the first stem's backup survives.
	void aFailedBackupRenameKeepsTheOriginalAndTheUsersFiles();
	//! The publish rename of the third stem fails after its backup was made: the earlier
	//! generation is restored whole.
	void aFailedPublishRenameRestoresTheEarlierGeneration();
	//! A newly occupied final path prevents restoration, so the backup is kept and reported.
	void anOccupiedFinalPathKeepsAndReportsTheBackup();
	//! A successful write replaces the four stems and leaves the user's look-alike files alone.
	void aSuccessfulWriteLeavesFilesNamedLikeItsTemporariesAlone();
};

void ControlStemWavTest::aValidRateWritesTheReferenceHeader()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("valid.wav"));

	QString error;
	QVERIFY2(control::stemWriteWavFile(path, twoFrames(), 44100, &error), qPrintable(error));

	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QByteArray bytes = file.readAll();
	QCOMPARE(bytes.size(), qsizetype(44 + 2 * 8));

	QCOMPARE(bytes.mid(0, 4), QByteArray("RIFF"));
	QCOMPARE(fieldAt(bytes, 4), quint32(36 + 2 * 8));
	QCOMPARE(bytes.mid(8, 8), QByteArray("WAVEfmt "));
	QCOMPARE(fieldAt(bytes, 16), quint32(16));
	QCOMPARE(static_cast<quint8>(bytes.at(20)), quint8(3)); // IEEE float
	QCOMPARE(static_cast<quint8>(bytes.at(22)), quint8(2)); // stereo
	QCOMPARE(fieldAt(bytes, 24), quint32(44100));
	QCOMPARE(fieldAt(bytes, 28), quint32(44100 * 2 * 4));
	QCOMPARE(static_cast<quint8>(bytes.at(32)), quint8(8)); // block align
	QCOMPARE(static_cast<quint8>(bytes.at(34)), quint8(32)); // bits per sample
	QCOMPARE(bytes.mid(36, 4), QByteArray("data"));
	QCOMPARE(fieldAt(bytes, 40), quint32(2 * 8));
}

void ControlStemWavTest::aZeroOrNegativeRateIsRefusedBeforeAnyWrite()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("existing.wav"));
	const QByteArray previous("the stem from before");
	{
		QFile file(path);
		QVERIFY(file.open(QIODevice::WriteOnly));
		QCOMPARE(file.write(previous), qint64(previous.size()));
	}

	const SampleBuffer buffer = twoFrames();
	for (const int rate : { 0, -44100, std::numeric_limits<int>::min() })
	{
		QString error;
		QVERIFY(!control::stemWriteWavFile(path, buffer, rate, &error));
		QVERIFY(!error.isEmpty());
	}

	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	QCOMPARE(file.readAll(), previous);
}

void ControlStemWavTest::aByteRatePastThirtyTwoBitsIsRefusedBeforeAnyWrite()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());

	// 536870912 * 8 = 2^32: one past the largest byte rate a 32-bit field holds.
	for (const int rate : { 536870912, std::numeric_limits<int>::max() })
	{
		const QString path = dir.filePath(QStringLiteral("too-fast-%1.wav").arg(rate));
		QString error;
		QVERIFY(!control::stemWriteWavFile(path, twoFrames(), rate, &error));
		QVERIFY(!error.isEmpty());
		QVERIFY2(!QFileInfo::exists(path), qPrintable(path));
	}
}

void ControlStemWavTest::theLargestRepresentableRateIsWritten()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("largest.wav"));

	// 536870911 * 8 = 2^32 - 8, the largest byte rate the field holds.
	const int rate = 536870911;
	QString error;
	QVERIFY2(control::stemWriteWavFile(path, twoFrames(), rate, &error), qPrintable(error));

	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QByteArray bytes = file.readAll();
	QCOMPARE(fieldAt(bytes, 24), quint32(rate));
	QCOMPARE(fieldAt(bytes, 28), quint32(4294967288u));
}

void ControlStemWavTest::aStemSetWritesFourFilesAndNoStagingFile()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	QString error;
	QVERIFY2(control::stemWriteStemSet(fourStems(2), 44100, dir.path(), &error), qPrintable(error));
	QCOMPARE(QDir(dir.path()).entryList(kExportEntries, QDir::Name),
		(QStringList{ "bass.wav", "drums.wav", "other.wav", "vocals.wav" }));
	QCOMPARE(readAll(stemPath(dir, "vocals")).size(), qsizetype(44 + 2 * 8));
}

void ControlStemWavTest::aFailedFourthStemLeavesTheEarlierGenerationWhole()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QByteArray previous("the stem from before");
	writeOldGeneration(dir, previous);
	QVERIFY(QDir().mkdir(stemPath(dir, "vocals")));

	QString error;
	QVERIFY(!control::stemWriteStemSet(fourStems(2), 44100, dir.path(), &error));
	QVERIFY(!error.isEmpty());
	verifyOldGenerationKept(dir, previous, { "vocals.wav" });
}

void ControlStemWavTest::aMissingThirdStemLeavesTheEarlierGenerationWhole()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QByteArray previous("the stem from before");
	writeOldGeneration(dir, previous);

	StemSet set = fourStems(2);
	set[static_cast<size_t>(Stem::Other)].reset();
	QString error;
	QVERIFY(!control::stemWriteStemSet(set, 44100, dir.path(), &error));
	QVERIFY(!error.isEmpty());
	verifyOldGenerationKept(dir, previous, {});
}

void ControlStemWavTest::aFailedStagedWriteKeepsTheEarlierGenerationAndTheUsersFiles()
{
	control::StemSetFileOps ops;
	ops.write = &failingWrite;
	failedWriteKeepsEverything(ops, 3);
}

void ControlStemWavTest::aFailedBackupRenameKeepsTheOriginalAndTheUsersFiles()
{
	control::StemSetFileOps ops;
	ops.rename = &failingRename;
	// Renames in order: backup 1, publish 1, backup 2, publish 2, backup 3 (this one fails).
	failedWriteKeepsEverything(ops, 5);
}

void ControlStemWavTest::aFailedPublishRenameRestoresTheEarlierGeneration()
{
	control::StemSetFileOps ops;
	ops.rename = &failingRename;
	failedWriteKeepsEverything(ops, 6);
}

void ControlStemWavTest::anOccupiedFinalPathKeepsAndReportsTheBackup()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QByteArray previous("the stem from before");
	writeFourOldAndDecoys(dir, previous);
	g_calls = 0;
	g_otherBackup.clear();
	QString error;
	{
		control::StemSetFileOps ops;
		ops.rename = &blockThirdPublishAndRestore;
		const OpsScope scope(ops);
		QVERIFY(!control::stemWriteStemSet(fourStems(2), 44100, dir.path(), &error));
	}
	QVERIFY(!g_otherBackup.isEmpty());
	QVERIFY2(error.contains(g_otherBackup), qPrintable(error));
	QCOMPARE(readAll(g_otherBackup), previous);
	QCOMPARE(readAll(stemPath(dir, "other")), kBlockingFile);
	for (const char* name : { "drums", "bass", "vocals" })
	{
		QCOMPARE(readAll(stemPath(dir, name)), previous);
	}
	verifyDecoys(dir);

	const QFileInfo backup(g_otherBackup);
	QVERIFY(backup.absolutePath() != dir.path());
	QCOMPARE(backup.dir().entryList(kExportEntries), QStringList{backup.fileName()});
}

void ControlStemWavTest::aSuccessfulWriteLeavesFilesNamedLikeItsTemporariesAlone()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	writeFourOldAndDecoys(dir, "the stem from before");
	QString error;
	QVERIFY2(control::stemWriteStemSet(fourStems(2), 44100, dir.path(), &error), qPrintable(error));
	for (const char* name : { "drums", "bass", "other", "vocals" })
	{
		QCOMPARE(readAll(stemPath(dir, name)).size(), qsizetype(44 + 2 * 8));
	}
	verifyDecoys(dir);
	verifyOnlyStemsAndDecoys(dir);
}

QTEST_GUILESS_MAIN(ControlStemWavTest)
#include "ControlStemWavTest.moc"
