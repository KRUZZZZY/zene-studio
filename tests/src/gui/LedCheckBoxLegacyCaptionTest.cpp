/*
 * LedCheckBoxLegacyCaptionTest.cpp - a legacy LED checkbox holds its caption whatever LED artwork the theme has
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
 * License along with this program (see COPYING);
 * if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 *
 */
/*! cluster new-p10-191: the artwork is the user's. SetupDialog's "Theme directory" and
 *  GuiApplication's `artwork` search path put a chosen theme's images first, so a theme may ship a
 *  led_off shorter than the caption font. The legacy widget used to take its height from that image
 *  alone and paint the caption inside it, which cut the label off vertically (a 4 px box drew 193 of
 *  "Interpolation"'s 327 ink pixels). The box must hold the caption's line, and the paint path must
 *  use that height.
 */

#include <QtTest>

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QPixmapCache>
#include <QSize>
#include <QTemporaryDir>

#include "DesignTokens.h"
#include "embed.h"
#include "Engine.h"
#include "LedCheckBox.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The shape a user theme can supply: LED artwork shorter than the caption font's line (4 against 12).
constexpr int shortLedWidth = 16;
constexpr int shortLedHeight = 4;
//! A caption the tree really uses (plugins/BitInvader), with an ascender and a descender.
const QString captionText = QStringLiteral("Interpolation");

//! Writes a @a shortLedWidth x @a shortLedHeight dot as @a name into @a dir.
bool saveArtwork(const QString& dir, const char* name, const QColor& colour)
{
	QImage image(shortLedWidth, shortLedHeight, QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.setRenderHint(QPainter::Antialiasing);
	p.setPen(Qt::NoPen);
	p.setBrush(colour);
	p.drawEllipse(0, 0, shortLedWidth - 1, shortLedHeight - 1);
	p.end();
	return image.save(QStringLiteral("%1/%2").arg(dir, QString::fromLatin1(name)), "PNG");
}

//! The caption font as paintLegacy() builds it.
QFont captionFont() { return tokens::font(tokens::TextRole::Caption); }

//! The rows that carry glyph ink in @a image.
int inkRows(const QImage& image)
{
	int rows = 0;
	for (int y = 0; y < image.height(); ++y)
	{
		for (int x = 0; x < image.width(); ++x)
		{
			if (qAlpha(image.pixel(x, y)) > 0) { ++rows; break; }
		}
	}
	return rows;
}

//! The caption's ink as it looks when its line fits: drawn with the caption font in a box exactly as
//! tall as that font's line, at @a x, so the vertical placement matches the widget's own paint path.
int referenceInkRows(int x, int width)
{
	const int line = QFontMetrics(captionFont()).height();
	QImage image(width, line, QImage::Format_ARGB32_Premultiplied);
	image.fill(Qt::transparent);
	QPainter p(&image);
	p.setFont(captionFont());
	p.setPen(Qt::white);
	p.drawText(QRect(x, 0, width - x, line), Qt::AlignVCenter | Qt::AlignLeft, captionText);
	p.end();
	return inkRows(image);
}

//! The rows in which the widget's own painting differs from the same widget with no caption: its glyphs.
int widgetInkRows(LedCheckBox& led)
{
	LedCheckBox bare(QString(), nullptr, QString(), LedCheckBox::LedColor::Green);
	bare.setFixedSize(led.size());
	const QImage painted = led.grab().toImage().convertToFormat(QImage::Format_ARGB32);
	const QImage empty = bare.grab().toImage().convertToFormat(QImage::Format_ARGB32);
	if (painted.size() != empty.size()) { return -1; }
	int rows = 0;
	for (int y = 0; y < painted.height(); ++y)
	{
		for (int x = 0; x < painted.width(); ++x)
		{
			if (painted.pixel(x, y) != empty.pixel(x, y)) { ++rows; break; }
		}
	}
	return rows;
}

} // namespace

class LedCheckBoxLegacyCaptionTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		// A theme directory with short LED artwork, on the one artwork search path the loader reads.
		QVERIFY(m_theme.isValid());
		QVERIFY(saveArtwork(m_theme.path(), "led_off.png", QColor(0x6a, 0x70, 0x7a)));
		QVERIFY(saveArtwork(m_theme.path(), "led_green.png", QColor(0x2f, 0xc9, 0xb5)));
		QDir::addSearchPath(QStringLiteral("artwork"), m_theme.path());
		QPixmapCache::clear();
		Engine::init(true);  // a widget's models need the engine
	}

	void cleanupTestCase()
	{
		Engine::destroy();
		QDir::setSearchPaths(QStringLiteral("artwork"), {});
		QPixmapCache::clear();
	}

	//! The fixture is what the widget sizes itself by: the theme's short artwork, not the bundled one.
	void theThemeArtworkIsTheOneLoaded()
	{
		QCOMPARE(embed::getIconPixmap("led_off").size(), QSize(shortLedWidth, shortLedHeight));
		QVERIFY2(QFontMetrics(captionFont()).height() > shortLedHeight,
			"the fixture would not exercise the bug");
	}

	//! cluster new-p10-191: the box holds the caption's line even when the artwork is shorter than it.
	void aShortLedStillLeavesRoomForTheCaption()
	{
		LedCheckBox led(captionText, nullptr, QString(), LedCheckBox::LedColor::Green);
		const int line = QFontMetrics(captionFont()).height();
		QVERIFY2(led.height() >= line,
			qPrintable(QStringLiteral("the legacy box is %1 px for a %2 px caption line")
				.arg(led.height()).arg(line)));
	}

	//! The paint path uses that height: the caption's ink is whole, not cut down to the artwork.
	void aShortLedDoesNotClipTheCaption()
	{
		LedCheckBox led(captionText, nullptr, QString(), LedCheckBox::LedColor::Green);
		const int expected = referenceInkRows(shortLedWidth + 3, led.width());
		const int painted = widgetInkRows(led);
		QVERIFY2(expected > 0, "the reference painted nothing");
		QCOMPARE(painted, expected);
	}

private:
	QTemporaryDir m_theme;
};

QTEST_MAIN(LedCheckBoxLegacyCaptionTest)
#include "LedCheckBoxLegacyCaptionTest.moc"
