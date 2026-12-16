/*
 * ControlRenderFrameCountTest.cpp - render.render's `frames` counts the data chunk only.
 *
 * render.render reports `frames` for the WAV it rendered, read back from the file's
 * RIFF header. The audio is exactly the bytes the `data` chunk declares: a chunk
 * written AFTER it (a LIST/INFO tag, the RIFF pad byte of an odd-sized data chunk)
 * is not audio and must not be counted. A count taken from the data offset to the
 * end of the file includes them - this test renders a WAV that has such a trailing
 * chunk and compares the reply with the frames the data chunk actually holds.
 *
 * The render runs as a CHILD PROCESS (`<exe> render <project> -o <out> ...`, the
 * product's CLI renderer), so this test binary's main() answers that command line
 * itself (fakeRender), the same stand-in ControlBounceRenderTest uses: it writes the
 * WAV shape the running case selected. Everything around the child - the session
 * serialisation, the staging and publishing of the output, the reply - is the
 * product's own code and runs for real.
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

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cstring>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Song.h"
#include "TimePos.h"
#include "Track.h"

using namespace lmms;

namespace
{

constexpr int kRate = 44100;
constexpr int kChannels = 2;
constexpr int kBits = 16;
constexpr int kStride = kChannels * kBits / 8;  //!< bytes per frame
constexpr int kFrames = 1000;
constexpr quint32 kDataBytes = kFrames * kStride;

//! The WAV shapes a render can leave behind, selected by ZENE_FAKE_RENDER_WAV.
enum class WavShape
{
	Plain,        //!< fmt, data - the file ends with the audio
	TrailingList, //!< fmt, data, LIST - metadata AFTER the audio (the regression)
	Truncated,    //!< the data header declares more than the file holds
	NoData,       //!< fmt only: not a WAV with audio
};

/*! A RIFF/WAVE file written byte by byte: 16-bit stereo PCM, kFrames of audio.
 *
 *  `Truncated` declares the full data size but writes half of it, the header of a
 *  writer that had not finished; `TrailingList` appends a LIST/INFO chunk after the
 *  data, which the frame count must not treat as audio; `NoData` has no data chunk.
 */
QByteArray riffWav(WavShape shape)
{
	const quint32 declared = kDataBytes;
	const quint32 written = shape == WavShape::Truncated ? kDataBytes / 2 : kDataBytes;
	const QByteArray list = QByteArrayLiteral("INFOISFT\x05\x00\x00\x00test\x00");
	const quint32 listChunk = shape == WavShape::TrailingList
		? static_cast<quint32>(8 + list.size() + (list.size() % 2)) : 0;
	const quint32 dataChunk = shape == WavShape::NoData ? 0 : 8 + written + (written % 2);

	QByteArray wav;
	QDataStream out(&wav, QIODevice::WriteOnly);
	out.setByteOrder(QDataStream::LittleEndian);
	out.writeRawData("RIFF", 4);
	out << quint32(4 + (8 + 16) + dataChunk + listChunk);
	out.writeRawData("WAVE", 4);

	out.writeRawData("fmt ", 4);
	out << quint32(16) << quint16(1) << quint16(kChannels) << quint32(kRate)
		<< quint32(kRate * kStride) << quint16(kStride) << quint16(kBits);

	if (shape != WavShape::NoData)
	{
		out.writeRawData("data", 4);
		out << declared;
		const QByteArray silence(static_cast<int>(written), '\0');
		out.writeRawData(silence.constData(), silence.size());
		if (written % 2 == 1) { out << quint8(0); }
	}
	if (listChunk > 0)
	{
		out.writeRawData("LIST", 4);
		out << quint32(static_cast<quint32>(list.size()));
		out.writeRawData(list.constData(), list.size());
		if (list.size() % 2 == 1) { out << quint8(0); }
	}
	return wav;
}

//! The stand-in for `zene render <project> -o <out> ...`: writes the shape the running case selected.
int fakeRender(int argc, char** argv)
{
	QString out;
	for (int i = 1; i + 1 < argc; ++i)
	{
		if (std::strcmp(argv[i], "-o") == 0) { out = QString::fromLocal8Bit(argv[i + 1]); }
	}
	if (out.isEmpty()) { return 4; }
	const QString shape = qEnvironmentVariable("ZENE_FAKE_RENDER_WAV");
	const QByteArray wav = riffWav(shape == QLatin1String("trailing") ? WavShape::TrailingList
		: shape == QLatin1String("truncated") ? WavShape::Truncated
		: shape == QLatin1String("nodata") ? WavShape::NoData
		: WavShape::Plain);
	QFile file(out);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) { return 5; }
	return file.write(wav) == wav.size() ? 0 : 6;
}

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! An instrument track holding one clip, so the session is not empty.
Track* trackWithClip()
{
	Track* track = Track::create(Track::Type::Instrument, Engine::getSong());
	track->createClip(TimePos(0));
	return track;
}

} // namespace

class ControlRenderFrameCountTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	QString out(const QString& name) const { return QDir(m_dir.path()).filePath(name); }

	//! Renders through the real command with the selected WAV shape; the caller asserts on the reply.
	ControlResult renderShape(const QString& shape, const QString& name)
	{
		qputenv("ZENE_FAKE_RENDER_WAV", shape.toLatin1());
		const ControlResult rendered = run(QStringLiteral("render.render"), {{QStringLiteral("out"), out(name)}});
		qunsetenv("ZENE_FAKE_RENDER_WAV");
		return rendered;
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		qunsetenv("ZENE_FAKE_RENDER_WAV");
		Engine::getSong()->clearProject();
		trackWithClip();
	}

	//! The positive control: a WAV that ends with its audio reports the data chunk's frames.
	void dataChunkAloneIsTheFrameCount()
	{
		const ControlResult rendered = renderShape(QStringLiteral("plain"), QStringLiteral("plain.wav"));
		QVERIFY2(rendered.ok, qPrintable(rendered.errorMessage));
		QCOMPARE(rendered.result.value(QStringLiteral("frames")).toInt(), kFrames);
	}

	/*! THE REGRESSION: a metadata chunk after the audio is not audio.
	 *  A count from the data offset to end-of-file returns kFrames + the LIST chunk. */
	void aTrailingMetadataChunkIsNotCountedAsAudio()
	{
		const ControlResult rendered = renderShape(QStringLiteral("trailing"), QStringLiteral("trailing.wav"));
		QVERIFY2(rendered.ok, qPrintable(rendered.errorMessage));
		QCOMPARE(rendered.result.value(QStringLiteral("frames")).toInt(), kFrames);
	}

	//! The declared size is bounded by the file: a header that promises more must not invent frames.
	void aDataSizeBeyondTheFileIsBoundedByTheFile()
	{
		const ControlResult rendered = renderShape(QStringLiteral("truncated"), QStringLiteral("truncated.wav"));
		QVERIFY2(rendered.ok, qPrintable(rendered.errorMessage));
		QCOMPARE(rendered.result.value(QStringLiteral("frames")).toInt(), kFrames / 2);
	}

	//! Not a WAV with audio: the existing -1 contract is unchanged.
	void aFileWithoutADataChunkReportsNoFrames()
	{
		const ControlResult rendered = renderShape(QStringLiteral("nodata"), QStringLiteral("nodata.wav"));
		QVERIFY2(rendered.ok, qPrintable(rendered.errorMessage));
		QCOMPARE(rendered.result.value(QStringLiteral("frames")).toInt(), -1);
	}
};

int main(int argc, char** argv)
{
	if (argc > 1 && std::strcmp(argv[1], "render") == 0) { return fakeRender(argc, argv); }
	QCoreApplication app(argc, argv);
	QTEST_SET_MAIN_SOURCE_PATH
	ControlRenderFrameCountTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "ControlRenderFrameCountTest.moc"
