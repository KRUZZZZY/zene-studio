/*
 * LedCheckBox.cpp - class LedCheckBox, an improved QCheckBox
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include "LedCheckBox.h"
#include "ControlCues.h"

#include <QFontMetrics>
#include <QPainter>
#include <array>

#include "DeprecationHelper.h"
#include "DesignTokens.h"
#include "embed.h"
#include "FontHelper.h"

namespace lmms::gui
{


static const auto names = std::array<QString, 3>
{
	"led_yellow", "led_green", "led_red"
} ;



//! The palette colour an LED of @a color paints when it is on: the amber dot, the transport's green
//! and the record red - the roles the palette has for those three colours. Until new-p18-45 the
//! indicator painted `accent` whatever the caller chose, so `EffectView`'s red corruption warning
//! (src/gui/EffectView.cpp:309) and every plugin's green toggle looked like a plain yellow one.
static const QColor& onColor(const tokens::Palette& pal, LedCheckBox::LedColor color)
{
	switch (color)
	{
		case LedCheckBox::LedColor::Green: return pal.play;
		case LedCheckBox::LedColor::Red: return pal.record;
		case LedCheckBox::LedColor::Yellow: break;
	}
	return pal.warning;
}




LedCheckBox::LedCheckBox( const QString & _text, QWidget * _parent,
				const QString & _name, LedColor _color, bool legacyMode ) :
	AutomatableButton( _parent, _name ),
	m_text( _text ),
	m_legacyMode(legacyMode)
{
	setLedColor(_color);
}




LedCheckBox::LedCheckBox( QWidget * _parent,
				const QString & _name, LedColor _color, bool legacyMode ) :
	LedCheckBox( QString(), _parent, _name, _color, legacyMode )
{
}

void LedCheckBox::setText( const QString &s )
{
	m_text = s;
	onTextUpdated();
}




void LedCheckBox::paintEvent( QPaintEvent * pe )
{
	if (!m_legacyMode)
	{
		paintNonLegacy(pe);
	}
	else
	{
		paintLegacy(pe);
	}
}




void LedCheckBox::setLedColor(LedColor color)
{
	m_ledColor = color;

	setCheckable( true );

	m_ledOnPixmap = embed::getIconPixmap(names[static_cast<std::size_t>(color)].toUtf8().constData());
	m_ledOffPixmap = embed::getIconPixmap("led_off");

	if (m_legacyMode){ setFont(adjustedToPixelSize(font(), DEFAULT_FONT_SIZE)); }

	setText( m_text );
}




void LedCheckBox::onTextUpdated()
{
	QFontMetrics const fm = fontMetrics();
	// Legacy mode paints its text in the caption token (paintLegacy), which follows the interface's text size:
	// wide enough for that too, so a larger text size does not cut the label off.
	int const advance = m_legacyMode
		? std::max(fm.horizontalAdvance(text()), QFontMetrics(tokens::font(tokens::TextRole::Caption)).horizontalAdvance(text()))
		: fm.horizontalAdvance(text());

	int const width = m_ledOffPixmap.width() + 5 + advance;
	// Legacy mode paints the caption in the box the LED artwork occupies, so that box has to hold the
	// caption's line too: the theme directory is the user's (SetupDialog), and its led_off may be shorter
	// than the caption font, which would otherwise cut the label to the artwork's height. paintLegacy()
	// draws in this same height.
	int const height = m_legacyMode
		? std::max(m_ledOffPixmap.height(), QFontMetrics(tokens::font(tokens::TextRole::Caption)).height())
		: qMax(m_ledOffPixmap.height(), fm.height());

	setFixedSize(width, height);
}

void LedCheckBox::paintIndicator(QPainter& p, const QRect& box) const
{
	// 0.5.0 (docs/UI-SHELL.md §1): a flat indicator in place of the LED bitmaps - a dot in the LED
	// colour the caller chose when on, a muted ring when off - centred in the box the old LED occupied.
	const tokens::Palette& pal = tokens::palette();
	const qreal d = std::min(box.width(), box.height()) * 0.7;
	const QRectF dot(box.center().x() - d / 2.0 + 0.5, box.center().y() - d / 2.0 + 0.5, d, d);
	p.setRenderHint(QPainter::Antialiasing);
	const bool hot = cues::hovered(this);  // 0.5.0 theme 23: the hover state brightens the indicator, on or off
	if (model() != nullptr && model()->value())
	{
		QColor lit = onColor(pal, m_ledColor);
		if (hot) { lit = lit.lighter(125); }
		p.setPen(Qt::NoPen);
		p.setBrush(!isEnabled() ? pal.textDisabled : lit);
	}
	else
	{
		p.setPen(QPen(!isEnabled() ? pal.textDisabled : hot ? pal.text : pal.textMuted, 1.4));
		p.setBrush(Qt::NoBrush);
	}
	p.drawEllipse(dot);
}

void LedCheckBox::paintLegacy(QPaintEvent*)
{
	QPainter p(this);
	// The artwork may be shorter than the widget (a theme's LED): the indicator keeps its own size and
	// sits centred in the box, the way paintNonLegacy() centres it. With the shipped 16 x 14 artwork the
	// box is the artwork's height, so this is the same top-left rect as before.
	const int indicatorY = (height() - m_ledOffPixmap.height()) / 2;
	paintIndicator(p, QRect(0, indicatorY, m_ledOffPixmap.width(), m_ledOffPixmap.height()));
	p.setFont(tokens::font(tokens::TextRole::Caption));
	p.setPen(isEnabled() ? tokens::palette().text : tokens::palette().textDisabled);
	p.drawText(QRect(m_ledOffPixmap.width() + 3, 0, width(), height()), Qt::AlignVCenter | Qt::AlignLeft, text());
}

void LedCheckBox::paintNonLegacy(QPaintEvent*)
{
	QPainter p(this);
	paintIndicator(p, QRect(0, rect().height() / 2 - m_ledOffPixmap.height() / 2, m_ledOffPixmap.width(), m_ledOffPixmap.height()));
	QRect r = rect();
	r -= QMargins(m_ledOffPixmap.width() + 5, 0, 0, 0);
	p.setPen(isEnabled() ? tokens::palette().text : tokens::palette().textDisabled);
	p.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, text());
}

} // namespace lmms::gui
