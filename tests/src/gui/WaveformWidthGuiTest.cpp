/*
 * WaveformWidthGuiTest.cpp - the browser's waveform covers the WHOLE file across the
 *                            WHOLE width, whichever bucket count answered it.
 *
 * Both paths that turn peaks into a picture are here, because both were wrong for a
 * frame count that is not a multiple of the bucket count and neither fix reaches the
 * other:
 *   - `browser.thumbnail` draws one column per pixel of the requested width;
 *   - WaveformPreview paints one column per pixel of the widget.
 *
 * The peak answer itself is honest (src/core/BrowserPeakCache.cpp): bucket i covers the
 * frames [i * bucket_frames, (i + 1) * bucket_frames), and a span that starts past the
 * last frame carries none of them. For 513 frames asked at 512 buckets bucket_frames is
 * 2, so only the first 257 buckets carry audio: a renderer that gave each bucket one
 * column compressed the file into its left half and drew a silent tail of 255 columns
 * the file does not have. These cases check the picture, not the arithmetic - a
 * full-scale tone has to reach the last column of both.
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
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>

#include "../core/BrowserTestSupport.h"
#include "BrowserPeakCache.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "WaveformPreview.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! 513 frames at 512 buckets: two frames per bucket, so only the first 257 buckets
//! carry audio and one bucket per column leaves the right half of the picture flat.
constexpr int kFrames = 513;
constexpr int kBuckets = 512;
//! The preview's own minimum height, so the widget paints a real waveform.
constexpr int kPreviewHeight = 56;

//! How many rows of @a image's @a column differ from the colour at its top row. A
//! column that holds the full-scale tone is painted edge to edge (about height - 3
//! rows); a column left on a span past the end of the file is the single dot silence
//! draws in the middle.
int paintedRows(const QImage& image, int column)
{
	const QRgb background = image.pixel(column, 0);
	int painted = 0;
	for (int y = 0; y < image.height(); ++y)
	{
		if (image.pixel(column, y) != background) { ++painted; }
	}
	return painted;
}

} // namespace

class WaveformWidthGuiTest : public QObject
{
	Q_OBJECT

	QTemporaryDir m_dir;

	//! A full-scale tone over every frame of the file: a column that covers any frame
	//! of it is painted from edge to edge, so a flat column is a column that was given
	//! no frame of the file at all.
	QString tone(const QString& name)
	{
		const QString path = m_dir.filePath(name);
		browserfixture::WaveSpec spec;
		spec.frames = kFrames;
		spec.channels = 1;
		spec.burstStartFrame = 0;
		spec.burstFrames = kFrames;
		spec.burstAmplitude = 32767;
		return browserfixture::writeWave(path, spec) ? path : QString();
	}

	//! Keep the render as evidence when the run asks for it: ZENE_WAVEFORM_PROOF_DIR
	//! names the directory the picture is written to. The pixels are checked whatever
	//! this is set to; an unset variable writes nothing.
	void keepPicture(const QImage& image, const QString& name) const
	{
		const QString dir = qEnvironmentVariable("ZENE_WAVEFORM_PROOF_DIR");
		if (dir.isEmpty()) { return; }
		QVERIFY2(QDir().mkpath(dir), "the proof directory could not be made");
		QVERIFY2(image.save(QDir(dir).filePath(name), "PNG"), qPrintable(name));
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		qputenv("LMMS_PLUGIN_SCAN_CACHE", m_dir.filePath(QStringLiteral("plugin-scan-cache.json")).toLocal8Bit());
		ConfigManager::inst()->loadConfigFile(m_dir.filePath(QStringLiteral("zene.xml")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void cleanup()
	{
		BrowserPeakCache::instance().clear();
	}

	//! The thumbnail of a 513-frame file at 512 columns: every column holds a frame of
	//! the file, so every column carries the tone. One bucket per column would paint
	//! only the first 257 and leave the rest the dot of silence.
	void aThumbnailCoversTheWholeWidthOfANonDivisibleFile()
	{
		const QString path = tone(QStringLiteral("thumbnail-513.wav"));
		QVERIFY2(QFileInfo::exists(path), "the 513-frame fixture was not written");
		const QString out = m_dir.filePath(QStringLiteral("thumbnail-513.png"));
		const auto drawn = ControlRegistry::instance()->invoke(QStringLiteral("browser.thumbnail"),
			{{QStringLiteral("path"), path}, {QStringLiteral("width"), kBuckets},
				{QStringLiteral("height"), 40}, {QStringLiteral("out"), out}});
		QVERIFY2(drawn.ok, qPrintable(drawn.errorMessage));

		const QImage image(out);
		QCOMPARE(image.width(), kBuckets);
		QCOMPARE(image.height(), 40);
		keepPicture(image, QStringLiteral("thumbnail-513.png"));
		int flat = 0;
		for (int x = 0; x < image.width(); ++x)
		{
			if (image.pixelColor(x, 0).alpha() == 0) { ++flat; }
		}
		QCOMPARE(flat, 0);
	}

	//! A 64-frame file wider than the peak answer: 64 frames asked at 1024 buckets
	//! answer 64 buckets, so one bucket per column would paint only the first 64
	//! columns and leave the rest transparent. Every column must carry the tone.
	void aThumbnailStretchesShortFileAcrossWideWidth()
	{
		const QString path = m_dir.filePath(QStringLiteral("thumbnail-short.wav"));
		browserfixture::WaveSpec spec;
		spec.frames = 64;
		spec.channels = 1;
		spec.burstStartFrame = 0;
		spec.burstFrames = 64;
		spec.burstAmplitude = 32767;
		QVERIFY2(browserfixture::writeWave(path, spec), "the 64-frame fixture was not written");
		const QString out = m_dir.filePath(QStringLiteral("thumbnail-short.png"));
		const auto drawn = ControlRegistry::instance()->invoke(QStringLiteral("browser.thumbnail"),
			{{QStringLiteral("path"), path}, {QStringLiteral("width"), 1024},
				{QStringLiteral("height"), 40}, {QStringLiteral("out"), out}});
		QVERIFY2(drawn.ok, qPrintable(drawn.errorMessage));

		const QImage image(out);
		QCOMPARE(image.width(), 1024);
		QCOMPARE(image.height(), 40);
		keepPicture(image, QStringLiteral("thumbnail-short.png"));
		// A column carries the tone when any pixel in it is painted (non-transparent).
		// The full-scale alternating burst reaches the top row only in columns whose
		// frame is positive; a column on a negative frame stops one row short, so
		// the top row alone would miscount painted columns as transparent.
		int flat = 0;
		for (int x = 0; x < image.width(); ++x)
		{
			bool painted = false;
			for (int y = 0; y < image.height() && !painted; ++y) { painted = image.pixelColor(x, y).alpha() != 0; }
			if (!painted) { ++flat; }
		}
		QCOMPARE(flat, 0);
	}

	//! The same file in the waveform preview: the widget spans its whole width over the
	//! file's frames, so the right-hand columns carry the tone. Drawn one bucket per
	//! column, every column from 257 rightwards is flat.
	void thePreviewCoversTheWholeWidthOfANonDivisibleFile()
	{
		const QString path = tone(QStringLiteral("preview-513.wav"));
		QVERIFY2(QFileInfo::exists(path), "the 513-frame fixture was not written");
		WaveformPreview preview;
		preview.resize(kBuckets, kPreviewHeight);
		QVERIFY2(preview.setPath(path), "the 513-frame file was not read where it was selected");
		QCOMPARE(preview.peaks().size(), kBuckets);

		const QImage image = preview.grab().toImage();
		QCOMPARE(image.width(), kBuckets);
		keepPicture(image, QStringLiteral("preview-513.png"));
		// Every column stands for at least one frame of the file, and every bucket of
		// this tone carries both parities, so every column is tall. Drawn one bucket per
		// column, every column from 257 rightwards is the dot of an empty span instead.
		int flat = 0;
		for (int x = 0; x < image.width(); ++x)
		{
			if (paintedRows(image, x) <= image.height() / 2) { ++flat; }
		}
		QCOMPARE(flat, 0);
	}
};

QTEST_MAIN(WaveformWidthGuiTest)
#include "WaveformWidthGuiTest.moc"
