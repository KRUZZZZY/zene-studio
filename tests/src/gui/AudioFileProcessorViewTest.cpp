/*
 * AudioFileProcessorViewTest.cpp - the AudioFileProcessor view's control captions stay legible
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 *
 */

/*! Cluster gui-1201-session-b-audio-file-processor-attack-re-e7d694fc07a6: the view paints its
 *  ATTACK / RELEASE / VOICES captions straight on the artwork. The artwork's note graphic fills the
 *  captions' row on the left (the ATTACK cell's backdrop is a near-white 226 of 255), so a caption
 *  drawn there was light text on a light graphic. This test drives the real view inside the real
 *  application, grabs the pixels it leaves and holds every caption cell to the WCAG AA text
 *  minimum (4.5:1) between the cell's own backdrop and its ink, measured from those pixels - a
 *  caption may sit on the artwork only where the artwork happens to be dark enough, and that is
 *  exactly what the ATTACK caption could not do before the fix.
 *
 *  With ZENE_GUI_SHOT_DIR set, the grabbed view is saved there as evidence; unset in a plain run,
 *  so nothing is written.
 */

#include <QtTest>

#include <QApplication>
#include <QFontMetrics>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include "Engine.h"
#include "FontHelper.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "PluginView.h"
#include "Song.h"
#include "Track.h"
#include "WcagContrast.h"

using namespace lmms;

namespace
{

//! WCAG AA's minimum for normal text (1.4.3); DesignTokensTest holds the palette's own pairs to it.
constexpr double TextContrastMinimum = 4.5;

//! A caption the view paints: its text and the anchor (x, baseline) the paint handler draws it at.
struct Caption
{
	QString text;
	int x;
	int baseline;
};

const std::array<Caption, 3>& captions()
{
	static const std::array<Caption, 3> list{{
		{QStringLiteral("ATTACK"), 6, 59},
		{QStringLiteral("RELEASE"), 48, 59},
		{QStringLiteral("VOICES"), 96, 59},
	}};
	return list;
}

//! The rect a caption's glyphs occupy, from the same font the view paints it with. The captions are
//! capitals, so the ink runs from the cap height above the baseline to the baseline itself.
QRect cellOf(const QFont& font, const Caption& caption)
{
	const QFontMetrics metrics(font);
	const int above = std::max(metrics.capHeight(), 1);
	return QRect(caption.x - 1, caption.baseline - above,
		metrics.horizontalAdvance(caption.text) + 2, above + 1);
}

/*! A cell's backdrop and ink, measured from its pixels: the backdrop is the median pixel (the
 *  surface the caption sits on carries most of the cell), the ink its 95th percentile (the glyph
 *  strokes' core). */
struct Reading
{
	QColor backdrop;
	QColor ink;
	int inkPixels = 0;   //!< pixels that stand 3:1 or more apart from the backdrop
	double contrast = 1.0;
};

Reading readCell(const QImage& image, const QRect& cell)
{
	std::vector<QColor> colours;
	colours.reserve(static_cast<std::size_t>(cell.width() * cell.height()));
	for (int y = cell.top(); y <= cell.bottom(); ++y)
	{
		for (int x = cell.left(); x <= cell.right(); ++x) { colours.push_back(image.pixelColor(x, y)); }
	}
	if (colours.empty()) { return {}; }
	std::sort(colours.begin(), colours.end(), [](const QColor& a, const QColor& b) {
		return a11y::relativeLuminance(a) < a11y::relativeLuminance(b);
	});

	Reading reading;
	reading.backdrop = colours[colours.size() / 2];
	reading.ink = colours[colours.size() * 95 / 100];
	reading.contrast = a11y::contrastRatio(reading.ink, reading.backdrop);
	for (const QColor& colour : colours)
	{
		if (a11y::contrastRatio(colour, reading.backdrop) >= 3.0) { ++reading.inkPixels; }
	}
	return reading;
}

} // namespace

class AudioFileProcessorViewTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		qputenv("LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR);
#endif
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(gui::getGUI() != nullptr);
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! Every caption the view paints has a legible backdrop of its own, not whatever artwork is under it.
	void captionsSitOnALegibleBackdrop()
	{
		const QImage image = renderView();
		QVERIFY2(!image.isNull(), "the AudioFileProcessor view could not be rendered");
		QVERIFY2(image.size() == QSize(250, 250), qPrintable(QStringLiteral("the view rendered as %1x%2")
			.arg(image.width()).arg(image.height())));

		if (qEnvironmentVariableIsSet("ZENE_GUI_SHOT_DIR"))
		{
			const QString path = QStringLiteral("%1/audio-file-processor-captions.png")
				.arg(qEnvironmentVariable("ZENE_GUI_SHOT_DIR"));
			QVERIFY2(image.save(path, "PNG"), qPrintable(path));
		}

		QStringList problems;
		for (const Caption& caption : captions())
		{
			const QString problem = captionProblem(image, m_captionFont, caption);
			if (!problem.isEmpty()) { problems << problem; }
		}
		QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
	}

private:
	/*! The real view on the real application. The instrument is loaded through the module beside
	 *  the test binary (the product's own plug-in load path), given the size the instrument window
	 *  gives it, and rendered: the returned image is what a person sees. */
	QImage renderView()
	{
		Engine::getSong()->clearProject();
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		if (track == nullptr) { return {}; }
		Instrument* instrument = track->loadInstrument(QStringLiteral("audiofileprocessor"));
		if (instrument == nullptr || instrument->nodeName().toLower() != QStringLiteral("audiofileprocessor"))
		{
			return {};
		}

		QWidget host;
		const std::unique_ptr<gui::PluginView> view{instrument->createView(&host)};
		if (view == nullptr) { return {}; }
		view->resize(view->sizeHint());
		m_captionFont = gui::adjustedToPixelSize(view->font(), SMALL_FONT_SIZE);
		host.show();
		view->show();
		if (!QTest::qWaitForWindowExposed(&host)) { return {}; }
		QApplication::processEvents();
		return view->grab().toImage();
	}

	//! One line naming what is wrong with @a caption's cell, or an empty string when it is legible.
	static QString captionProblem(const QImage& image, const QFont& font, const Caption& caption)
	{
		const QRect cell = cellOf(font, caption).intersected(image.rect());
		const Reading reading = readCell(image, cell);
		qInfo().noquote() << QStringLiteral("caption %1 at %2,%3..%4,%5: %6:1 between ink %7 and backdrop %8")
			.arg(caption.text)
			.arg(cell.left()).arg(cell.top()).arg(cell.right()).arg(cell.bottom())
			.arg(reading.contrast, 0, 'f', 2)
			.arg(reading.ink.name(), reading.backdrop.name());
		// The glyph strokes must be there at all: without them the cell would look legible because
		// nothing was drawn on it.
		const bool drawn = reading.inkPixels >= 8;
		if (drawn && reading.contrast >= TextContrastMinimum) { return {}; }
		return QStringLiteral("%1: %2:1 between ink %3 and backdrop %4 (%5 pixels off it)")
			.arg(caption.text)
			.arg(reading.contrast, 0, 'f', 2)
			.arg(reading.ink.name(), reading.backdrop.name())
			.arg(reading.inkPixels);
	}

	QTemporaryDir m_home;
	QFont m_captionFont;
};

QTEST_MAIN(AudioFileProcessorViewTest)

#include "AudioFileProcessorViewTest.moc"
