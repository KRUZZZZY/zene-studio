/*
 * ControlProjectArchiveTest.cpp - the project.missing_assets /
 *                                 project.hash_assets / project.relink group's
 *                                 SURFACE and its measured effect (feature row
 *                                 38, SPEC A11-A16, release contract 3.1).
 *
 * The ENGINE half is include/ControlProjectAssets.h (the READ TU
 * ControlProjectAssets.cpp and the WRITE TU ControlProjectAssetsRelink.cpp);
 * this file holds the surface to account, in process: the three registered ids
 * with their schemas and mutating flags, the three contract rows, and the
 * measured effect.
 *
 * The NEGATIVE CONTROL is anIntactProjectReportsNoMissingAssets(): a project
 * whose every reference is on disk reports an EMPTY missing list. A detector
 * that reported everything, or that counted a reference it never resolved,
 * fails there and not in the positive test. Its twin,
 * eachUnresolvableReferenceIsReportedWithItsStoredValue(), is the positive half.
 *
 * The relink half proves the inverse for real: relink, read the file back, then
 * control.undo and compare the whole document with the bytes that were there
 * before (not "the attribute looks right again").
 *
 * The registered proof is THIS file, as the ctest ControlProjectArchiveTest
 * (tests/CMakeLists.txt): it drives the three ids through
 * ControlRegistry::invoke, the same entry the socket calls. A committed
 * --control-socket transcript is NOT provided by this lane - the contract's
 * third item allows either - and that absence is stated in
 * docs/KNOWN-LIMITATIONS.md rather than implied away.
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

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include "ControlProjectAssets.h"
#include "ConfigManager.h"
#include "../../../src/core/ControlProjectAssetsShared.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "PathUtil.h"
#include "ReversibilityTestSupport.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! The three ids of the group, in the order the registration lists them.
QStringList archiveIds()
{
	return {
		QStringLiteral("project.missing_assets"),
		QStringLiteral("project.hash_assets"),
		QStringLiteral("project.relink"),
	};
}

//! readBytes() is revtest::readBytes (ReversibilityTestSupport.h): one
//! definition, not a second copy that could drift from it.

bool writeBytes(const QString& path, const QByteArray& bytes)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return false; }
	return file.write(bytes) == bytes.size();
}

QString sha256Of(const QString& path)
{
	return QString::fromLatin1(QCryptographicHash::hash(readBytes(path),
		QCryptographicHash::Sha256).toHex());
}

//! A file that is a file: 44 bytes of RIFF header, then silence. The verbs
//! under test hash what is there; they do not decode it.
QByteArray fakeWave(int payloadBytes)
{
	return QByteArray("RIFF").append(4, '\0').append("WAVEfmt ").append(16, '\0')
		.append("data").append(payloadBytes, '\1');
}

/*! The fixture project. Five references, one of them inline:
 *    sampleclip          -> <dir>/clip.wav      (absolute)
 *    audiofileprocessor  -> <dir>/sample.wav    (absolute)
 *    sampleclip          -> gone.wav            (legacy relative, project dir)
 *    sf2player           -> <dir>/sound.sf2     (absolute)
 *    session clip slot   -> <dir>/slot.wav      (absolute)
 *  plus one element whose media is inline (src="" with sampledata), which the
 *  scan counts rather than lists. */
QByteArray fixtureDocument(const QString& dir)
{
	const QString quoted = QDir::fromNativeSeparators(dir);
	QString xml = QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\" creatorversion=\"0.3.0\">\n"
		"  <head bpm=\"120\" timesig_numerator=\"4\" timesig_denominator=\"4\"/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track name=\"Audio\" type=\"0\">\n"
		"        <instrumenttrack><instrument name=\"audiofileprocessor\">\n"
		"          <audiofileprocessor src=\"%1/sample.wav\" amp=\"100\"/></instrument>\n"
		"          <sampleclip pos=\"0\" len=\"192\" src=\"%1/clip.wav\"/>\n"
		"          <sampleclip pos=\"192\" len=\"192\" src=\"gone.wav\"/>\n"
		"        </instrumenttrack>\n"
		"        <instrumenttrack instrument=\"1\"><instrument name=\"sf2player\">\n"
		"          <sf2player src=\"%1/sound.sf2\" bank=\"0\" patch=\"0\"/></instrument>\n"
		"        </instrumenttrack>\n"
		"        <instrumenttrack instrument=\"2\"><instrument name=\"audiofileprocessor\">\n"
		"          <audiofileprocessor src=\"\" sampledata=\"AAAA\" amp=\"100\"/></instrument>\n"
		"        </instrumenttrack>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"    <session><clips>\n"
		"      <clip track=\"0\" scene=\"0\" type=\"1\" src=\"%1/slot.wav\"/>\n"
		"    </clips></session>\n"
		"  </song>\n"
		"</zene-project>\n").arg(quoted);
	return xml.toUtf8();
}

/*! A minimal project whose media references are exactly \a paths, one
 *  `<sampleclip>` each, in that order. Absolute paths keep resolution out of
 *  what a test is measuring; the same path may appear more than once. */
QByteArray referenceDocument(const QStringList& paths)
{
	QString xml = QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\" creatorversion=\"0.3.0\">\n"
		"  <song><trackcontainer type=\"song\"><track name=\"Audio\" type=\"0\">\n"
		"    <instrumenttrack>\n");
	int pos = 0;
	for (const QString& path : paths)
	{
		xml += QStringLiteral("      <sampleclip pos=\"%1\" len=\"192\" src=\"%2\"/>\n")
			.arg(pos).arg(QDir::fromNativeSeparators(path));
		pos += 192;
	}
	xml += QStringLiteral(
		"    </instrumenttrack>\n"
		"  </track></trackcontainer></song>\n"
		"</zene-project>\n");
	return xml.toUtf8();
}

/*! A project with exactly \a count sampleclip references: the first names
 *  <dir>/gone.wav (missing, relinkable), the rest other missing files. */
QString writeManyReferenceProject(const QString& dir, const QString& name, int count)
{
	QStringList refs;
	refs.reserve(count);
	refs.append(dir + QStringLiteral("/gone.wav"));
	for (int i = 1; i < count; ++i)
	{
		refs.append(dir + QStringLiteral("/other%1.wav").arg(i));
	}
	const QString project = dir + QLatin1Char('/') + name;
	writeBytes(project, referenceDocument(refs));
	return project;
}

/*! A project whose ONE sample clip carries its media inline: \a src is the path
 *  the clip stores (empty for an embedded sample - SampleClip::saveSettings
 *  writes the `data` attribute only then), \a data the stored base64 text. The
 *  scan hashes that text and never decodes it, so the fixture needs no WAV
 *  encoding. */
QByteArray embeddedDocument(const QString& src, const QString& data)
{
	QString xml = QStringLiteral(
		"<?xml version=\"1.0\"?>\n"
		"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\" creatorversion=\"0.3.0\">\n"
		"  <song><trackcontainer type=\"song\"><track name=\"Audio\" type=\"0\">\n"
		"    <instrumenttrack>\n"
		"      <sampleclip pos=\"0\" len=\"192\" src=\"%1\" data=\"%2\"/>\n"
		"    </instrumenttrack>\n"
		"  </track></trackcontainer></song>\n"
		"</zene-project>\n").arg(src, data);
	return xml.toUtf8();
}

/*! A REAL 16-bit mono PCM WAV. The verbs under test only hash bytes, but the
 *  live half of the collect_media regression has to DECODE its sample, so this
 *  fixture is a file a decoder reads (fakeWave() deliberately is not). */
QByteArray pcmWave(int frames, int rate = 44100)
{
	QByteArray bytes;
	QDataStream stream(&bytes, QIODevice::WriteOnly);
	stream.setByteOrder(QDataStream::LittleEndian);
	const quint32 dataBytes = static_cast<quint32>(frames) * 2;
	stream.writeRawData("RIFF", 4);
	stream << quint32(36 + dataBytes);
	stream.writeRawData("WAVE", 4);
	stream.writeRawData("fmt ", 4);
	stream << quint32(16) << quint16(1) << quint16(1) << quint32(rate) << quint32(rate * 2)
		<< quint16(2) << quint16(16);
	stream.writeRawData("data", 4);
	stream << dataBytes;
	for (int frame = 0; frame < frames; ++frame) { stream << qint16((frame % 32) * 400); }
	return bytes;
}

//! The sample clip of the open session, or nullptr when it holds none.
SampleClip* firstSampleClip()
{
	for (Track* track : Engine::getSong()->tracks())
	{
		auto* sampleTrack = dynamic_cast<SampleTrack*>(track);
		if (sampleTrack == nullptr) { continue; }
		for (Clip* clip : sampleTrack->getClips())
		{
			if (auto* sampleClip = dynamic_cast<SampleClip*>(clip)) { return sampleClip; }
		}
	}
	return nullptr;
}

//! @a project's `<sampleclip>` reference as project.missing_assets reports it, or
//! an empty object when the document carries none.
QJsonObject sampleClipReference(const QString& project)
{
	const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
		QJsonObject{{QStringLiteral("project"), project}});
	for (const QJsonValue& value : scanned.result.value(QStringLiteral("references")).toArray())
	{
		const QJsonObject reference = value.toObject();
		if (reference.value(QStringLiteral("tag")).toString() == QLatin1String("sampleclip")) { return reference; }
	}
	return QJsonObject();
}

/*! The finding's situation, built the way the application builds it: a session
 *  with one sample clip whose media is OUTSIDE the project's folder, saved to
 *  @a project and then REOPENED, so the live clip and the file name the same
 *  external file and the session is clean. */
bool openProjectWithAnExternalSample(const QString& dir, QString* sample, QString* project)
{
	const QString outside = dir + QStringLiteral("/library");
	const QString projectDir = dir + QStringLiteral("/song");
	if (!QDir().mkpath(outside) || !QDir().mkpath(projectDir)) { return false; }
	*sample = outside + QStringLiteral("/clip.wav");
	if (!writeBytes(*sample, pcmWave(64))) { return false; }
	// A new document first: the clip this builds is then the session's only one,
	// whatever the tests before it left on the shared engine.
	if (!run(QStringLiteral("project.new")).ok) { return false; }
	const QString track = addTrack(QStringLiteral("sample"));
	if (track.isEmpty()) { return false; }
	if (!run(QStringLiteral("clip.add"), QJsonObject{{QStringLiteral("track"), track},
		{QStringLiteral("position"), 0}}).ok) { return false; }
	SampleClip* clip = firstSampleClip();
	if (clip == nullptr) { return false; }
	clip->setSampleFile(*sample);
	*project = projectDir + QStringLiteral("/song.mmp");
	if (!Engine::getSong()->saveProjectFile(*project)) { return false; }
	Engine::getSong()->loadProject(*project);
	return Engine::getSong()->loadRefusal().isEmpty() && !Engine::getSong()->isModified();
}

/*! Sets a test-seam environment variable for one scope and restores whatever was
 *  there before, including when a QVERIFY returns early from the test. */
class ScopedTestEnv
{
public:
	ScopedTestEnv(const char* name, const QByteArray& value)
		: m_name(name), m_previous(qgetenv(name))
	{
		qputenv(name, value);
	}
	~ScopedTestEnv()
	{
		if (m_previous.isEmpty()) { qunsetenv(m_name); }
		else { qputenv(m_name, m_previous); }
	}
	ScopedTestEnv(const ScopedTestEnv&) = delete;
	ScopedTestEnv& operator=(const ScopedTestEnv&) = delete;

private:
	const char* m_name;
	QByteArray m_previous;
};

/*! Writes the fixture project and (optionally) every file it references.
 *  Returns the project's path. */
QString writeFixture(const QString& dir, const QString& projectName, bool intact)
{
	QStringList names{QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
		QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")};
	if (intact) { names.append(QStringLiteral("gone.wav")); }
	for (const QString& name : names) { writeBytes(dir + QLatin1Char('/') + name, fakeWave(32)); }
	const QString project = dir + QLatin1Char('/') + projectName;
	writeBytes(project, fixtureDocument(dir));
	return project;
}

//! cluster new-p12-62: the CDATA a relink must carry through untouched. Its middle
//! line begins with `<!DOCTYPE`, which is text here, not a document type.
const char* const kDoctypeLookalike = "first\n<!DOCTYPE fake>\nlast";

/*! Writes the fixture project with a <notes> CDATA holding kDoctypeLookalike and,
 *  when \a doctype is given, that real document type declaration after the xml
 *  declaration. Returns the project's path. */
QString writeCdataProject(const QString& dir, const QString& doctype)
{
	const QString project = writeFixture(dir, QStringLiteral("cdata.mmp"), false);
	QString xml = QString::fromUtf8(readBytes(project));
	xml.replace(QStringLiteral("<?xml version=\"1.0\"?>\n"),
		QStringLiteral("<?xml version=\"1.0\"?>\n") + doctype);
	xml.replace(QStringLiteral("  <song>\n"), QStringLiteral("  <song>\n    <notes><![CDATA[")
		+ QString::fromLatin1(kDoctypeLookalike) + QStringLiteral("]]></notes>\n"));
	writeBytes(project, xml.toUtf8());
	return project;
}

//! Relinks gone.wav -> sample.wav in \a project and returns the file's new text.
QString relinkedText(const QString& dir, const QString& project, bool* ok)
{
	const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
		{QStringLiteral("project"), project},
		{QStringLiteral("from"), QStringLiteral("gone.wav")},
		{QStringLiteral("to"), dir + QStringLiteral("/sample.wav")}});
	*ok = relinked.ok;
	return QString::fromUtf8(readBytes(project));
}

//! Pads a valid project with an XML comment without holding the padding in memory.
bool writeOver64MiBProject(const QString& path, const QByteArray& document)
{
	const qsizetype closeAt = document.lastIndexOf("</zene-project>");
	if (closeAt < 0) { return false; }
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
		|| file.write(document.constData(), closeAt) != closeAt || file.write("<!--", 4) != 4)
	{
		return false;
	}
	QByteArray chunk(1024 * 1024, 'x');
	qint64 remaining = 64LL * 1024 * 1024 + 1;
	while (remaining > 0)
	{
		const qint64 count = qMin<qint64>(remaining, chunk.size());
		if (file.write(chunk.constData(), count) != count) { return false; }
		remaining -= count;
	}
	return file.write("-->", 3) == 3
		&& file.write(document.constData() + closeAt, document.size() - closeAt)
			== document.size() - closeAt;
}

/*! \a count padding bytes: compressible 'x's, or a deterministic pseudo-random
 *  Unicode text (no `<`, `&` or `"` and no surrogates, so it stays valid XML
 *  text) whose UTF-8 bytes are spread over nearly every byte value UTF-8 can
 *  take. Random ASCII alone still Huffman-compresses well under its expanded
 *  size, so it can never show a stored form over the cap; this mix, at the
 *  small expanded size its caller uses, is stored by zlib uncompressed -
 *  stored == expanded + its block overhead. */
QByteArray paddingBytes(qint64 count, bool incompressible, quint32 seed = 0x1234567u)
{
	if (!incompressible) { return QByteArray(static_cast<qsizetype>(count), 'x'); }
	const char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#%()*+,-.:;=?@[]^_{|}~ ";
	QString text;
	quint32 state = seed;
	qint64 bytes = 0;
	while (bytes < count)
	{
		state = state * 1664525u + 1013904223u;
		const quint32 draw = state >> 8;
		const quint32 kind = draw % 100;
		char32_t cp = 0;
		if (kind < 64) { cp = static_cast<char32_t>(alphabet[draw % (sizeof(alphabet) - 1)]); }
		else if (kind < 85) { cp = static_cast<char32_t>(0xA0 + draw % 0x660); }
		else if (kind < 96) { cp = static_cast<char32_t>(0x800 + draw % 0xD000); }
		else { cp = static_cast<char32_t>(0x10000 + draw % 0x100000); }
		text.append(QString::fromUcs4(&cp, 1));
		bytes += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
	}
	return text.toUtf8();
}

/*! A compact project of exactly \a totalBytes (ASCII, so chars == bytes): one
 *  sampleclip naming \a src, plus a `<pad>` text node filling the rest.
 *  Compact on purpose: the relink's re-serialisation pretty-prints it, so the
 *  rewritten document is the input plus indent, never smaller. */
QByteArray compactProjectOfSize(qint64 totalBytes, const QString& src, bool incompressible = false)
{
	const QByteArray head = QStringLiteral(
		"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\"><song>"
		"<trackcontainer type=\"song\"><track name=\"Audio\" type=\"0\"><instrumenttrack>"
		"<sampleclip pos=\"0\" len=\"192\" src=\"%1\"/></instrumenttrack></track>"
		"</trackcontainer><pad>").arg(src).toUtf8();
	const QByteArray tail("</pad></song></zene-project>");
	QByteArray document = head;
	document.append(paddingBytes(totalBytes - head.size() - tail.size(), incompressible));
	document.append(tail);
	return document;
}

//! The two sizes a rewrite would produce, measured by a dry run at the default cap.
struct MeasuredRewrite
{
	qint64 expanded = 0;
	qint64 stored = 0;
};

bool measureRewrite(const QString& project, const QString& from, const QString& to,
	MeasuredRewrite* measured, const QString& storedValue = QString())
{
	control::ProjectAssetRelink relink;
	ControlResult error;
	if (!control::controlRelinkProjectAsset(project, from, to, QString(), true, &relink, &error,
			storedValue))
	{
		return false;
	}
	measured->stored = relink.bytes.size();
	measured->expanded = measured->stored;
	if (QFileInfo(project).suffix().compare(QLatin1String("mmpz"), Qt::CaseInsensitive) == 0)
	{
		const QByteArray expanded = qUncompress(relink.bytes);
		if (expanded.isEmpty()) { return false; }
		measured->expanded = expanded.size();
	}
	return true;
}

//! A relink target whose stored path is far wider than `gone.wav`, at \a dir.
QString writeLongTarget(const QTemporaryDir& dir)
{
	const QString target = dir.filePath(QString(180, QLatin1Char('f')) + QStringLiteral(".wav"));
	return writeBytes(target, fakeWave(32)) ? target : QString();
}

//! The reference whose stored value is \a raw.
QJsonObject referenceWithRaw(const QJsonArray& references, const QString& raw)
{
	for (const QJsonValue& value : references)
	{
		if (value.toObject().value(QStringLiteral("raw")).toString() == raw) { return value.toObject(); }
	}
	return QJsonObject();
}

/*! Files a test makes unreadable for the length of its scope, with the
 *  permissions they had put back on the way out - so an early QVERIFY return
 *  still leaves a tree the temporary directory can remove. This is how the
 *  product's own "cannot be read" is built everywhere else in the suite
 *  (an empty permission set), not a mock. */
class Unreadable
{
public:
	explicit Unreadable(const QStringList& paths) : m_paths(paths)
	{
		for (const QString& path : m_paths)
		{
			m_permissions.append(QFileInfo(path).permissions());
			m_allSet = QFile::setPermissions(path, QFileDevice::Permissions()) && m_allSet;
		}
	}
	~Unreadable()
	{
		for (qsizetype i = 0; i < m_paths.size(); ++i)
		{
			QFile::setPermissions(m_paths.at(i), m_permissions.at(i));
		}
	}
	//! False when even one of the files could not be made unreadable.
	bool ok() const { return m_allSet; }
	Unreadable(const Unreadable&) = delete;
	Unreadable& operator=(const Unreadable&) = delete;

private:
	QStringList m_paths;
	QList<QFileDevice::Permissions> m_permissions;
	bool m_allSet = true;
};

//! The command's account of a collection that copied nothing and reported the
//! one reference it could not copy with \a reason in its `why`.
bool reportedNoCopyAndOneFailure(const ControlResult& result, const QString& reason)
{
	const QJsonArray failed = result.result.value(QStringLiteral("failed")).toArray();
	return result.result.value(QStringLiteral("copied")).toArray().isEmpty() && failed.size() == 1
		&& failed.first().toObject().value(QStringLiteral("why")).toString().contains(reason);
}

//! Whether the collection REUSED the one file already in \a folder instead of
//! writing a second: the folder holds exactly that file, and the command names
//! it as the copy it made.
bool reusedTheCopyIn(const ControlResult& result, const QString& folder)
{
	const QStringList files = QDir(folder).entryList(QDir::Files, QDir::Name);
	const QJsonArray copied = result.result.value(QStringLiteral("copied")).toArray();
	return files.size() == 1 && copied.size() == 1
		&& copied.first().toObject().value(QStringLiteral("to")).toString()
			== QDir(folder).filePath(files.first());
}

//! What the command reported, for a failure message a reader can act on.
QString reportOf(const ControlResult& result)
{
	return QString::fromUtf8(QJsonDocument(result.result).toJson(QJsonDocument::Compact));
}

} // namespace

class ControlProjectArchiveTest : public QObject
{
	Q_OBJECT

private slots:

	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}
	//! The group is on the wire: three ids, each with a schema, and the
	//! mutating flag that decides whether a transaction is recorded for it.
	void theThreeVerbsAreRegistered()
	{
		const ControlRegistry* registry = ControlRegistry::instance();
		for (const QString& id : archiveIds())
		{
			const ControlCommand* cmd = registry->command(id);
			QVERIFY2(cmd != nullptr, qPrintable(QStringLiteral("not registered: %1").arg(id)));
			QVERIFY2(!cmd->argsSchema.isEmpty(),
				qPrintable(QStringLiteral("%1 has no args schema").arg(id)));
			QVERIFY2(!cmd->resultSchema.isEmpty(),
				qPrintable(QStringLiteral("%1 has no result schema").arg(id)));
			QCOMPARE(cmd->group, QStringLiteral("project"));
			QVERIFY2(!cmd->description.isEmpty(),
				qPrintable(QStringLiteral("%1 has no description").arg(id)));
		}
		QCOMPARE(registry->command(QStringLiteral("project.missing_assets"))->mutating, false);
		QCOMPARE(registry->command(QStringLiteral("project.hash_assets"))->mutating, false);
		QCOMPARE(registry->command(QStringLiteral("project.relink"))->mutating, true);

		// The args contracts an agent reads before it calls: the two inspectors
		// take one path, the writer takes the reference and the file it found.
		const QJsonObject inspectors = registry->command(
			QStringLiteral("project.missing_assets"))->argsSchema;
		QCOMPARE(inspectors.value(QStringLiteral("required")).toArray(),
			QJsonArray{QStringLiteral("project")});
		const QJsonObject relink = registry->command(
			QStringLiteral("project.relink"))->argsSchema;
		QCOMPARE(relink.value(QStringLiteral("required")).toArray(),
			(QJsonArray{QStringLiteral("project"), QStringLiteral("from"), QStringLiteral("to")}));
	}
	//! SPEC A16: one row per command, in the table, with the reason and the
	//! mechanism filled in. relink is the true_inverse one, and its inverse is
	//! automatic - no manual fallback is needed, which the empty fallback says.
	void theContractRowsClassifyTheGroup()
	{
		const control::ReversibilityTable& table = control::ReversibilityTable::instance();
		for (const QString& id : archiveIds())
		{
			const control::ReversibilityEntry* row = table.lookup(id);
			QVERIFY2(row != nullptr, qPrintable(QStringLiteral("no contract row for %1").arg(id)));
			QVERIFY(!row->reason.isEmpty());
			QVERIFY(!row->mechanism.isEmpty());
		}
		QCOMPARE(table.lookup(QStringLiteral("project.missing_assets"))->cls,
			control::ReversibilityClass::NotMutating);
		QCOMPARE(table.lookup(QStringLiteral("project.hash_assets"))->cls,
			control::ReversibilityClass::NotMutating);

		const control::ReversibilityEntry* relink = table.lookup(QStringLiteral("project.relink"));
		QCOMPARE(relink->cls, control::ReversibilityClass::TrueInverse);
		QCOMPARE(relink->reversible, true);
		QVERIFY2(relink->fallback.isEmpty(),
			"the relink's inverse is automatic (a recorded action checkpoint), so its row must "
			"not name a manual fallback");
	}
	//! THE NEGATIVE CONTROL. Every reference is on disk, so the missing list is
	//! EMPTY and the counts say so; the one inline element is counted separately
	//! and is not a reference.
	void anIntactProjectReportsNoMissingAssets()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("intact.mmp"), true);
		QVERIFY(QFileInfo::exists(project));

		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));

		QCOMPARE(scanned.result.value(QStringLiteral("missing")).toArray().size(), 0);
		QCOMPARE(scanned.result.value(QStringLiteral("missing_count")).toInt(), 0);
		QCOMPARE(scanned.result.value(QStringLiteral("reference_count")).toInt(), 5);
		QCOMPARE(scanned.result.value(QStringLiteral("present_count")).toInt(), 5);
		QCOMPARE(scanned.result.value(QStringLiteral("unresolved_count")).toInt(), 0);
		QCOMPARE(scanned.result.value(QStringLiteral("embedded_count")).toInt(), 1);
		QVERIFY(!scanned.result.value(QStringLiteral("digest")).toString().isEmpty());

		// The same control on the hash verb: five references, five hashes, and
		// every one of them equals the file's own sha256.
		const ControlResult hashed = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(hashed.ok, qPrintable(hashed.errorMessage));
		QCOMPARE(hashed.result.value(QStringLiteral("hashed_count")).toInt(), 5);
		QCOMPARE(hashed.result.value(QStringLiteral("unhashed_present")).toInt(), 0);
		for (const QJsonValue& value : hashed.result.value(QStringLiteral("references")).toArray())
		{
			const QJsonObject ref = value.toObject();
			const QString path = ref.value(QStringLiteral("path")).toString();
			QCOMPARE(ref.value(QStringLiteral("sha256")).toString(), sha256Of(path));
		}
	}
	//! A recognized sample prefix cannot fall back to the project directory when
	//! its configured base does not produce an absolute path.
	void unresolvedSamplePrefixesStayUnresolved()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString document = QString::fromUtf8(fixtureDocument(dir.path()));
		document.replace(QDir::fromNativeSeparators(dir.path()) + QStringLiteral("/clip.wav"),
			QStringLiteral("usersample:missing.wav"));
		const QString project = dir.filePath(QStringLiteral("prefixed.mmp"));
		QVERIFY(writeBytes(project, document.toUtf8()));

		ConfigManager* config = ConfigManager::inst();
		const QString workingDir = config->workingDir();
		config->setWorkingDir(QStringLiteral("relative-sample-base"));
		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		config->setWorkingDir(workingDir);

		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));
		QCOMPARE(scanned.result.value(QStringLiteral("unresolved_count")).toInt(), 1);
		const QJsonObject unresolved = referenceWithRaw(
			scanned.result.value(QStringLiteral("references")).toArray(),
			QStringLiteral("usersample:missing.wav"));
		QVERIFY(!unresolved.isEmpty());
		QCOMPARE(unresolved.value(QStringLiteral("resolved")).toBool(), false);
		QCOMPARE(unresolved.value(QStringLiteral("resolved_via")).toString(),
			QStringLiteral("unresolved-prefix"));
		QCOMPARE(unresolved.value(QStringLiteral("path")).toString(), QString());
	}
	//! `local:` with nothing after it carries no path element, so it names no
	//! file: it stays unresolved with an empty path instead of folding to the
	//! project directory (which is absolute, so the join marked it resolved and
	//! reported the directory as the missing file). The non-empty remainder still
	//! resolves against the project FILE's own directory.
	void localReferencesWithoutAPathStayUnresolved()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(writeBytes(dir.filePath(QStringLiteral("clip.wav")), fakeWave(32)));
		const QString project = dir.filePath(QStringLiteral("emptylocal.mmp"));
		QVERIFY(writeBytes(project, referenceDocument(QStringList{QStringLiteral("local:"),
			QStringLiteral("local:clip.wav")})));

		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));
		const QJsonArray references = scanned.result.value(QStringLiteral("references")).toArray();
		QCOMPARE(references.size(), 2);
		QCOMPARE(scanned.result.value(QStringLiteral("unresolved_count")).toInt(), 1);

		const QJsonObject empty = referenceWithRaw(references, QStringLiteral("local:"));
		QVERIFY2(!empty.isEmpty(), "the empty-remainder reference was not reported");
		QCOMPARE(empty.value(QStringLiteral("resolved")).toBool(), false);
		QCOMPARE(empty.value(QStringLiteral("resolved_via")).toString(), QStringLiteral("local:"));
		QCOMPARE(empty.value(QStringLiteral("path")).toString(), QString());

		const QJsonObject clip = referenceWithRaw(references, QStringLiteral("local:clip.wav"));
		QVERIFY2(!clip.isEmpty(), "the local: reference was not reported");
		QCOMPARE(clip.value(QStringLiteral("resolved")).toBool(), true);
		QCOMPARE(clip.value(QStringLiteral("resolved_via")).toString(), QStringLiteral("local:"));
		QCOMPARE(clip.value(QStringLiteral("path")).toString(),
			QDir::cleanPath(dir.path() + QStringLiteral("/clip.wav")));
		QCOMPARE(clip.value(QStringLiteral("exists")).toBool(), true);
	}
	//! The positive half: the four files that are gone are named by the value
	//! the project STORES (so the caller can pass it straight back to relink),
	//! including the legacy relative one, which resolves against the project's
	//! own directory.
	void eachUnresolvableReferenceIsReportedWithItsStoredValue()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("broken.mmp"), false);

		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));

		QCOMPARE(scanned.result.value(QStringLiteral("reference_count")).toInt(), 5);
		QCOMPARE(scanned.result.value(QStringLiteral("missing_count")).toInt(), 1);
		QCOMPARE(scanned.result.value(QStringLiteral("missing")).toArray().size(), 1);

		const QJsonArray references = scanned.result.value(QStringLiteral("references")).toArray();
		QCOMPARE(references.size(), 5);
		const QJsonObject gone = referenceWithRaw(scanned.result.value(QStringLiteral("missing"))
			.toArray(), QStringLiteral("gone.wav"));
		QVERIFY2(!gone.isEmpty(), "the legacy relative reference was not reported");
		QCOMPARE(gone.value(QStringLiteral("tag")).toString(), QStringLiteral("sampleclip"));
		QCOMPARE(gone.value(QStringLiteral("resolved_via")).toString(), QStringLiteral("project-dir"));
		QCOMPARE(gone.value(QStringLiteral("exists")).toBool(), false);
		QCOMPARE(gone.value(QStringLiteral("path")).toString(),
			QDir::cleanPath(dir.path() + QStringLiteral("/gone.wav")));
		QVERIFY2(!gone.value(QStringLiteral("error")).toString().isEmpty(),
			"a missing reference must say why it is unusable");

		// The present ones are still reported, with their type and path: an agent
		// sees the whole reference set, not only the failures.
		QCOMPARE(referenceWithRaw(references, QStringLiteral("gone.wav"))
			.value(QStringLiteral("missing")).toBool(), true);
		QCOMPARE(referenceWithRaw(references, QStringLiteral("gone.wav"))
			.value(QStringLiteral("exists")).toBool(), false);
	}
	//! An empty path attribute names no file, so it is not listed as a reference -
	//! but it is only "embedded media" when the element type actually HAS an inline
	//! form and the media is really there. `sf2player` and the session `clip` have no
	//! inline attribute at all (ControlProjectAssets.cpp:80-85), so `<sf2player src="">`
	//! is an inert reference: counting it as embedded media reports inline content the
	//! project does not carry.
	void onlyInlineMediaCountsAsEmbedded()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString quoted = QDir::fromNativeSeparators(dir.path());
		QString xml = QStringLiteral(
			"<?xml version=\"1.0\"?>\n"
			"<zene-project creator=\"Zene Studio\" version=\"1.0\" type=\"song\" creatorversion=\"0.3.0\">\n"
			"  <head bpm=\"120\" timesig_numerator=\"4\" timesig_denominator=\"4\"/>\n"
			"  <song>\n"
			"    <trackcontainer type=\"song\">\n"
			"      <track name=\"Audio\" type=\"0\">\n"
			"        <instrumenttrack><instrument name=\"audiofileprocessor\">\n"
			"          <audiofileprocessor src=\"\" sampledata=\"AAAA\" amp=\"100\"/></instrument>\n"
			"        </instrumenttrack>\n"
			"        <instrumenttrack instrument=\"1\"><instrument name=\"sf2player\">\n"
			"          <sf2player src=\"\" bank=\"0\" patch=\"0\"/></instrument>\n"
			"        </instrumenttrack>\n"
			"      </track>\n"
			"    </trackcontainer>\n"
			"    <session><clips>\n"
			"      <clip track=\"0\" scene=\"0\" type=\"1\" src=\"\"/>\n"
			"    </clips></session>\n"
			"  </song>\n"
			"</zene-project>\n").arg(quoted);
		const QString project = dir.path() + QStringLiteral("/empty-src.mmp");
		QVERIFY(writeBytes(project, xml.toUtf8()));

		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));

		// Exactly ONE element carries its media inline: the audiofileprocessor
		// with sampledata. The empty sf2player and the empty session clip have no
		// inline form, so they are not embedded media.
		QCOMPARE(scanned.result.value(QStringLiteral("embedded_count")).toInt(), 1);
		// None of the three names a file, so none is a missing asset either.
		QCOMPARE(scanned.result.value(QStringLiteral("missing_count")).toInt(), 0);
		QCOMPARE(scanned.result.value(QStringLiteral("reference_count")).toInt(), 0);
	}
	//! Inline media is CONTENT, and the digest has to cover it. `<sampleclip
	//! src="">` carries the whole sample in its `data` attribute: it names no
	//! file, so it is never in the reference list, and a digest built only from
	//! the reference lines gave the same value for two projects whose embedded
	//! samples differ. `embedded_count` cannot tell them apart either (it is 1
	//! for both), so only a hash of the inline text can.
	void embeddedMediaContentIsInTheDigest()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString first = dir.filePath(QStringLiteral("first.mmp"));
		const QString changed = dir.filePath(QStringLiteral("changed.mmp"));
		const QString repeated = dir.filePath(QStringLiteral("repeated.mmp"));
		QVERIFY(writeBytes(first, embeddedDocument(QString(), QStringLiteral("QUJD"))));
		QVERIFY(writeBytes(changed, embeddedDocument(QString(), QStringLiteral("REVG"))));
		// The same inline text as `first` under another name: the digest is the
		// media's, never the project's.
		QVERIFY(writeBytes(repeated, embeddedDocument(QString(), QStringLiteral("QUJD"))));

		const ControlResult a = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), first}});
		const ControlResult b = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), changed}});
		const ControlResult c = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), repeated}});
		QVERIFY2(a.ok && b.ok && c.ok,
			qPrintable(a.errorMessage + b.errorMessage + c.errorMessage));

		// The edit moves nothing the surface already measured: no reference, one
		// inline element and no missing asset - in BOTH projects.
		for (const ControlResult* scanned : {&a, &b})
		{
			QCOMPARE(scanned->result.value(QStringLiteral("reference_count")).toInt(), 0);
			QCOMPARE(scanned->result.value(QStringLiteral("embedded_count")).toInt(), 1);
			QCOMPARE(scanned->result.value(QStringLiteral("missing_count")).toInt(), 0);
		}
		const QString firstDigest = a.result.value(QStringLiteral("digest")).toString();
		QCOMPARE(firstDigest, c.result.value(QStringLiteral("digest")).toString());
		QVERIFY2(firstDigest != b.result.value(QStringLiteral("digest")).toString(),
			"two projects whose embedded media differ digest the same");

		// The other path into the same digest: project.hash_assets recomputes it
		// from the same scan, so it must carry the inline media too.
		const ControlResult hashedA = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), first}});
		const ControlResult hashedB = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), changed}});
		QVERIFY2(hashedA.ok && hashedB.ok,
			qPrintable(hashedA.errorMessage + hashedB.errorMessage));
		QVERIFY2(hashedA.result.value(QStringLiteral("digest")).toString()
				!= hashedB.result.value(QStringLiteral("digest")).toString(),
			"project.hash_assets digests embedded media without its content");

		// The other side of the same gap: a clip that names a file AND embeds
		// media. That one IS a reference, and an unhashed one, so the digest used
		// to write the single marker "embedded" whatever the sample was.
		const QString clip = dir.filePath(QStringLiteral("clip.wav"));
		QVERIFY(writeBytes(clip, fakeWave(32)));
		const QString named = dir.filePath(QStringLiteral("named.mmp"));
		const QString namedChanged = dir.filePath(QStringLiteral("named-changed.mmp"));
		QVERIFY(writeBytes(named, embeddedDocument(clip, QStringLiteral("QUJD"))));
		QVERIFY(writeBytes(namedChanged, embeddedDocument(clip, QStringLiteral("REVG"))));
		const ControlResult namedScan = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), named}});
		const ControlResult namedChangedScan = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), namedChanged}});
		QVERIFY2(namedScan.ok && namedChangedScan.ok,
			qPrintable(namedScan.errorMessage + namedChangedScan.errorMessage));
		QCOMPARE(namedScan.result.value(QStringLiteral("reference_count")).toInt(), 1);
		QVERIFY2(namedScan.result.value(QStringLiteral("digest")).toString()
				!= namedChangedScan.result.value(QStringLiteral("digest")).toString(),
			"a reference that also embeds media digests without that media");
	}
	//! The digest must distinguish "on disk but not hashed" from "not on disk".
//! `project.missing_assets` does not hash anything, so EVERY present reference is
//! unhashed - and digestOf wrote the "missing" marker for both cases, so a scan of a
//! project whose wav exists and a scan of one whose wav is gone at the same stored
//! path produced the same digest.
	void presentButUnhashedIsNotDigestIndistinguishableFromMissing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		// ONE project file, so the stored values, the tags and the document order
		// are all identical between the two scans: the only thing that changes is
		// what is on disk at those paths.
		const QString project = writeFixture(dir.path(), QStringLiteral("same.mmp"), true);

		const ControlResult present = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(present.ok, qPrintable(present.errorMessage));
		QCOMPARE(present.result.value(QStringLiteral("present_count")).toInt(), 5);
		QVERIFY(!present.result.value(QStringLiteral("digest")).toString().isEmpty());

		// Take the media away, leaving the project file itself untouched.
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
				 QStringLiteral("sound.sf2"), QStringLiteral("slot.wav"), QStringLiteral("gone.wav")})
		{
			QVERIFY(QFile::remove(dir.path() + QLatin1Char('/') + name));
		}

		const ControlResult absent = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(absent.ok, qPrintable(absent.errorMessage));
		QCOMPARE(absent.result.value(QStringLiteral("present_count")).toInt(), 0);

		// Same project, same stored values, nothing on disk: the digest is the
		// answer to "is this the same media set", and it must say no.
		QVERIFY2(present.result.value(QStringLiteral("digest")).toString()
				!= absent.result.value(QStringLiteral("digest")).toString(),
			"a project whose media is on disk and the same project with its media gone "
			"digest the same");

		// An over-cap file is present but unhashed too, so it must land on the
		// same side as any other present file rather than reading as missing.
		QTemporaryDir bigDir;
		QVERIFY(bigDir.isValid());
		const QString big = bigDir.path() + QStringLiteral("/big.wav");
		QFile bigFile(big);
		QVERIFY(bigFile.open(QIODevice::WriteOnly));
		QVERIFY(bigFile.resize(1024LL * 1024LL * 1024LL + 4096));
		bigFile.close();
		const QString bigProject = writeFixture(bigDir.path(), QStringLiteral("big.mmp"), true);
		const ControlResult scanned = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), bigProject}});
		QVERIFY2(scanned.ok, qPrintable(scanned.errorMessage));
		QVERIFY(!scanned.result.value(QStringLiteral("references")).toArray().isEmpty());
	}
	//! Reading a project must be bounded BEFORE the bytes are allocated. A plain
//! .mmp was read whole, and a .mmpz was handed to qUncompress, which allocates
//! exactly the size its leading 4 bytes declare - so a crafted 8-byte file could
//! ask for gigabytes. The engine already measures both against a 256 MiB cap for
//! document recovery (src/core/DataFile.cpp:202); this verb must refuse too,
	//! saying WHY rather than reading first and hoping.
	void anOversizedProjectIsRefusedBeforeItIsRead()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());

		// A plain .mmp larger than the cap. Sparse, so the fixture costs no real
		// bytes; a verb that checks the size first never reads it.
		const QString big = dir.path() + QStringLiteral("/big.mmp");
		QFile bigFile(big);
		QVERIFY(bigFile.open(QIODevice::WriteOnly));
		QVERIFY(bigFile.write("<zene-project>") > 0);
		QVERIFY(bigFile.resize(300LL * 1024LL * 1024LL));
		bigFile.close();
		const ControlResult oversized = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), big}});
		QVERIFY(!oversized.ok);
		QCOMPARE(oversized.errorKind, ControlErrorKind::Refused);
		QVERIFY2(oversized.errorMessage.contains(QStringLiteral("over")),
			qPrintable(QStringLiteral("the refusal did not name the cap: %1")
				.arg(oversized.errorMessage)));

		// A crafted .mmpz: 4 bytes declaring 3 GiB of expanded project, then bytes
		// that are not a zlib stream at all. The declared size is refused before
		// anything is inflated.
		QByteArray bomb;
		const quint32 declared = 3u * 1024u * 1024u * 1024u;
		bomb.append(static_cast<char>((declared >> 24) & 0xFF));
		bomb.append(static_cast<char>((declared >> 16) & 0xFF));
		bomb.append(static_cast<char>((declared >> 8) & 0xFF));
		bomb.append(static_cast<char>(declared & 0xFF));
		bomb.append("not a zlib stream", 17);
		const QString bombPath = dir.path() + QStringLiteral("/bomb.mmpz");
		QVERIFY(writeBytes(bombPath, bomb));
		const ControlResult inflated = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), bombPath}});
		QVERIFY(!inflated.ok);
		QCOMPARE(inflated.errorKind, ControlErrorKind::Refused);
		QVERIFY2(inflated.errorMessage.contains(QStringLiteral("over")),
			qPrintable(QStringLiteral("the refusal did not name the declared size: %1")
				.arg(inflated.errorMessage)));

		// A genuine qCompress stream of one byte more than the cap, whose header is then
		// rewritten to declare only 1 KiB. The declared size passes the fast refusal, so
		// the cap has to hold on the bytes the inflate actually produces.
		QByteArray understated = qCompress(QByteArray(static_cast<int>(lmms::control::MaxProjectAssetDocumentBytes) + 1, '\0'));
		QVERIFY(understated.size() > 4);
		const quint32 small = 1024u;
		understated[0] = static_cast<char>((small >> 24) & 0xFF);
		understated[1] = static_cast<char>((small >> 16) & 0xFF);
		understated[2] = static_cast<char>((small >> 8) & 0xFF);
		understated[3] = static_cast<char>(small & 0xFF);
		const QString understatedPath = dir.path() + QStringLiteral("/understated.mmpz");
		QVERIFY(writeBytes(understatedPath, understated));
		const ControlResult grown = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), understatedPath}});
		QVERIFY(!grown.ok);
		QCOMPARE(grown.errorKind, ControlErrorKind::Refused);
		// The refusal must come from the inflate itself (the cap counted on produced bytes), not from a
		// size check on the header or a parse of the full output: that is what proves the cap held DURING
		// inflation. Without zlib this build refuses before inflating, so this assertion fails there.
		QVERIFY2(grown.errorMessage.contains(QStringLiteral("inflates to more than")),
			qPrintable(QStringLiteral("an understated header inflated past the cap: %1")
				.arg(grown.errorMessage)));
	}
	//! Relink must not WRITE a project its own reader would refuse. The cap is
	//! lowered to ~4 KiB through the test seam
	//! (ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES, LMMS_TESTING only): the reader
	//! and the writer measure the same documentSizeCap(), so a few-KiB fixture
	//! sits on the same boundary a 256 MiB project does. Sizes the rewrite
	//! WOULD produce are measured by a dry run at the default cap, never
	//! hardcoded, so serialised == cap passes and serialised == cap + 1 refuses.

	//! (1) .mmp at the cap: serialised == cap is written and rescans.
	void relinkAtTheDocumentCapIsWrittenAndRescans()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = writeLongTarget(dir);
		QVERIFY(!target.isEmpty());
		const QString project = dir.filePath(QStringLiteral("near.mmp"));
		const QByteArray compact = compactProjectOfSize(3900, QStringLiteral("gone.wav"));
		QVERIFY(writeBytes(project, compact));

		MeasuredRewrite measured;
		QVERIFY(measureRewrite(project, QStringLiteral("gone.wav"), target, &measured));
		QVERIFY2(measured.expanded > compact.size(), "the rewrite did not grow the document");

		const ScopedTestEnv atCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
			QByteArray::number(measured.expanded));
		QCOMPARE(measured.expanded, measured.stored);
		control::ProjectAssetRelink relink;
		ControlResult error;
		QVERIFY2(control::controlRelinkProjectAsset(project, QStringLiteral("gone.wav"), target,
				QString(), false, &relink, &error),
			qPrintable(error.errorMessage));
		QCOMPARE(QFileInfo(project).size(), measured.expanded);
		control::ProjectAssetScan scan;
		QVERIFY2(control::controlScanProjectAssets(project, &scan, &error),
			qPrintable(error.errorMessage));
		QCOMPARE(scan.missingCount(), 0);
	}

	//! (1)+(4) .mmp over the cap (serialised == cap + 1): refused for real and
	//! dry-run, out cleared, file unchanged.
	void relinkOverTheDocumentCapIsRefusedForMmp()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = writeLongTarget(dir);
		QVERIFY(!target.isEmpty());
		const QString project = dir.filePath(QStringLiteral("near.mmp"));
		const QByteArray compact = compactProjectOfSize(3900, QStringLiteral("gone.wav"));
		QVERIFY(writeBytes(project, compact));
		const QString beforeSha = sha256Of(project);

		MeasuredRewrite measured;
		QVERIFY(measureRewrite(project, QStringLiteral("gone.wav"), target, &measured));
		const qint64 cap = measured.expanded - 1;
		QVERIFY2(compact.size() <= cap, "the input itself is over the lowered cap");

		const ScopedTestEnv overCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
			QByteArray::number(cap));
		control::ProjectAssetScan scan;
		ControlResult scanError;
		QVERIFY2(control::controlScanProjectAssets(project, &scan, &scanError),
			qPrintable(scanError.errorMessage));
		const bool dryRuns[2] = {false, true};
		for (const bool dryRun : dryRuns)
		{
			control::ProjectAssetRelink relink;
			ControlResult error;
			QVERIFY2(!control::controlRelinkProjectAsset(project, QStringLiteral("gone.wav"),
					target, QString(), dryRun, &relink, &error),
				qPrintable(QStringLiteral("relink (dry_run=%1) wrote a project its own "
					"reader refuses").arg(dryRun)));
			QCOMPARE(error.errorKind, ControlErrorKind::Refused);
			QVERIFY2(error.errorMessage.contains(QString::number(cap)),
				qPrintable(QStringLiteral("the refusal did not name the cap: %1")
					.arg(error.errorMessage)));
			QVERIFY2(error.errorMessage.contains(QStringLiteral("not written")),
				qPrintable(QStringLiteral("the refusal did not say nothing was written: %1")
					.arg(error.errorMessage)));
			QVERIFY(relink.bytes.isEmpty());
			QVERIFY(relink.sha256.isEmpty());
			QCOMPARE(sha256Of(project), beforeSha);
		}
	}

	//! (2) .mmpz expanded over the cap with a tiny stored form: only the
	//! EXPANDED size can refuse it - a stored-size check alone would write it.
	void relinkOverTheDocumentCapIsRefusedForMmpzExpanded()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = writeLongTarget(dir);
		QVERIFY(!target.isEmpty());
		const QString project = dir.filePath(QStringLiteral("near.mmpz"));
		const QByteArray compact = compactProjectOfSize(3900, QStringLiteral("gone.wav"));
		QVERIFY(writeBytes(project, qCompress(compact)));
		const QString beforeSha = sha256Of(project);

		MeasuredRewrite measured;
		QVERIFY(measureRewrite(project, QStringLiteral("gone.wav"), target, &measured));
		const qint64 cap = measured.expanded - 1;
		QVERIFY2(measured.stored < cap / 2, "the stored form is not tiny, so this is no "
			"discriminating case");
		QVERIFY2(compact.size() <= cap, "the input itself is over the lowered cap");

		const ScopedTestEnv overCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
			QByteArray::number(cap));
		control::ProjectAssetScan scan;
		ControlResult scanError;
		QVERIFY2(control::controlScanProjectAssets(project, &scan, &scanError),
			qPrintable(scanError.errorMessage));
		control::ProjectAssetRelink relink;
		ControlResult error;
		QVERIFY2(!control::controlRelinkProjectAsset(project, QStringLiteral("gone.wav"), target,
				QString(), false, &relink, &error),
			"a .mmpz was rewritten over the expanded cap its reader enforces");
		QCOMPARE(error.errorKind, ControlErrorKind::Refused);
		QVERIFY2(error.errorMessage.contains(QStringLiteral("expanded")),
			qPrintable(QStringLiteral("the refusal did not name the expanded size: %1")
				.arg(error.errorMessage)));
		QVERIFY(relink.bytes.isEmpty());
		QVERIFY(relink.sha256.isEmpty());
		QCOMPARE(sha256Of(project), beforeSha);
	}

	//! (3) Incompressible .mmpz with expanded == cap but stored > cap: only the
	//! STORED (qCompress) size can refuse it. The expanded size is smaller
	//! than the other fixtures' ~4 KiB on purpose: at ~4 KiB deflate's Huffman
	//! savings beat its table header for every valid UTF-8 text (measured -
	//! best of a random search still compressed 100 bytes under), while at
	//! this size zlib stores the blocks and stored == expanded + overhead.
	//! The document is minimal and the written value short (the engine's
	//! storedValue, as project.collect_media passes it) so the incompressible
	//! pad dominates the expanded form instead of the compressible markup.
	void relinkIncompressibleMmpzOverTheStoredCapIsRefused()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = dir.filePath(QStringLiteral("found.wav"));
		QVERIFY(writeBytes(target, fakeWave(32)));
		const QString project = dir.filePath(QStringLiteral("dense.mmpz"));
		QByteArray compact("<zene-project><sampleclip src=\"gone.wav\"/><pad>");
		compact.append(paddingBytes(500, true));
		compact.append("</pad></zene-project>");
		const QByteArray packed = qCompress(compact);
		QVERIFY(writeBytes(project, packed));
		const QString beforeSha = sha256Of(project);
		// Wider than "gone.wav" by more than the stored-block overhead, so the
		// input's own packed form fits under the cap the rewrite is measured at.
		const QString storedValue = QString::fromUtf8(paddingBytes(60, true, 0x7654321u))
			+ QStringLiteral(".wav");

		MeasuredRewrite measured;
		QVERIFY(measureRewrite(project, QStringLiteral("gone.wav"), target, &measured, storedValue));
		const qint64 cap = measured.expanded;
		QVERIFY2(measured.stored > cap, "the stored form fits the expanded cap, so this is "
			"no discriminating case");
		QVERIFY2(packed.size() <= cap, "the input stored form is over the lowered cap");
		QVERIFY2(compact.size() <= cap, "the input itself is over the lowered cap");

		const ScopedTestEnv atCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
			QByteArray::number(cap));
		control::ProjectAssetScan scan;
		ControlResult scanError;
		QVERIFY2(control::controlScanProjectAssets(project, &scan, &scanError),
			qPrintable(scanError.errorMessage));
		control::ProjectAssetRelink relink;
		ControlResult error;
		QVERIFY2(!control::controlRelinkProjectAsset(project, QStringLiteral("gone.wav"), target,
				QString(), false, &relink, &error, storedValue),
			"a .mmpz was written whose stored size its own reader refuses");
		QCOMPARE(error.errorKind, ControlErrorKind::Refused);
		QVERIFY2(error.errorMessage.contains(QStringLiteral("stored")),
			qPrintable(QStringLiteral("the refusal did not name the stored size: %1")
				.arg(error.errorMessage)));
		QVERIFY(relink.bytes.isEmpty());
		QVERIFY(relink.sha256.isEmpty());
		QCOMPARE(sha256Of(project), beforeSha);
	}

	//! (5a) Command level: project.collect_media rewrites through the same
	//! engine, so its over-cap refusal lands in the per-reference `failed`
	//! list, the command still answers, and the project bytes are unchanged.
	void collectMediaRefusalOverTheDocumentCapIsReportedInFailed()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QVERIFY(QDir().mkpath(dir.filePath(QStringLiteral("song"))));
		QVERIFY(writeBytes(dir.filePath(QStringLiteral("library/clip.wav")), fakeWave(48)));
		const QByteArray compact = compactProjectOfSize(3900, QStringLiteral("../library/clip.wav"));
		const QString project = dir.filePath(QStringLiteral("song/song.mmp"));
		QVERIFY(writeBytes(project, compact));

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QCOMPARE(collected.result.value(QStringLiteral("copied")).toArray().size(), 1);
		const qint64 collectedBytes = QFileInfo(project).size();
		QVERIFY2(collectedBytes > compact.size(), "the collection did not grow the document");

		QVERIFY(writeBytes(project, compact));
		const QString beforeSha = sha256Of(project);
		const qint64 cap = collectedBytes - 1;
		QVERIFY2(compact.size() <= cap, "the input itself is over the lowered cap");
		const ScopedTestEnv overCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
			QByteArray::number(cap));
		const ControlResult refused = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(refused.ok, qPrintable(refused.errorMessage));
		QCOMPARE(refused.result.value(QStringLiteral("copied")).toArray().size(), 0);
		const QJsonArray failed = refused.result.value(QStringLiteral("failed")).toArray();
		QCOMPARE(failed.size(), 1);
		const QString why = failed.first().toObject().value(QStringLiteral("why")).toString();
		QVERIFY2(why.contains(QStringLiteral("limit")),
			qPrintable(QStringLiteral("the per-reference refusal does not name the limit: %1").arg(why)));
		QCOMPARE(sha256Of(project), beforeSha);
	}

	//! (5b) Command level: a refused project.relink records NO undo step -
	//! the newest transaction stays the prior tempo edit, and one undo
	//! reaches that edit instead of spending itself on the refusal.
	void relinkRefusalOverTheDocumentCapRecordsNoUndoStep()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString target = writeLongTarget(dir);
		QVERIFY(!target.isEmpty());
		const QString project = dir.filePath(QStringLiteral("near.mmp"));
		const QByteArray compact = compactProjectOfSize(3900, QStringLiteral("gone.wav"));
		QVERIFY(writeBytes(project, compact));
		const QString beforeSha = sha256Of(project);

		MeasuredRewrite measured;
		QVERIFY(measureRewrite(project, QStringLiteral("gone.wav"), target, &measured));
		const qint64 cap = measured.expanded - 1;
		QVERIFY2(compact.size() <= cap, "the input itself is over the lowered cap");

		Song* song = Engine::getSong();
		const int tempoBefore = song->getTempo();
		const int wanted = tempoBefore == 133 ? 120 : 133;
		QVERIFY2(run(QStringLiteral("transport.set_tempo"),
				QJsonObject{{QStringLiteral("bpm"), wanted}}).ok,
			"the prior edit failed");
		ControlRegistry* registry = ControlRegistry::instance();
		const ControlRegistry::Transaction* record = registry->lastTransaction();
		QVERIFY(record != nullptr);
		const QString recordedCommand = record->command;
		const quint64 recordedStep = record->step;

		{
			const ScopedTestEnv overCap("ZENE_TEST_PROJECT_ASSET_DOCUMENT_BYTES",
				QByteArray::number(cap));
			const ControlResult refused = run(QStringLiteral("project.relink"), QJsonObject{
				{QStringLiteral("project"), project},
				{QStringLiteral("from"), QStringLiteral("gone.wav")},
				{QStringLiteral("to"), target}});
			QVERIFY2(!refused.ok, "the relink wrote a project over the lowered cap");
			QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		}
		QCOMPARE(sha256Of(project), beforeSha);
		QVERIFY(registry->lastTransaction() != nullptr);
		QCOMPARE(registry->lastTransaction()->command, recordedCommand);
		QCOMPARE(registry->lastTransaction()->step, recordedStep);
		const ControlResult undone = run(QStringLiteral("control.undo"), QJsonObject{});
		QVERIFY2(undone.ok, qPrintable(undone.errorMessage));
		QVERIFY2(undone.result.value(QStringLiteral("undone")).toBool(), "nothing was undone");
		QCOMPARE(undone.result.value(QStringLiteral("undone_command")).toString(), recordedCommand);
		QCOMPARE(song->getTempo(), tempoBefore);
	}
	//! Hashing is the identity step: the digest is stable, and relinking
	//! changes it, because the digest covers the reference set and its hashes.
	void hashingIsStableAndChangesWithTheReferenceSet()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("digest.mmp"), true);

		const ControlResult first = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		const ControlResult second = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY(first.ok && second.ok);
		const QString digest = first.result.value(QStringLiteral("digest")).toString();
		QCOMPARE(second.result.value(QStringLiteral("digest")).toString(), digest);

		// A different file at the same reference changes the digest.
		const QString other = dir.path() + QStringLiteral("/other.wav");
		writeBytes(other, fakeWave(64));
		QVERIFY(run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), dir.path() + QStringLiteral("/clip.wav")},
			{QStringLiteral("to"), other}}).ok);
		const ControlResult after = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY(after.ok);
		QVERIFY2(after.result.value(QStringLiteral("digest")).toString() != digest,
			"the digest did not move with the reference set");
	}
	//! A scan's file size can be stale by the time hashing opens the path. The
	//! hash must still enforce its byte cap while reading the grown file.
	void fileGrowthAfterScanRespectsHashCap()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("growth.mmp"), true);
		const QString asset = dir.path() + QStringLiteral("/clip.wav");
		QVERIFY(writeBytes(asset, QByteArray("small")));

		control::ProjectAssetScan scan;
		ControlResult error;
		QVERIFY2(control::controlScanProjectAssets(project, &scan, &error),
			qPrintable(error.errorMessage));
		int index = -1;
		for (int i = 0; i < scan.references.size(); ++i)
		{
			if (scan.references[i].path == asset) { index = i; break; }
		}
		QVERIFY(index >= 0);
		QCOMPARE(scan.references[index].bytes, qint64(5));
		QVERIFY(writeBytes(asset, QByteArray("this file is now over the cap")));

		control::projectassets::hashReference(&scan.references[index], 16);
		QVERIFY(!scan.references[index].hashed);
		QVERIFY(scan.references[index].error.contains(QStringLiteral("cap")));
	}
	//! The same file referenced several times is READ once: its hash is reused, so
	//! the command's work is proportional to the distinct files. The test-only
	//! read log (ZENE_TEST_PROJECT_ASSET_HASH_READ_LOG) records every file the
	//! hasher actually opens, so repeated reads are counted deterministically -
	//! no timing and no size budget involved.
	void aRepeatedReferenceIsHashedOnce()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString repeated = dir.filePath(QStringLiteral("repeated.wav"));
		const QString later = dir.filePath(QStringLiteral("later.wav"));
		QVERIFY(writeBytes(repeated, fakeWave(96)));
		QVERIFY(writeBytes(later, fakeWave(32)));
		const QString project = dir.filePath(QStringLiteral("repeated.mmp"));
		QVERIFY(writeBytes(project, referenceDocument(
			{repeated, repeated, repeated, later})));

		const QString readLog = dir.filePath(QStringLiteral("hash-reads.log"));
		const ScopedTestEnv logEnv("ZENE_TEST_PROJECT_ASSET_HASH_READ_LOG", readLog.toUtf8());

		const ControlResult hashed = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(hashed.ok, qPrintable(hashed.errorMessage));
		QCOMPARE(hashed.result.value(QStringLiteral("reference_count")).toInt(), 4);
		QCOMPARE(hashed.result.value(QStringLiteral("hashed_count")).toInt(), 4);
		QCOMPARE(hashed.result.value(QStringLiteral("unhashed_present")).toInt(), 0);

		QVERIFY2(QFileInfo::exists(readLog),
			"the hasher did not open any file for reading, or the read log was not written");
		const QStringList readPaths = QString::fromUtf8(readBytes(readLog))
			.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
		QCOMPARE(readPaths.size(), 2);
		QCOMPARE(readPaths.count(QDir::fromNativeSeparators(repeated)), 1);
		QCOMPARE(readPaths.count(QDir::fromNativeSeparators(later)), 1);

		const QString repeatedSha = sha256Of(repeated);
		const QString laterSha = sha256Of(later);
		int repeatedSeen = 0;
		for (const QJsonValue& value : hashed.result.value(QStringLiteral("references")).toArray())
		{
			const QJsonObject ref = value.toObject();
			const QString path = QDir::fromNativeSeparators(
				ref.value(QStringLiteral("path")).toString());
			if (path == QDir::fromNativeSeparators(repeated))
			{
				++repeatedSeen;
				QCOMPARE(ref.value(QStringLiteral("sha256")).toString(), repeatedSha);
			}
			else if (path == QDir::fromNativeSeparators(later))
			{
				QCOMPARE(ref.value(QStringLiteral("sha256")).toString(), laterSha);
			}
		}
		QCOMPARE(repeatedSeen, 3);
	}
	//! The per-command total-work bound is REPORTED, not silently ignored: with a
	//! budget for two of the four distinct files, the rest come back unhashed
	//! with the reason, the hashed ones keep their correct sha256, and the
	//! command still succeeds (it is a bound, not an error).
	void aCommandStopsAtItsTotalHashBudgetAndSaysSo()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QStringList paths;
		for (const QString& name : {QStringLiteral("a.wav"), QStringLiteral("b.wav"),
			QStringLiteral("c.wav"), QStringLiteral("d.wav")})
		{
			const QString path = dir.filePath(name);
			QVERIFY(writeBytes(path, fakeWave(64)));
			paths.append(path);
		}
		const QString project = dir.filePath(QStringLiteral("budget.mmp"));
		QVERIFY(writeBytes(project, referenceDocument(paths)));

		const qint64 fileBytes = QFileInfo(paths.first()).size();
		QVERIFY(fileBytes > 0);
		const qint64 budget = 2 * fileBytes + fileBytes / 2;
		const ScopedTestEnv lowered("ZENE_TEST_PROJECT_ASSET_HASH_TOTAL_BYTES",
			QByteArray::number(budget));

		const ControlResult hashed = run(QStringLiteral("project.hash_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(hashed.ok, qPrintable(hashed.errorMessage));
		QCOMPARE(hashed.result.value(QStringLiteral("reference_count")).toInt(), 4);
		QCOMPARE(hashed.result.value(QStringLiteral("hashed_count")).toInt(), 2);
		QCOMPARE(hashed.result.value(QStringLiteral("unhashed_present")).toInt(), 2);

		int index = 0;
		for (const QJsonValue& value : hashed.result.value(QStringLiteral("references")).toArray())
		{
			const QJsonObject ref = value.toObject();
			const QString path = ref.value(QStringLiteral("path")).toString();
			if (index < 2)
			{
				QCOMPARE(ref.value(QStringLiteral("sha256")).toString(), sha256Of(path));
				QVERIFY(ref.value(QStringLiteral("error")).toString().isEmpty());
			}
			else
			{
				QVERIFY2(ref.value(QStringLiteral("sha256")).toString().isEmpty(),
					"an unhashed reference carried a hash");
				const QString error = ref.value(QStringLiteral("error")).toString();
				QVERIFY2(error.contains(QStringLiteral("total cap")),
					qPrintable(QStringLiteral("the total-bound refusal did not name it: %1").arg(error)));
			}
			++index;
		}
	}
	//! The relink's inverse, for real: the file is rewritten (the reference
	//! resolves again, and a rescan says so), then ONE control.undo puts back the
	//! bytes that were there before - compared whole, not attribute by attribute.
	/*! project.collect_media (engine audit E28): media referenced from outside the project's
	 *  folder is copied into media/ beside it and each reference becomes a project-relative
	 *  local: path that still resolves; the missing reference is reported, not invented; one
	 *  control.undo puts the project file's bytes back. */
	void collectMediaCopiesBesideTheProjectAndUndoRestoresTheFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outside = dir.path() + QStringLiteral("/library");
		QVERIFY(QDir().mkpath(outside));
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
			QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")})
		{
			QVERIFY(writeBytes(outside + QLatin1Char('/') + name, fakeWave(32)));
		}
		const QString projectDir = dir.path() + QStringLiteral("/song");
		QVERIFY(QDir().mkpath(projectDir));
		const QString project = projectDir + QStringLiteral("/song.mmp");
		QVERIFY(writeBytes(project, fixtureDocument(outside)));
		const QByteArray before = readBytes(project);

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QCOMPARE(collected.result.value(QStringLiteral("copied")).toArray().size(), 4);
		QCOMPARE(collected.result.value(QStringLiteral("missing")).toInt(), 1);  // gone.wav
		QVERIFY(QFileInfo::exists(projectDir + QStringLiteral("/media/clip.wav")));

		const ControlResult rescan = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY(rescan.ok);
		QCOMPARE(rescan.result.value(QStringLiteral("missing_count")).toInt(), 1);
		const QJsonObject clip = referenceWithRaw(rescan.result.value(QStringLiteral("references")).toArray(),
			QStringLiteral("local:media/clip.wav"));
		QVERIFY2(!clip.isEmpty(), "the clip's reference is the project-relative copy");

		REV_UNDO_OR_FAIL();
		QCOMPARE(readBytes(project), before);
	}

	/*! A media folder that is a SYMLINK out of the project folder must not be written
	 *  through: the copies would land outside the project the call claims to make
	 *  portable, so the call REFUSES and nothing is copied anywhere. The containment
	 *  check has to resolve the link, not merely compare the spelled-out paths. */
	void collectMediaRefusesAMediaFolderThatSymlinksOutOfTheProject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outside = dir.path() + QStringLiteral("/library");
		QVERIFY(QDir().mkpath(outside));
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
			QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")})
		{
			QVERIFY(writeBytes(outside + QLatin1Char('/') + name, fakeWave(32)));
		}
		const QString projectDir = dir.path() + QStringLiteral("/song");
		QVERIFY(QDir().mkpath(projectDir));
		const QString project = projectDir + QStringLiteral("/song.mmp");
		QVERIFY(writeBytes(project, fixtureDocument(outside)));
		const QByteArray before = readBytes(project);

		// The project's own 'media' name is a link to a directory outside it.
		QVERIFY(QFile::link(outside, projectDir + QStringLiteral("/media")));

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(!collected.ok, "a media folder that resolves outside the project must be refused");
		QVERIFY2(!QFileInfo::exists(outside + QStringLiteral("/media")),
			"nothing may be written through the link");
		QCOMPARE(readBytes(project), before);  // the project file is untouched
	}

	/*! BUG (cluster new-p15-5): a `dir` whose EXISTING part leads out of the project -
	 *  `alias/new`, where `alias` is a link to a folder elsewhere - was made by
	 *  `mkpath` BEFORE the containment check refused it, so a call that reported
	 *  "outside the project" had already created `new` on the far side. The
	 *  containment proof has to run before anything is created, resolving the
	 *  components that do exist (the ones the link is in). */
	void collectMediaRefusesADirectoryUnderALinkedFolderWithoutCreatingIt()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outside = dir.path() + QStringLiteral("/library");
		QVERIFY(QDir().mkpath(outside));
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
			QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")})
		{
			QVERIFY(writeBytes(outside + QLatin1Char('/') + name, fakeWave(32)));
		}
		const QString projectDir = dir.path() + QStringLiteral("/song");
		QVERIFY(QDir().mkpath(projectDir));
		const QString project = projectDir + QStringLiteral("/song.mmp");
		QVERIFY(writeBytes(project, fixtureDocument(outside)));
		const QByteArray before = readBytes(project);

		// The existing component is a link out of the project; `new` is not there yet.
		QVERIFY(QFile::link(outside, projectDir + QStringLiteral("/alias")));

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project},
				{QStringLiteral("dir"), QStringLiteral("alias/new")}});
		QVERIFY2(!collected.ok, "a media folder under a link out of the project must be refused");
		QCOMPARE(collected.errorKind, ControlErrorKind::Refused);
		QVERIFY2(!QFileInfo::exists(outside + QStringLiteral("/new")),
			"the refused call created 'new' outside the project");
		QVERIFY2(!QFileInfo::exists(outside + QStringLiteral("/new/clip.wav")),
			"the refused call copied media outside the project");
		QCOMPARE(readBytes(project), before);
	}

	/*! The other half of that proof: a folder that is genuinely NEW and genuinely
	 *  inside the project is still made and still receives the copies. The
	 *  containment check must not turn into a refusal of every folder that does not
	 *  exist yet. */
	void collectMediaStillMakesANewNestedFolderInsideTheProject()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outside = dir.path() + QStringLiteral("/library");
		QVERIFY(QDir().mkpath(outside));
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
			QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")})
		{
			QVERIFY(writeBytes(outside + QLatin1Char('/') + name, fakeWave(32)));
		}
		const QString projectDir = dir.path() + QStringLiteral("/song");
		QVERIFY(QDir().mkpath(projectDir));
		const QString project = projectDir + QStringLiteral("/song.mmp");
		QVERIFY(writeBytes(project, fixtureDocument(outside)));

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project},
				{QStringLiteral("dir"), QStringLiteral("assets/media")}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QCOMPARE(collected.result.value(QStringLiteral("copied")).toArray().size(), 4);
		QVERIFY2(QFileInfo::exists(projectDir + QStringLiteral("/assets/media/clip.wav")),
			"the copies did not land in the new nested folder");
	}

	/*! The SAME rule on the other way into the copy (project.handoff's
	 *  `collectProjectMediaInto`): the folder name it is given may not reach out of
	 *  the project, by a link or by parent components, and a refused call must
	 *  leave no folder behind. */
	void collectProjectMediaIntoRefusesAFolderThatLeavesTheProjectWithoutCreatingIt()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString outside = dir.path() + QStringLiteral("/library");
		QVERIFY(QDir().mkpath(outside));
		for (const QString& name : {QStringLiteral("sample.wav"), QStringLiteral("clip.wav"),
			QStringLiteral("sound.sf2"), QStringLiteral("slot.wav")})
		{
			QVERIFY(writeBytes(outside + QLatin1Char('/') + name, fakeWave(32)));
		}
		const QString projectDir = dir.path() + QStringLiteral("/song");
		QVERIFY(QDir().mkpath(projectDir));
		const QString project = projectDir + QStringLiteral("/song.mmp");
		QVERIFY(writeBytes(project, fixtureDocument(outside)));
		const QByteArray before = readBytes(project);
		QVERIFY(QFile::link(outside, projectDir + QStringLiteral("/alias")));

		for (const QString& folderName : {QStringLiteral("alias/new"), QStringLiteral("../escaped")})
		{
			QJsonArray copied;
			QJsonArray failed;
			int missing = 0;
			ControlResult error;
			QVERIFY2(!control::collectProjectMediaInto(project, folderName, &copied, &failed, &missing, &error),
				qPrintable(QStringLiteral("'%1' was collected").arg(folderName)));
			QCOMPARE(error.errorKind, ControlErrorKind::Refused);
			QVERIFY2(copied.isEmpty(), qPrintable(QStringLiteral("'%1' copied files").arg(folderName)));
		}
		QVERIFY2(!QFileInfo::exists(outside + QStringLiteral("/new")),
			"the refused helper call created 'new' outside the project");
		QVERIFY2(!QFileInfo::exists(dir.path() + QStringLiteral("/escaped")),
			"the refused helper call created a folder beside the project");
		QCOMPARE(readBytes(project), before);
	}

	/*! BUG 13 (cluster new-p11-25): collecting media for the project the session
	 *  has OPEN rewrote the file to name the copies while the live song kept the
	 *  external originals, so the next save from the application wrote them back
	 *  over the collected references - the collection silently undone. The
	 *  collected document is now the session's own state, and ONE control.undo
	 *  puts the file's bytes and the session back together. */
	void collectingTheOpenProjectsMediaLeavesTheSessionSayingWhatTheFileSays()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString sample;
		QString project;
		QVERIFY(openProjectWithAnExternalSample(dir.path(), &sample, &project));
		const QString projectDir = QFileInfo(project).absolutePath();
		const QString copy = projectDir + QStringLiteral("/media/clip.wav");
		const QByteArray before = readBytes(project);

		// The fixture's own negative control: what the file and the live clip name
		// is OUTSIDE the project, so a collection has something to move.
		QCOMPARE(QFileInfo(sampleClipReference(project).value(QStringLiteral("path")).toString())
			.canonicalFilePath(), QFileInfo(sample).canonicalFilePath());
		SampleClip* live = firstSampleClip();
		QVERIFY2(live != nullptr, "the fixture session holds no sample clip");
		QCOMPARE(QFileInfo(PathUtil::toAbsolute(live->sample().sampleFile())).canonicalFilePath(),
			QFileInfo(sample).canonicalFilePath());
		QVERIFY2(!Engine::getSong()->isModified(), "the fixture session should be freshly opened");

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QVERIFY2(QFileInfo::exists(copy), "the media was not copied beside the project");
		// The session now says what its file says: same file, nothing left to save.
		const ControlResult state = run(QStringLiteral("project.get_state"));
		QCOMPARE(QFileInfo(state.result.value(QStringLiteral("file")).toString()).canonicalFilePath(),
			QFileInfo(project).canonicalFilePath());
		QVERIFY2(!state.result.value(QStringLiteral("modified")).toBool(),
			"the session was left claiming to be out of step with the file the command wrote");

		// THE FINDING: save the open project the way the application does, and read
		// back what the file says. A save must not put the external path back.
		const QString resaved = dir.path() + QStringLiteral("/resaved.mmp");
		QVERIFY2(Engine::getSong()->saveProjectFile(resaved), "the open session could not be saved");
		const QString written = sampleClipReference(resaved).value(QStringLiteral("path")).toString();
		QCOMPARE(QFileInfo(written).canonicalFilePath(), QFileInfo(copy).canonicalFilePath());

		// ONE undo puts the file's bytes back AND the session back with them.
		REV_UNDO_OR_FAIL();
		QCOMPARE(readBytes(project), before);
		const QString undone = dir.path() + QStringLiteral("/undone.mmp");
		QVERIFY2(Engine::getSong()->saveProjectFile(undone), "the session could not be saved after the undo");
		QCOMPARE(QFileInfo(sampleClipReference(undone).value(QStringLiteral("path")).toString()).canonicalFilePath(),
			QFileInfo(sample).canonicalFilePath());
	}

	/*! The other half of the same contract: the session is adopted from the file,
	 *  so the file may only be rewritten when the session holds nothing the
	 *  rewrite would drop. An unsaved session is REFUSED with a typed error, and
	 *  nothing is copied or written. */
	void collectingTheOpenProjectRefusesWhileTheSessionHasUnsavedChanges()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		QString sample;
		QString project;
		QVERIFY(openProjectWithAnExternalSample(dir.path(), &sample, &project));
		const QByteArray before = readBytes(project);

		QVERIFY2(run(QStringLiteral("track.add"), QJsonObject{{QStringLiteral("type"), QStringLiteral("sample")}}).ok,
			"the fixture edit failed");
		QVERIFY2(Engine::getSong()->isModified(), "the edit did not make the session dirty");

		const ControlResult refused = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(!refused.ok, "an unsaved session was collected over");
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(refused.errorMessage.contains(QStringLiteral("unsaved")),
			qPrintable(QStringLiteral("the refusal does not say why: %1").arg(refused.errorMessage)));
		QCOMPARE(readBytes(project), before);
		QVERIFY2(!QFileInfo::exists(QFileInfo(project).absolutePath() + QStringLiteral("/media")),
			"media was copied for a collection that was refused");
	}

	void relinkRepointsTheReferenceAndUndoRestoresTheFile()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("relink.mmp"), false);

		// The sample was found somewhere else: same name, another directory.
		const QString foundDir = dir.path() + QStringLiteral("/found");
		const QString found = foundDir + QStringLiteral("/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));
		const QString expectedHash = sha256Of(found);

		const QByteArray before = readBytes(project);
		QVERIFY(!before.isEmpty());

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), found},
			{QStringLiteral("expect_sha256"), expectedHash}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		QCOMPARE(relinked.result.value(QStringLiteral("replaced")).toInt(), 1);
		QCOMPARE(relinked.result.value(QStringLiteral("before")).toArray().size(), 1);
		QCOMPARE(relinked.result.value(QStringLiteral("before")).toArray().first().toString(),
			QStringLiteral("gone.wav"));
		QCOMPARE(relinked.result.value(QStringLiteral("dry_run")).toBool(), false);

		// Measured: the reference resolves again, and the file on disk is not the
		// one that was there before.
		const ControlResult rescan = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY(rescan.ok);
		QCOMPARE(rescan.result.value(QStringLiteral("missing_count")).toInt(), 0);
		QVERIFY(readBytes(project) != before);

		// ... and the recorded transaction is the relink's, reversible.
		QCOMPARE(stateOf(QStringLiteral("project.relink")).value(QStringLiteral("class")).toString(),
			QStringLiteral("true_inverse"));
		QCOMPARE(stateOf(QStringLiteral("project.relink")).value(QStringLiteral("reversible")).toBool(),
			true);

		REV_UNDO_OR_FAIL();
		QCOMPARE(readBytes(project), before);
	}

	//! cluster new-p9-57: relink undo/redo must surface a failed file write.
	//! The relink's undo step writes the old bytes back with
	//! controlWriteFileBytes() and used to drop its bool result, so a restore
	//! that could not be written still answered control.undo with success. The
	//! write is made to fail without relying on permissions (the tests may run
	//! as root): the project path is replaced by a DIRECTORY, which QSaveFile
	//! refuses to open. A failed restore must answer ok=false and say the
	//! recorded action was NOT restored.
	void relinkUndoReportsAFailedRestoreWrite()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("undofail.mmp"), false);

		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));
		const QString expectedHash = sha256Of(found);

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), found},
			{QStringLiteral("expect_sha256"), expectedHash}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));

		// The restore cannot be written: the project path is now a directory.
		QVERIFY(QFile::remove(project));
		QVERIFY(QDir().mkdir(project));

		const ControlResult undone = run(QStringLiteral("control.undo"), QJsonObject{});
		const bool answeredOk = undone.ok;
		const QString message = undone.errorMessage;
		QDir().rmdir(project);  // so the temporary directory can be removed

		QVERIFY2(!answeredOk, "an undo whose restore write failed must not answer success");
		QVERIFY2(message.contains(QStringLiteral("NOT restored")), qPrintable(message));
	}

	//! cluster new-p9-57: the redo half of the same bug. Re-applying the relink
	//! writes the relinked bytes with the same discarded result.
	void relinkRedoReportsAFailedReapplyWrite()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("redofail.mmp"), false);

		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));
		const QString expectedHash = sha256Of(found);

		const QByteArray before = readBytes(project);
		QVERIFY(!before.isEmpty());

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), found},
			{QStringLiteral("expect_sha256"), expectedHash}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));

		REV_UNDO_OR_FAIL();
		QCOMPARE(readBytes(project), before);

		// The re-apply cannot be written: the project path is now a directory.
		QVERIFY(QFile::remove(project));
		QVERIFY(QDir().mkdir(project));

		const ControlResult redone = run(QStringLiteral("control.redo"), QJsonObject{});
		const bool answeredOk = redone.ok;
		const QString message = redone.errorMessage;
		QDir().rmdir(project);  // so the temporary directory can be removed

		QVERIFY2(!answeredOk, "a redo whose re-apply write failed must not answer success");
		QVERIFY2(message.contains(QStringLiteral("NOT restored")), qPrintable(message));
	}

	//! The inverse a relink ADVERTISES must be a command a client can actually
	//! run. project.relink requires `project`, `from` AND `to`
	//! (ControlCommandsProjectArchive.cpp:305-310), and the advertised inverse
	//! carried only `project` and a `note`, so replaying it - which is what an
	//! agent does with the inverse it was handed - was refused as InvalidArgs.
	//! The inverse IS the recorded action checkpoint, so it is advertised as
	//! control.undo, the shape every other action checkpoint carries.
	void theRelinkInverseIsACommandAClientCanReplay()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("inverse.mmp"), false);
		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), found}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));

		const QJsonObject inverse = stateOf(QStringLiteral("project.relink"))
			.value(QStringLiteral("inverse")).toObject();
		QVERIFY2(!inverse.isEmpty(), "the relink advertised no inverse at all");

		// Every required argument of the advertised inverse command must be
		// supplied by the advertised inverse's own args.
		const QString op = inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(!op.isEmpty(), "the advertised inverse names no command");
		const ControlCommand* command = ControlRegistry::instance()->command(op);
		QVERIFY2(command != nullptr,
			qPrintable(QStringLiteral("the advertised inverse names no registered command: %1")
				.arg(op)));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		for (const QJsonValue& required : command->argsSchema
			.value(QStringLiteral("required")).toArray())
		{
			QVERIFY2(inverseArgs.contains(required.toString()),
				qPrintable(QStringLiteral("the advertised inverse %1 is missing the required "
					"argument '%2'").arg(op, required.toString())));
		}
	}

	//! Project-document reads retain the recovery-size allowance on both
	//! project.relink and project.collect_media, above the 64 MiB device-state cap.
	void relinkAndCollectMediaAcceptProjectFilesAbove64MiB()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("large.mmp"), false);
		const QByteArray document = fixtureDocument(dir.path());
		QVERIFY(writeOver64MiBProject(project, document));
		QVERIFY(QFileInfo(project).size() > 64LL * 1024 * 1024);
		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), found}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		QVERIFY(QFileInfo(project).size() > 64LL * 1024 * 1024);

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QVERIFY(QFileInfo(project).size() > 64LL * 1024 * 1024);
	}

	//! A relink that cannot identify the media must refuse and write NOTHING.
	void relinkRefusesAMismatchedHash()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("mismatch.mmp"), false);
		const QByteArray before = readBytes(project);

		const ControlResult wrong = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), dir.path() + QStringLiteral("/sample.wav")},
			{QStringLiteral("expect_sha256"), QString(64, QLatin1Char('0'))}});
		QCOMPARE(wrong.ok, false);
		QCOMPARE(wrong.errorKind, ControlErrorKind::Refused);
		QCOMPARE(readBytes(project), before);

		// A reference the project does not carry is a typed not_found, and it
		// writes nothing either.
		const ControlResult absent = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), QStringLiteral("not-referenced.wav")},
			{QStringLiteral("to"), dir.path() + QStringLiteral("/sample.wav")}});
		QCOMPARE(absent.ok, false);
		QCOMPARE(absent.errorKind, ControlErrorKind::NotFound);
		QCOMPARE(readBytes(project), before);
	}
	//! cluster new-p20-35-port: the scan refuses a project with more than
	//! MaxProjectAssetReferences references, so a relink of the same project
	//! must refuse too - and write nothing - instead of walking and
	//! rewriting a reference set the read verbs will not report.
	void relinkRefusesAProjectOverTheReferenceLimit()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const int overLimit = lmms::control::MaxProjectAssetReferences + 1;
		const QString project = writeManyReferenceProject(dir.path(),
			QStringLiteral("overlimit.mmp"), overLimit);
		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));

		// Precondition: the fixture really is over the scan's limit.
		control::ProjectAssetScan scan;
		ControlResult scanError;
		QVERIFY2(!control::controlScanProjectAssets(project, &scan, &scanError),
			"the over-limit fixture scanned cleanly, so it is not over the limit");
		QCOMPARE(scanError.errorKind, ControlErrorKind::Refused);

		const QByteArray before = readBytes(project);
		QVERIFY(!before.isEmpty());
		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), dir.path() + QStringLiteral("/gone.wav")},
			{QStringLiteral("to"), found}});
		QVERIFY2(!relinked.ok, "a relink over the reference limit succeeded");
		QCOMPARE(relinked.errorKind, ControlErrorKind::Refused);
		QVERIFY2(relinked.errorMessage.contains(
			QString::number(lmms::control::MaxProjectAssetReferences)),
			qPrintable(QStringLiteral("the refusal did not name the limit: %1")
				.arg(relinked.errorMessage)));
		QCOMPARE(readBytes(project), before);

		// A dry run is not a way around the limit either.
		const ControlResult preview = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), dir.path() + QStringLiteral("/gone.wav")},
			{QStringLiteral("to"), found},
			{QStringLiteral("dry_run"), true}});
		QVERIFY2(!preview.ok, "a dry-run relink over the reference limit succeeded");
		QCOMPARE(preview.errorKind, ControlErrorKind::Refused);
		QCOMPARE(readBytes(project), before);
	}

	//! The negative control for the limit above: a project AT the limit is
	//! within it (the scan refuses only MORE than the cap), so its relink
	//! still works.
	void relinkAcceptsAProjectAtTheReferenceLimit()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeManyReferenceProject(dir.path(),
			QStringLiteral("atlimit.mmp"), lmms::control::MaxProjectAssetReferences);
		const QString found = dir.path() + QStringLiteral("/found/gone.wav");
		QVERIFY(writeBytes(found, fakeWave(48)));

		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), dir.path() + QStringLiteral("/gone.wav")},
			{QStringLiteral("to"), found}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		QCOMPARE(relinked.result.value(QStringLiteral("replaced")).toInt(), 1);
	}

	//! A dry run says what would change and leaves the file alone.
	void dryRunWritesNothing()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeFixture(dir.path(), QStringLiteral("dryrun.mmp"), true);
		const QByteArray before = readBytes(project);

		const ControlResult preview = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), project},
			{QStringLiteral("from"), dir.path() + QStringLiteral("/clip.wav")},
			{QStringLiteral("to"), dir.path() + QStringLiteral("/sample.wav")},
			{QStringLiteral("dry_run"), true}});
		QVERIFY2(preview.ok, qPrintable(preview.errorMessage));
		QCOMPARE(preview.result.value(QStringLiteral("replaced")).toInt(), 1);
		QCOMPARE(preview.result.value(QStringLiteral("dry_run")).toBool(), true);
		QCOMPARE(readBytes(project), before);
	}
	//! An .mmpz project is rewritten AS .mmpz: the bytes it leaves in still
	//! inflate, and the reference they carry moved. (Writing the plain XML back
	//! into a .mmpz is the defect this proves absent.)
	void relinkKeepsTheCompressedFormat()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString plain = writeFixture(dir.path(), QStringLiteral("plain.mmp"), false);
		const QString packed = dir.path() + QStringLiteral("/packed.mmpz");
		QVERIFY(writeBytes(packed, qCompress(readBytes(plain))));
		const ControlResult relinked = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), packed},
			{QStringLiteral("from"), QStringLiteral("gone.wav")},
			{QStringLiteral("to"), dir.path() + QStringLiteral("/sample.wav")}});
		QVERIFY2(relinked.ok, qPrintable(relinked.errorMessage));
		// Measured: the file still inflates, and what it says moved.
		const QString inflated = QString::fromUtf8(qUncompress(readBytes(packed)));
		QVERIFY(!inflated.isEmpty());
		QVERIFY(inflated.contains(QStringLiteral("sample.wav")));
		QVERIFY(!inflated.contains(QStringLiteral("gone.wav")));
	}

	//! cluster new-p12-62: relink re-serialises the document and used to drop EVERY
	//! output line starting with `<!DOCTYPE`, so CDATA text with such a line lost it.
	//! A document without a doctype must come back with its CDATA intact.
	void relinkKeepsCdataThatLooksLikeADoctype()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeCdataProject(dir.path(), QString());
		bool ok = false;
		const QString text = relinkedText(dir.path(), project, &ok);
		QVERIFY(ok);
		QVERIFY(text.contains(QStringLiteral("<![CDATA[") + QString::fromLatin1(kDoctypeLookalike)
			+ QStringLiteral("]]>")));
		QVERIFY(text.contains(QStringLiteral("sample.wav")));
	}

	//! ... and a real doctype (with an internal subset) is still dropped, while the
	//! CDATA beside it survives.
	void relinkDropsTheRealDoctypeButKeepsLookalikeCdata()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString project = writeCdataProject(dir.path(),
			QStringLiteral("<!DOCTYPE zene-project [\n<!ELEMENT notes ANY>\n]>\n"));
		bool ok = false;
		const QString text = relinkedText(dir.path(), project, &ok);
		QVERIFY(ok);
		QVERIFY(!text.contains(QStringLiteral("<!DOCTYPE zene-project")));
		QVERIFY(!text.contains(QStringLiteral("<!ELEMENT")));
		QVERIFY(text.contains(QStringLiteral("<![CDATA[") + QString::fromLatin1(kDoctypeLookalike)
			+ QStringLiteral("]]>")));
		QVERIFY(text.contains(QStringLiteral("sample.wav")));
	}

	//! Junk arguments are typed refusals, never a crash: this is the shape the
	//! agent-surface sweep and a confused client both need.
	void junkArgumentsAreTypedRefusals()
	{
		const ControlResult noProject = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), QString()}});
		QCOMPARE(noProject.ok, false);
		QCOMPARE(noProject.errorKind, ControlErrorKind::InvalidArgs);

		const ControlResult notAProject = run(QStringLiteral("project.missing_assets"),
			QJsonObject{{QStringLiteral("project"), QStringLiteral("/nonexistent-project.mmp")}});
		QCOMPARE(notAProject.ok, false);
		QCOMPARE(notAProject.errorKind, ControlErrorKind::NotFound);

		const ControlResult noFrom = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), QStringLiteral("/nonexistent-project.mmp")},
			{QStringLiteral("from"), QString()},
			{QStringLiteral("to"), QStringLiteral("/nonexistent.wav")}});
		QCOMPARE(noFrom.ok, false);
		QCOMPARE(noFrom.errorKind, ControlErrorKind::InvalidArgs);

		// ...and the SAME junk arguments with dry_run: true, where nothing is read at all -
		// the fact that decided the check's order: a preview flag must not change it.
		const ControlResult noFromDry = run(QStringLiteral("project.relink"), QJsonObject{
			{QStringLiteral("project"), QStringLiteral("/nonexistent-project.mmp")},
			{QStringLiteral("from"), QString()}, {QStringLiteral("to"), QStringLiteral("/nonexistent.wav")},
			{QStringLiteral("dry_run"), true}});
		QCOMPARE(noFromDry.errorKind, ControlErrorKind::InvalidArgs);
	}

	/*! The reuse half of collect_media, as the contract states it: a copy already
	 *  in the folder whose CONTENT is the source's is reused, not copied again.
	 *  It is the negative control of the finding below - a fix that stopped
	 *  reusing anything at all would fail here. */
	void collectMediaReusesACopyWhoseContentMatches()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = dir.filePath(QStringLiteral("library/clip.wav"));
		const QString existing = dir.filePath(QStringLiteral("song/media/clip.wav"));
		const QString media = dir.filePath(QStringLiteral("song/media"));
		const QString project = dir.filePath(QStringLiteral("song/song.mmp"));
		const QByteArray bytes = fakeWave(32);
		QVERIFY(writeBytes(source, bytes));
		QVERIFY(writeBytes(existing, bytes));  // already beside the project, byte for byte
		QVERIFY(writeBytes(project, referenceDocument({source})));
		const QByteArray before = readBytes(project);

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));
		QVERIFY2(reusedTheCopyIn(collected, media),
			qPrintable(QStringLiteral("the matching copy was not reused: %1").arg(reportOf(collected))));

		// The reuse is still one honest step: the file names the copy, one undo
		// puts the source's name back.
		REV_UNDO_OR_FAIL();
		QCOMPARE(readBytes(project), before);
	}

	/*! BUG 5 (cluster new-p21-15): destinationFor() decides whether an existing
	 *  file in the media folder can be REUSED by comparing its sha256 with the
	 *  source's, and fileSha256() answers with an EMPTY hash for a file it cannot
	 *  open. Two empty hashes compared equal, so an unreadable source "matched"
	 *  an existing unreadable file of the same name: no byte of either file was
	 *  read, nothing was copied, the project was relinked to the file that was
	 *  already there (different bytes), and the collection reported it as copied.
	 *  A destination may be reused only when BOTH hashes are known and equal.
	 *
	 *  The fixture is the finding's `when` exactly: the source and a same-named
	 *  candidate, both unreadable, with different bytes behind them. The
	 *  reference must come back as a failed copy, and the project must still name
	 *  the source it always named. */
	void collectMediaDoesNotReuseADestinationItCannotRead()
	{
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString source = dir.filePath(QStringLiteral("library/clip.wav"));
		const QString existing = dir.filePath(QStringLiteral("song/media/clip.wav"));
		const QString project = dir.filePath(QStringLiteral("song/song.mmp"));
		QVERIFY(writeBytes(source, fakeWave(32)));
		QVERIFY(writeBytes(existing, fakeWave(48)));  // the same NAME, other bytes
		QVERIFY(writeBytes(project, referenceDocument({source})));
		const QByteArray before = readBytes(project);

		const Unreadable unreadable({source, existing});
		QVERIFY2(unreadable.ok(), "the fixture could not make the source and the candidate unreadable");

		const ControlResult collected = run(QStringLiteral("project.collect_media"),
			QJsonObject{{QStringLiteral("project"), project}});
		QVERIFY2(collected.ok, qPrintable(collected.errorMessage));

		// THE FINDING: the project still names the source - it was not pointed at
		// a file whose bytes the command never read.
		QCOMPARE(readBytes(project), before);
		QVERIFY2(reportedNoCopyAndOneFailure(collected, QStringLiteral("copy failed")),
			qPrintable(QStringLiteral("the unreadable source was reported as collected: %1")
				.arg(reportOf(collected))));
	}
};

QTEST_MAIN(ControlProjectArchiveTest)
#include "ControlProjectArchiveTest.moc"
