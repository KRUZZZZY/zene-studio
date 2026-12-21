/*
 * BrowserThumbnailReplacementTest.cpp - cluster new-p17-273: a same-size,
 * same-mtime file replacement must not serve the old thumbnail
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
/*! Cluster new-p17-273: the cached thumbnail PNG and the in-memory peak cache
 *  both keyed a file by (path, size, mtime), so a replacement with identical
 *  size and a restored modification time was served the old waveform. The fix
 *  adds a content fingerprint (sampled bytes plus metadata-change time) that
 *  both layers share; this test drives browser.thumbnail with no 'out' (the
 *  cached-PNG branch) and asserts the replacement is re-drawn and re-analysed.
 *  The test lives in its own binary because LibraryBrowserTest.cpp already
 *  sits at the file-length ratchet (the BrowserPreviewWindowTest split).
 */

#include <QtTest>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonObject>
#include <QTemporaryDir>

#include "BrowserPeakCache.h"
#include "BrowserTestSupport.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

} // namespace

class BrowserThumbnailReplacementTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		ConfigManager::inst()->setWorkingDir(QDir(m_dir.path()).filePath(QStringLiteral("work")));
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A same-size replacement with its modification time restored must not be
	//! served the cached PNG (or peaks) of the audio it replaced.
	void aReplacedFileDoesNotServeItsOldThumbnail()
	{
		QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("thumb-replace")));
		const QString path = QDir(m_dir.path()).filePath(QStringLiteral("thumb-replace/replaced.wav"));
		browserfixture::WaveSpec burst;
		QVERIFY(browserfixture::writeWave(path, burst));
		BrowserPeakCache& cache = BrowserPeakCache::instance();
		cache.clear();
		const auto thumb = [&]() {
			return run(QStringLiteral("browser.thumbnail"), {{QStringLiteral("path"), path},
				{QStringLiteral("width"), 160}, {QStringLiteral("height"), 48}});
		};
		const ControlResult first = thumb();
		QVERIFY2(first.ok, qPrintable(first.errorMessage));
		QCOMPARE(first.result.value(QStringLiteral("cached")).toBool(), false);
		const QString firstImage = first.result.value(QStringLiteral("image")).toString();
		QImage firstPixels(firstImage);
		QVERIFY(!firstPixels.isNull());

		const QFileInfo before(path);
		const QDateTime recorded = before.lastModified();
		const qint64 recordedSize = before.size();
		browserfixture::WaveSpec silent;
		silent.burstAmplitude = 0;
		QVERIFY(browserfixture::writeWave(path, silent));
		QCOMPARE(QFileInfo(path).size(), recordedSize);
		QFile replacement(path);
		QVERIFY(replacement.open(QIODevice::ReadWrite));
		QVERIFY(replacement.setFileTime(recorded, QFileDevice::FileModificationTime));
		replacement.close();
		QCOMPARE(QFileInfo(path).lastModified(), recorded);
		QVERIFY(!cache.isCurrent(path));

		const ControlResult second = thumb();
		QVERIFY2(second.ok, qPrintable(second.errorMessage));
		QCOMPARE(second.result.value(QStringLiteral("cached")).toBool(), false);
		const QString secondImage = second.result.value(QStringLiteral("image")).toString();
		QVERIFY2(secondImage != firstImage, "the replaced file reuses the old thumbnail's cache file");
		QVERIFY2(QImage(secondImage) != firstPixels, "the replaced file still shows the old waveform");
		BrowserPeakCache::Answer answer;
		QString why;
		QVERIFY2(cache.peaksFor(path, 32, &answer, &why), qPrintable(why));
		QCOMPARE(answer.cached, true);
		for (const BrowserPeak& peak : std::as_const(answer.peaks))
		{
			QVERIFY2(qAbs(peak.max) < 0.001 && qAbs(peak.min) < 0.001, "a peak of the replaced file is not silent");
		}
	}

private:
	QTemporaryDir m_dir;
};

QTEST_MAIN(BrowserThumbnailReplacementTest)
#include "BrowserThumbnailReplacementTest.moc"
