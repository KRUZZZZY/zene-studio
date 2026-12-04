/*
 * LedCheckBoxColorTest.cpp - an LED check box is painted in the colour its caller chose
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

/*! new-p18-45: the LED colour a caller asks for was ignored when painting.
 *
 *  0.5.0 lane 3 (commit 68acfcd27c) replaced the LED bitmaps with a flat indicator and painted it
 *  `tokens::palette().accent` whenever the toggle was on: `LedColor` only chose which pixmap was
 *  loaded, and the pixmap was kept for its SIZE. A yellow, green and red LED therefore looked
 *  identical, and the two colours that carry meaning were lost: `EffectView`'s bypass LED is green
 *  while the effect runs and turns red when the engine mutes corrupted audio
 *  (src/gui/EffectView.cpp:96 and :309), and every plugin's green toggle (src/gui/Controls.cpp:101,
 *  src/gui/LadspaControlView.cpp:65, plugins/WaveShaper/WaveShaperControlDialog.cpp:103) said the
 *  same nothing as a plain yellow one.
 *
 *  The widget is rendered the way the window system draws it and the pixels are read back: the dot
 *  is a solid fill, so the colour the caller chose is the colour of the inside of the dot, and no
 *  other LED colour may appear anywhere in the image. The palette is read from `tokens::palette()`,
 *  so the cases hold under every shipped theme rather than against a hard-coded value.
 */

#include <QtTest>

#include <memory>

#include <QImage>
#include <QPainter>
#include <QTemporaryDir>

#include "AutomatableModel.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "LedCheckBox.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The colour nothing paints, so a pixel still holding it was left alone by the widget.
const QColor Unpainted(1, 2, 3);

//! The widget as the window system draws it. The widget paints no background, so everything it does
//! not touch keeps Unpainted and an off LED can be told apart from a filled one.
QImage painted(LedCheckBox& box)
{
	QImage canvas(box.size(), QImage::Format_ARGB32);
	canvas.fill(Unpainted);
	QPainter painter(&canvas);
	box.render(&painter);
	painter.end();
	return canvas;
}

//! Whether any pixel of @a image is exactly @a colour (the dot's fill is solid, so it is).
bool holds(const QImage& image, const QColor& colour)
{
	for (int y = 0; y < image.height(); ++y)
	{
		for (int x = 0; x < image.width(); ++x)
		{
			if (QColor::fromRgb(image.pixel(x, y)) == colour) { return true; }
		}
	}
	return false;
}

//! How many pixels the widget painted at all.
int paintedPixels(const QImage& image)
{
	int count = 0;
	for (int y = 0; y < image.height(); ++y)
	{
		for (int x = 0; x < image.width(); ++x)
		{
			if (QColor::fromRgb(image.pixel(x, y)) != Unpainted) { ++count; }
		}
	}
	return count;
}

//! A red LED that is on, the state a caller that asks for a colour means: created with empty text so
//! the caption cannot put a palette colour of its own into the image.
LedCheckBox* litLed(LedCheckBox::LedColor colour, bool legacyMode = true)
{
	auto* box = new LedCheckBox(QString(), nullptr, QStringLiteral("led"), colour, legacyMode);
	box->model()->setValue(true);
	return box;
}

} // namespace

class LedCheckBoxColorTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);  // the real interface: the icon set the LED box sizes itself from
		QVERIFY(getGUI() != nullptr);
	}

	void cleanupTestCase()
	{
		if (Engine::getSong() != nullptr) { Engine::destroy(); }
	}

	//! The finding itself: yellow, green and red are three different colours on screen, each the
	//! palette role of the colour the caller asked for.
	void theLedIsPaintedTheColourItsCallerChose_data()
	{
		QTest::addColumn<int>("ledColour");
		QTest::addColumn<QColor>("role");
		const tokens::Palette& pal = tokens::palette();
		QTest::newRow("yellow") << static_cast<int>(LedCheckBox::LedColor::Yellow) << pal.warning;
		QTest::newRow("green") << static_cast<int>(LedCheckBox::LedColor::Green) << pal.play;
		QTest::newRow("red") << static_cast<int>(LedCheckBox::LedColor::Red) << pal.record;
	}

	void theLedIsPaintedTheColourItsCallerChose()
	{
		QFETCH(int, ledColour);
		QFETCH(QColor, role);
		std::unique_ptr<LedCheckBox> box(litLed(static_cast<LedCheckBox::LedColor>(ledColour)));
		QVERIFY2(box->width() > 4 && box->height() > 4, "the LED box has no size: the icon set did not load");
		const QImage image = painted(*box);
		QVERIFY2(holds(image, role), qPrintable(QStringLiteral("the lit LED is not painted %1").arg(role.name())));
		const tokens::Palette& pal = tokens::palette();
		for (const QColor& other : {pal.warning, pal.play, pal.record})
		{
			if (other == role) { continue; }
			QVERIFY2(!holds(image, other), qPrintable(QStringLiteral("the lit LED is also painted %1").arg(other.name())));
		}
	}

	//! The failure path: an LED that is off has no fill, so it cannot show a colour it was not given
	//! either - the muted ring is the only thing painted.
	void anOffLedPaintsNoFill()
	{
		std::unique_ptr<LedCheckBox> box(new LedCheckBox(QString(), nullptr, QStringLiteral("off"),
			LedCheckBox::LedColor::Red));
		const QImage image = painted(*box);
		const tokens::Palette& pal = tokens::palette();
		for (const QColor& colour : {pal.warning, pal.play, pal.record})
		{
			QVERIFY2(!holds(image, colour), qPrintable(QStringLiteral("an off LED is filled %1").arg(colour.name())));
		}
		QVERIFY2(paintedPixels(image) > 0, "an off LED painted no ring at all");
	}

	//! The disabled sibling path: a disabled lit LED takes the disabled ink, as it did before the fix.
	void aDisabledLedTakesTheDisabledInk()
	{
		std::unique_ptr<LedCheckBox> box(litLed(LedCheckBox::LedColor::Red));
		box->setEnabled(false);
		const QImage image = painted(*box);
		QVERIFY2(holds(image, tokens::palette().textDisabled), "a disabled lit LED is not painted the disabled ink");
		QVERIFY2(!holds(image, tokens::palette().record), "a disabled lit LED is painted its colour anyway");
	}

	//! The reconfiguration path, which is how a running effect tells corruption from health:
	//! `EffectView::showCorruptionMuting()` (src/gui/EffectView.cpp:309) calls setLedColor() on a live
	//! widget, so the new colour has to be what the next paint uses.
	void changingTheColourRepaintsIt()
	{
		std::unique_ptr<LedCheckBox> box(litLed(LedCheckBox::LedColor::Green));
		QVERIFY2(holds(painted(*box), tokens::palette().play), "the green LED is not painted green to begin with");
		box->setLedColor(LedCheckBox::LedColor::Red);
		const QImage image = painted(*box);
		QVERIFY2(holds(image, tokens::palette().record), "the recoloured LED is not painted the red it was given");
		QVERIFY2(!holds(image, tokens::palette().play), "the recoloured LED is still painted the colour it had");
	}

	//! Both paint modes draw the same indicator, so the choice has to reach the flat (non-legacy) one
	//! too: `paintNonLegacy` is the path a caller that passes legacyMode = false takes.
	void bothPaintModesUseTheChosenColour()
	{
		std::unique_ptr<LedCheckBox> legacy(litLed(LedCheckBox::LedColor::Red, true));
		std::unique_ptr<LedCheckBox> flat(litLed(LedCheckBox::LedColor::Red, false));
		QVERIFY2(holds(painted(*legacy), tokens::palette().record), "the legacy LED is not painted its colour");
		QVERIFY2(holds(painted(*flat), tokens::palette().record), "the flat LED is not painted its colour");
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(LedCheckBoxColorTest)
#include "LedCheckBoxColorTest.moc"
