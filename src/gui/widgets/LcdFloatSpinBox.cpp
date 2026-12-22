/*
 * LcdFloatSpinBox.cpp - class LcdFloatSpinBox (LcdSpinBox for floats)
 *
 * Copyright (c) 2005-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2008 Paul Giblock <pgllama/at/gmail.com>
 * Copyright (c) 2020 Martin Pavelek <he29.HS/at/gmail.com>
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

#include "LcdFloatSpinBox.h"

#include <cmath>

#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QStyleOptionFrame>
#include <QVBoxLayout>

#include "AccessibleWidgets.h"
#include "CaptionMenu.h"
#include "DeprecationHelper.h"
#include "DesignTokens.h"
#include "embed.h"
#include "GuiApplication.h"
#include "KeyboardShortcuts.h"
#include "MainWindow.h"
#include "lmms_math.h"

namespace lmms::gui
{


LcdFloatSpinBox::LcdFloatSpinBox(int numWhole, int numFrac, const QString& name, QWidget* parent) :
	QWidget(parent),
	FloatModelView(new FloatModel(0, 0, 0, 0, nullptr, name, true), this),
	m_wholeDisplay(numWhole, parent, name, false),
	m_fractionDisplay(numFrac, parent, name, true),
	m_mouseMoving(false),
	m_intStep(false),
	m_origMousePos(),
	m_displayOffset(0)
{
	layoutSetup();
}


LcdFloatSpinBox::LcdFloatSpinBox(int numWhole, int numFrac, const QString& style, const QString& name, QWidget* parent) :
	QWidget(parent),
	FloatModelView(new FloatModel(0, 0, 0, 0, nullptr, name, true), this),
	m_wholeDisplay(numWhole, style, parent, name, false),
	m_fractionDisplay(numFrac, style, parent, name, true),
	m_mouseMoving(false),
	m_intStep(false),
	m_origMousePos(),
	m_displayOffset(0)
{
	layoutSetup(style);
}


void LcdFloatSpinBox::layoutSetup(const QString &style)
{
	// Assemble the LCD parts
	auto lcdLayout = new QHBoxLayout();

	m_wholeDisplay.setSeamless(false, true);
	m_fractionDisplay.setSeamless(true, false);

	lcdLayout->addWidget(&m_wholeDisplay);

	auto dotLabel = new QLabel("", this);
	QPixmap dotPixmap(embed::getIconPixmap(QString("lcd_" + style + "_dot").toUtf8().constData()));
	dotLabel->setPixmap(dotPixmap.copy(0, 0, dotPixmap.size().width(), dotPixmap.size().height() / 2));
	lcdLayout->addWidget(dotLabel);

	lcdLayout->addWidget(&m_fractionDisplay);

	lcdLayout->setContentsMargins(0, 0, 0, 0);
	lcdLayout->setSpacing(0);

	// Add space for label
	auto outerLayout = new QVBoxLayout();
	outerLayout->addLayout(lcdLayout);
	outerLayout->addSpacing(9);
	outerLayout->setContentsMargins(0, 0, 0, 0);
	outerLayout->setSizeConstraint(QLayout::SetFixedSize);
	this->setLayout(outerLayout);
	m_fieldWidth = outerLayout->sizeHint().width();
	updateSize();
	setFocusPolicy(Qt::TabFocus);  // 0.5.0 (theme 10): Tab reaches it; a click still leaves focus where it was
}


void LcdFloatSpinBox::setLabel(const QString& label)
{
	m_label = label;
	updateSize();
}


void LcdFloatSpinBox::updateSize()
{
	// The caption is painted in the interface font, not the digits' font: reserve its
	// own line and width so a label such as "BASE NOTE FREQ" is never clipped or laid
	// over its neighbour in the Microtuner's keymap range.
	const QFontMetrics labelMetrics(tokens::font(tokens::TextRole::Caption));
	const int labelWidth = m_label.isEmpty() ? 0
		: labelMetrics.horizontalAdvance(m_label) + 2 * tokens::space::xxs;
	const int labelHeight = m_label.isEmpty() ? tokens::space::md
		: qMax(tokens::space::md, labelMetrics.height());
	const int fieldHeight = qMax(m_wholeDisplay.height(), tokens::size::target);
	setFixedWidth(qMax(m_fieldWidth, labelWidth));
	setFixedHeight(fieldHeight + labelHeight);
}


void LcdFloatSpinBox::update()
{
	// The fraction's scale is 10^digits; fastPow10f() returns a float, so only ten powers of ten
	// fit the int it needs. A field made with more than that cannot show a number at all.
	constexpr int maxFractionDigits = 9;
	const int digits = m_fractionDisplay.numDigits();
	float value = model()->value();
	if (!LcdWidget::canShowAsInteger(value) || digits < 0 || digits > maxFractionDigits)
	{
		// No int cast is defined for NaN, an infinity or a value past the int range, and a model
		// can hold all three (fittedValue() clamps with std::clamp, which passes NaN through,
		// src/core/AutomatableModel.cpp:639). Both halves show the no-number text instead of a
		// number made of that undefined conversion (cluster new-p16-99).
		m_wholeDisplay.setValueUnavailable();
		m_fractionDisplay.setValueUnavailable();
		QWidget::update();
		return;
	}
	const int digitValue = static_cast<int>(fastPow10f(digits));
	int fraction = std::abs(std::round((value - static_cast<int>(value)) * digitValue));
	if (fraction == digitValue)
	{
		value += std::copysign(1, value);
		fraction = 0;
	}
	m_wholeDisplay.setValue(value);
	m_fractionDisplay.setValue(fraction);

	QWidget::update();
}


void LcdFloatSpinBox::contextMenuEvent(QContextMenuEvent* event)
{
	CaptionMenu contextMenu(model()->displayName());
	addDefaultActions(&contextMenu);
	contextMenu.exec(QCursor::pos());
}


void LcdFloatSpinBox::mousePressEvent(QMouseEvent* event)
{
	const auto pos = position(event);

	// switch between integer and fractional step based on cursor position
	m_intStep = pos.x() < m_wholeDisplay.width();

	if (event->button() == Qt::LeftButton &&
		!(event->modifiers() & KBD_COPY_MODIFIER) &&
		pos.y() < m_wholeDisplay.cellHeight() + 2)
	{
		m_mouseMoving = true;
		m_origMousePos = globalPosition(event);

		AutomatableModel *thisModel = model();
		if (thisModel)
		{
			thisModel->addJournalCheckPoint();
			thisModel->saveJournallingState(false);
		}
	}
	else
	{
		FloatModelView::mousePressEvent(event);
	}
}


void LcdFloatSpinBox::mouseMoveEvent(QMouseEvent* event)
{
	if (m_mouseMoving)
	{
		const auto globalPos = globalPosition(event);
		int dy = globalPos.y() - m_origMousePos.y();
		if (getGUI()->mainWindow()->isShiftPressed()) { dy = qBound(-4, dy/4, 4); }
		if (dy > 1 || dy < -1)
		{
			model()->setValue(model()->value() - dy / 2 * getStep());
			emit manualChange();
			m_origMousePos = globalPos;
		}
	}
}


void LcdFloatSpinBox::mouseReleaseEvent(QMouseEvent*)
{
	if (m_mouseMoving)
	{
		model()->restoreJournallingState();
		m_mouseMoving = false;
	}
}


void LcdFloatSpinBox::wheelEvent(QWheelEvent *event)
{
	if (event->angleDelta().y() == 0 && event->pixelDelta().y() == 0)
	{
		event->ignore();
		return;
	}

	// switch between integer and fractional step based on cursor position
	if (event->position().toPoint().x() < m_wholeDisplay.width()) { m_intStep = true; }
	else { m_intStep = false; }

	event->accept();
	constexpr int pixelsPerStep = 10;  // one discrete step per 10px of trackpad travel (new-p17-75)
	int steps = 0;
	if (event->angleDelta().y() != 0)
	{
		m_pixelWheelRemainder = 0;
		steps = (event->angleDelta().y() > 0 ? 1 : -1) * (event->inverted() ? -1 : 1);
	}
	else
	{
		const int pixels = event->pixelDelta().y() * (event->inverted() ? -1 : 1);
		if (m_pixelWheelRemainder * pixels < 0) { m_pixelWheelRemainder = 0; }
		m_pixelWheelRemainder += pixels;
		steps = m_pixelWheelRemainder / pixelsPerStep;
		m_pixelWheelRemainder -= steps * pixelsPerStep;
	}
	if (steps == 0) { return; }

	model()->setValue(model()->value() + steps * getStep());
	emit manualChange();
}


void LcdFloatSpinBox::keyPressEvent(QKeyEvent* event)
{
	// 0.5.0 (theme 10): as LcdSpinBox - the arrows step, PageUp/PageDown by ten steps, Home/End go to the ends,
	// Enter asks for a value; other keys pass on.
	const float step = model() != nullptr ? model()->step<float>() : 0.f;
	switch (a11y::spinKey(event->key(), model(), step, 10.f * step))
	{
		case a11y::SpinKey::Entered: enterValue(); break;
		case a11y::SpinKey::Stepped: emit manualChange(); break;
		default: QWidget::keyPressEvent(event); return;
	}
	event->accept();
}


void LcdFloatSpinBox::mouseDoubleClickEvent(QMouseEvent *)
{
	enterValue();
}


void LcdFloatSpinBox::enterValue()
{
	bool ok;
	float newVal;

	newVal = QInputDialog::getDouble(
			this, tr("Set value"),
			tr("Please enter a new value between %1 and %2:").
				arg(model()->minValue()).
				arg(model()->maxValue()),
			model()->value(),
			model()->minValue(),
			model()->maxValue(),
			m_fractionDisplay.numDigits(), &ok);

	if (ok)
	{
		model()->setValue(newVal);
	}
}


float LcdFloatSpinBox::getStep() const
{
	if (m_intStep) { return 1; }
	else { return model()->step<float>(); }
}


void LcdFloatSpinBox::paintEvent(QPaintEvent*)
{
	QPainter p(this);

	// Border
	QStyleOptionFrame opt;
	opt.initFrom(this);
	opt.state = QStyle::State_Sunken;
	opt.rect = QRect(0, 0, width() - 1, m_wholeDisplay.height());
	style()->drawPrimitive(QStyle::PE_Frame, &opt, &p, this);

	// Label
	if (!m_label.isEmpty())
	{
		// The same font the width and height were reserved for (updateSize): the label
		// sits in its own line under the field, aligned bottom so ascenders and
		// descenders stay inside the widget.
		p.setFont(tokens::font(tokens::TextRole::Caption));
		const QRect labelRect(0, m_wholeDisplay.height(), width(), height() - m_wholeDisplay.height());
		p.setPen(m_wholeDisplay.textShadowColor());
		p.drawText(labelRect.translated(1, 1), Qt::AlignHCenter | Qt::AlignBottom, m_label);
		p.setPen(m_wholeDisplay.textColor());
		p.drawText(labelRect, Qt::AlignHCenter | Qt::AlignBottom, m_label);
	}
}


} // namespace lmms::gui
