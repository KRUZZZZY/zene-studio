/*
 * LfoGraphTest.cpp - the LFO label backing follows the rendered font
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QDataStream>
#include <QDomDocument>
#include <QDropEvent>
#include <QFile>
#include <QDir>
#include <QFontMetrics>
#include <QMimeData>
#include <QPainter>
#include <QTemporaryDir>

#include <limits>

#include "Clipboard.h"
#include "ColorHelper.h"
#include "Engine.h"
#include "EnvelopeAndLfoParameters.h"
#include "EnvelopeAndLfoView.h"
#include "FontHelper.h"
#include "LfoGraph.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A small wave file, so the LFO has a user-defined shape to sample.
bool writeWaveFile(const QString& path, bool rising)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly)) { return false; }
	QDataStream out(&file);
	out.setByteOrder(QDataStream::LittleEndian);
	constexpr quint32 sampleCount = 8;
	constexpr quint32 dataBytes = sampleCount * sizeof(qint16);
	out.writeRawData("RIFF", 4);
	out << quint32(36 + dataBytes);
	out.writeRawData("WAVEfmt ", 8);
	out << quint32(16) << quint16(1) << quint16(1) << quint32(44100)
		<< quint32(88200) << quint16(2) << quint16(16);
	out.writeRawData("data", 4);
	out << dataBytes;
	for (quint32 i = 0; i < sampleCount; ++i)
	{
		out << static_cast<qint16>(rising ? i * 1000 : (sampleCount - i) * 1000);
	}
	return out.status() == QDataStream::Ok;
}

//! The envelope view with its drop handler reachable, so that a test can
//! drive the drop path without a running drag.
class TestableEnvelopeAndLfoView : public EnvelopeAndLfoView
{
public:
	using EnvelopeAndLfoView::EnvelopeAndLfoView;
	using EnvelopeAndLfoView::dropEvent;
};

} // namespace

class LfoGraphTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		QVERIFY(m_tempDir.isValid());
		m_wavePath = m_tempDir.filePath(QStringLiteral("custom-lfo.wav"));
		QVERIFY(writeWaveFile(m_wavePath, true));
		m_otherWavePath = m_tempDir.filePath(QStringLiteral("custom-lfo-2.wav"));
		QVERIFY(writeWaveFile(m_otherWavePath, false));
	}
	void cleanupTestCase() { Engine::destroy(); }

	void labelBackingUsesAdjustedFontMetrics()
	{
		EnvelopeAndLfoParameters params(0.f, nullptr);

		LfoGraph graph(nullptr);
		LfoGraph background(nullptr);
		graph.setModel(&params);
		graph.resize(400, 200);
		background.resize(graph.size());
		graph.show();
		background.show();

		const QImage rendered = graph.grab().toImage().convertToFormat(QImage::Format_ARGB32);
		const QImage backgroundImage = background.grab().toImage().convertToFormat(QImage::Format_ARGB32);
		QVERIFY(!rendered.isNull());
		QCOMPARE(rendered.size(), backgroundImage.size());

		const QString infoText = QStringLiteral("0.500 Hz");
		const QPoint textPosition(4, graph.height() - 6);
		const QFont originalFont = graph.font();
		const QFont adjustedFont = adjustedToPixelSize(originalFont, graph.height() * 0.2);
		const QRect expectedRect = QFontMetrics(adjustedFont).boundingRect(infoText).translated(textPosition);
		const QRect originalMetricsRect = QFontMetrics(originalFont).boundingRect(infoText).translated(textPosition);
		QVERIFY(expectedRect.width() > originalMetricsRect.width());

		QImage expectedBacking = backgroundImage.copy();
		{
			QPainter painter(&expectedBacking);
			painter.fillRect(expectedRect, QColor{0, 0, 0, 192});
		}

		int backingPixelsOutsideOriginalMetrics = 0;
		const QRect visibleExpectedRect = expectedRect.intersected(rendered.rect());
		for (int y = visibleExpectedRect.top(); y <= visibleExpectedRect.bottom(); ++y)
		{
			for (int x = visibleExpectedRect.left(); x <= visibleExpectedRect.right(); ++x)
			{
				const QPoint point{x, y};
				if (!originalMetricsRect.contains(point) &&
					rendered.pixelColor(point) == expectedBacking.pixelColor(point) &&
					rendered.pixelColor(point) != backgroundImage.pixelColor(point))
				{
					++backingPixelsOutsideOriginalMetrics;
				}
			}
		}
		QVERIFY2(backingPixelsOutsideOriginalMetrics > 0,
			"the label background did not cover the adjusted-font area beyond the original metrics");
	}

	/*! Dropping a wave file on the envelope view must publish the new wave:
	 *  the audio path samples the wave of the published parameters, also when
	 *  the LFO wave shape is already the user-defined one and no model value
	 *  changes (that is the case that used to leave playback on the old wave). */
	void droppingAUserWavePublishesIt()
	{
		EnvelopeAndLfoParameters params(0.f, nullptr);
		QDomDocument document;
		QDomElement settings = document.createElement(QStringLiteral("elvol"));
		settings.setAttribute(QStringLiteral("lshp"),
			QString::number(static_cast<int>(EnvelopeAndLfoParameters::LfoShape::UserDefinedWave)));
		settings.setAttribute(QStringLiteral("userwavefile"), m_wavePath);
		params.loadSettings(settings);
		const auto before = params.getLfoUserWave();
		QVERIFY(before != nullptr);
		QVERIFY(before->size() > 0);

		TestableEnvelopeAndLfoView view(nullptr);
		view.setModel(&params);

		QMimeData mime;
		mime.setData(Clipboard::mimeType(Clipboard::MimeType::StringPair),
			QStringLiteral("samplefile:").append(m_otherWavePath).toUtf8());
		QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
		view.dropEvent(&drop);

		const auto after = params.getLfoUserWave();
		QVERIFY2(after != before,
			"the dropped wave was not published: playback would keep the previous wave");
		QVERIFY(after != nullptr);
		QVERIFY(after->size() > 0);
	}

	// ColorHelper::interpolateInRgb clamps its factor (cluster new-p16-338):
	// the amount models are [-1, 1], but a NaN reaches the graph because
	// AutomatableModel::fittedValue() clamps with float comparisons, which
	// pass NaN through (AutomatableModel.cpp:639). fromRgbF is only valid
	// with alpha in [0,1], so an unclamped factor past that range — or NaN —
	// produced an invalid black pen. Out-of-range clamps to the nearer end,
	// NaN takes the no-amount end.
	void outOfRangeFactorIsClampedToNearestEnd()
	{
		const QColor noAmount(255, 0, 0, 255);
		const QColor fullAmount(0, 255, 0, 0);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount, 2.0f), fullAmount);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount, -1.0f), noAmount);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount,
			std::numeric_limits<float>::infinity()), fullAmount);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount,
			-std::numeric_limits<float>::infinity()), noAmount);
	}

	void nonFiniteFactorYieldsValidColor()
	{
		const QColor noAmount(96, 91, 96, 255);
		const QColor fullAmount(0, 255, 128, 255);
		const float nan = std::numeric_limits<float>::quiet_NaN();
		const QColor result = ColorHelper::interpolateInRgb(noAmount, fullAmount, nan);
		QVERIFY(result.isValid());
		QCOMPARE(result, noAmount);
	}

	//! Opt-in visual record (ZENE_LFO_GRAPH_SHOTS): renders the LFO graph with
	//! a NaN amount, which used to paint an invalid black line, beside the
	//! same graph at amount 0.5. A plain ctest run writes nothing.
	void saveNanAmountShot()
	{
		const QByteArray directory = qgetenv("ZENE_LFO_GRAPH_SHOTS");
		if (directory.isEmpty()) { return; }
		EnvelopeAndLfoParameters params(0.f, nullptr);
		LfoGraph graph(nullptr);
		graph.setModel(&params);
		graph.resize(400, 200);
		graph.show();
		params.getLfoAmountModel().setValue(0.5f);
		graph.update();
		const QImage before = graph.grab().toImage();
		params.getLfoAmountModel().setValue(std::numeric_limits<float>::quiet_NaN());
		graph.update();
		const QImage after = graph.grab().toImage();
		QImage pair{before.width() + 8 + after.width(),
			std::max(before.height(), after.height()) + 24, QImage::Format_ARGB32};
		pair.fill(QColor{32, 32, 32});
		QPainter painter(&pair);
		painter.drawImage(0, 24, before);
		painter.drawImage(before.width() + 8, 24, after);
		painter.setPen(Qt::white);
		painter.drawText(QRect{6, 0, before.width() - 12, 24}, Qt::AlignLeft | Qt::AlignVCenter,
			QStringLiteral("LFO amount = 0.50"));
		painter.drawText(QRect{before.width() + 14, 0, after.width() - 12, 24},
			Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("LFO amount = NaN (clamped)"));
		painter.end();
		QDir dir{QString::fromLocal8Bit(directory)};
		QVERIFY(dir.mkpath(QStringLiteral(".")));
		QVERIFY(pair.save(dir.filePath(QStringLiteral("lfo-nan-amount.png"))));
	}

	void inRangeFactorInterpolatesUnchanged()
	{
		const QColor noAmount(255, 0, 0, 255);
		const QColor fullAmount(0, 255, 0, 255);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount, 0.0f), noAmount);
		QCOMPARE(ColorHelper::interpolateInRgb(noAmount, fullAmount, 1.0f), fullAmount);
		const QColor halfway = ColorHelper::interpolateInRgb(noAmount, fullAmount, 0.5f);
		QVERIFY(halfway.isValid());
		QCOMPARE(halfway.red(), 128);
		QCOMPARE(halfway.green(), 128);
		QCOMPARE(halfway.blue(), 0);
		QCOMPARE(halfway.alpha(), 255);
	}

private:
	QTemporaryDir m_tempDir;
	QString m_wavePath;
	QString m_otherWavePath;
};

QTEST_MAIN(LfoGraphTest)
#include "LfoGraphTest.moc"
