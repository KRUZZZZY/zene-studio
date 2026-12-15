/*
 * SurroundPanner.cpp - the surround panner's window: a room to place a channel in, its LFE send and spread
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

#include "SurroundPanner.h"

#include <algorithm>
#include <functional>

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include "DeprecationHelper.h"
#include "CommandForm.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "MixerSurround.h"

namespace lmms::gui
{

namespace
{

//! The room seen from above, front at the top: the speakers of @a format and the channel's point.
class PannerPad : public QWidget
{
public:
	PannerPad(surround::Format format, QPointF point, QWidget* parent) :
		QWidget(parent), m_format(format), m_point(point)
	{
		setMinimumSize(200, 200);
		setAccessibleName(QObject::tr("Surround position"));
		setCursor(Qt::CrossCursor);
		// 0.5.0 theme 16: the arrow keys move the point (Shift: a larger step); each step is one call.
		setFocusPolicy(Qt::StrongFocus);
		describePoint();
	}

	QPointF point() const { return m_point; }
	void setFormat(surround::Format format)
	{
		if (m_format == format) { return; }
		m_format = format;
		update();
	}
	//! Called when a drag ends, with the point.
	std::function<void()> released;

protected:
	void paintEvent(QPaintEvent*) override
	{
		const tokens::Palette& pal = tokens::palette();
		QPainter p(this);
		p.setRenderHint(QPainter::Antialiasing);
		p.fillRect(rect(), pal.control);
		p.setPen(pal.separator);
		p.drawRect(room());
		p.drawLine(toWidget({-1.0, 0.0}), toWidget({1.0, 0.0}));
		p.drawLine(toWidget({0.0, -1.0}), toWidget({0.0, 1.0}));
		drawSpeakers(p, pal);
		p.setPen(QPen(pal.textOnAccent, 1.5));
		p.setBrush(pal.accent);
		p.drawEllipse(toWidget(m_point), 7.0, 7.0);
		if (hasFocus())
		{
			p.setPen(QPen(pal.focusRing, tokens::focusRingWidth()));
			p.setBrush(Qt::NoBrush);
			p.drawRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0));
		}
	}

	void keyPressEvent(QKeyEvent* event) override
	{
		const QPointF direction = arrowDirection(event->key());
		if (direction.isNull())
		{
			QWidget::keyPressEvent(event);
			return;
		}
		const double step = event->modifiers() & Qt::ShiftModifier ? 0.25 : 0.05;
		setPoint(m_point + direction * step);
		if (released) { released(); }
	}

	void mousePressEvent(QMouseEvent* event) override
	{
		if (event->button() == Qt::LeftButton) { moveTo(positionF(event)); }
		else { QWidget::mousePressEvent(event); }
	}
	void mouseMoveEvent(QMouseEvent* event) override
	{
		if (event->buttons() & Qt::LeftButton) { moveTo(positionF(event)); }
		else { QWidget::mouseMoveEvent(event); }
	}
	void mouseReleaseEvent(QMouseEvent* event) override
	{
		if (event->button() != Qt::LeftButton)
		{
			QWidget::mouseReleaseEvent(event);
			return;
		}
		moveTo(positionF(event));
		if (released) { released(); }
	}

private:
	void drawSpeakers(QPainter& p, const tokens::Palette& pal)
	{
		const QStringList names = surround::channelLabels(m_format);
		p.setFont(tokens::font(tokens::TextRole::Caption));
		if (surround::isDiscrete(m_format))
		{
			// A discrete layout has no speaker positions: draw its channels as an index strip, not as a room.
			// Q050-155.1: up to 64 of them, so the strip wraps into rows of sixteen, the first row at the top.
			const int count = surround::channelCount(m_format);
			const int columns = std::clamp(count, 1, 16);
			const int rows = (count + columns - 1) / columns;
			const QRectF area = room();
			const double step = area.width() / columns;
			for (int c = 0; c < count; ++c)
			{
				p.setPen(pal.textMuted);
				p.setBrush(pal.panel);
				const double top = area.bottom() - 20.0 * (rows - c / columns);
				const QRectF cell(area.left() + (c % columns) * step, top, std::max(1.0, step - 4.0), 16.0);
				p.drawRect(cell);
				p.setPen(pal.text);
				p.drawText(cell, Qt::AlignCenter, names.value(c));
			}
			return;
		}
		for (int c = 0; c < surround::channelCount(m_format); ++c)
		{
			if (surround::roleOf(m_format, c) == surround::Role::Lfe) { continue; }
			float x = 0.f;
			float y = 0.f;
			surround::speakerPoint(m_format, c, &x, &y);
			const QPointF at = toWidget({x, y});
			p.setPen(pal.textMuted);
			p.setBrush(pal.panel);
			p.drawRect(QRectF(at.x() - 6.0, at.y() - 6.0, 12.0, 12.0));
			p.setPen(pal.text);
			p.drawText(QRectF(at.x() - 20.0, at.y() + (y > 0.f ? 8.0 : -24.0), 40.0, 16.0), Qt::AlignCenter, names.value(c));
		}
	}

	//! The square the room is drawn in, inset so the speakers' labels fit.
	QRectF room() const
	{
		const double side = std::min(width(), height()) - 56.0;
		return {(width() - side) / 2.0, (height() - side) / 2.0, side, side};
	}

	QPointF toWidget(QPointF point) const
	{
		const QRectF r = room();
		return {r.center().x() + point.x() * r.width() / 2.0, r.center().y() - point.y() * r.height() / 2.0};
	}

	void moveTo(QPointF at)
	{
		const QRectF r = room();
		setPoint({(at.x() - r.center().x()) / (r.width() / 2.0), (r.center().y() - at.y()) / (r.height() / 2.0)});
	}

	void setPoint(QPointF point)
	{
		m_point = {std::clamp(point.x(), -1.0, 1.0), std::clamp(point.y(), -1.0, 1.0)};
		describePoint();
		update();
	}

	//! The point as a screen reader reads it: left/right and front/back, -1..1.
	void describePoint()
	{
		const QString text = QObject::tr("Left-right %1, back-front %2 (arrow keys move it)")
			.arg(m_point.x(), 0, 'f', 2).arg(m_point.y(), 0, 'f', 2);
		if (accessibleDescription() != text) { setAccessibleDescription(text); }
	}

	static QPointF arrowDirection(int key)
	{
		switch (key)
		{
		case Qt::Key_Left: return {-1.0, 0.0};
		case Qt::Key_Right: return {1.0, 0.0};
		case Qt::Key_Up: return {0.0, 1.0};
		case Qt::Key_Down: return {0.0, -1.0};
		default: return {};
		}
	}

	surround::Format m_format;
	QPointF m_point;
};

//! A percentage slider and the number beside it: the one row the form shows for a 0..1 value.
struct PercentControl
{
	QSlider* slider = nullptr;
	QLabel* readout = nullptr;
};

//! A 0..1 @a value as its slider and its visible readout, the readout kept in step with the handle.
PercentControl percentControl(const QString& name, double value, QWidget* parent)
{
	auto* slider = new QSlider(Qt::Horizontal, parent);
	slider->setRange(0, 100);
	slider->setValue(static_cast<int>(value * 100.0 + 0.5));
	auto* readout = new QLabel(parent);
	readout->setObjectName(name);
	readout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
	readout->setMinimumWidth(readout->fontMetrics().horizontalAdvance(QStringLiteral("100 %")));
	//! The number is on screen, on hover and to a screen reader: one text, so none of them can go stale (D-VAL1).
	const auto describe = [slider, readout] {
		const QString text = QObject::tr("%1 %").arg(slider->value());
		readout->setText(text);
		slider->setToolTip(text);
		slider->setAccessibleDescription(text);
	};
	QObject::connect(slider, &QSlider::valueChanged, readout, describe);
	describe();
	return {slider, readout};
}

//! The form row of a percent control: the slider, then its number.
QWidget* percentRow(const PercentControl& control, QWidget* parent)
{
	auto* row = new QWidget(parent);
	auto* layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(control.slider, 1);
	layout->addWidget(control.readout);
	return row;
}

//! The window's controls, and the one call they make when a change ends.
struct Controls
{
	QString channelId;
	PannerPad* pad = nullptr;
	PercentControl lfe;
	PercentControl spread;
	QCheckBox* enabled = nullptr;
	QLabel* destination = nullptr;

	void commit(QWidget* parent, QJsonObject changed) const
	{
		changed.insert(QStringLiteral("channel"), channelId);
		runCommand(parent, CommandCall{QStringLiteral("mixer.surround_pan"), changed, {}, QString(), false});
	}

	bool currentEnabled() const
	{
		const QJsonArray channels = ControlRegistry::instance()->invoke(QStringLiteral("mixer.surround_get"),
			{{QStringLiteral("channel"), channelId}}).result.value(QStringLiteral("channels")).toArray();
		return channels.isEmpty() ? enabled->isChecked() : channels.at(0).toObject().value(QStringLiteral("pan")).toObject()
			.value(QStringLiteral("enabled")).toBool(enabled->isChecked());
	}
};

//! The format the panner pans into: the first surround channel the channel sends into, else 5.1.
surround::Format targetFormat(const QJsonObject& state, QString* into)
{
	surround::Format format = surround::Format::Surround51;
	const QJsonArray sends = state.value(QStringLiteral("surround_sends")).toArray();
	if (sends.isEmpty()) { return format; }
	const QJsonObject first = sends.at(0).toObject();
	surround::formatFromName(first.value(QStringLiteral("format")).toString(), &format);
	*into = QStringLiteral("%1 (%2)").arg(first.value(QStringLiteral("to")).toString(), first.value(QStringLiteral("format")).toString());
	return format;
}

QString destinationText(const QString& into)
{
	return into.isEmpty() ? QObject::tr("This channel sends into no surround channel: route it into one "
		"(set to LCR, quad, 5.1 or 7.1) for the panner to act.") : QObject::tr("Pans into %1.").arg(into);
}

void refreshRoute(const Controls& controls)
{
	const QJsonArray channels = ControlRegistry::instance()->invoke(QStringLiteral("mixer.surround_get"),
		{{QStringLiteral("channel"), controls.channelId}}).result.value(QStringLiteral("channels")).toArray();
	if (channels.isEmpty()) { return; }
	QString into;
	const surround::Format format = targetFormat(channels.at(0).toObject(), &into);
	controls.pad->setFormat(format);
	const QString text = destinationText(into);
	if (controls.destination->text() != text) { controls.destination->setText(text); }
}

//! A slider commits when it is let go, and on a keyboard step (no drag under way).
void commitOnChange(QSlider* slider, QDialog* dialog, const Controls& controls, const QString& field)
{
	const auto commit = [dialog, controls, slider, field] {
		QJsonObject changed{{field, slider->value() / 100.0}, {QStringLiteral("enabled"), controls.currentEnabled()}};
		controls.commit(dialog, changed);
	};
	QObject::connect(slider, &QSlider::sliderReleased, dialog, commit);
	QObject::connect(slider, &QSlider::valueChanged, dialog, [slider, commit] {
		if (!slider->isSliderDown()) { commit(); }
	});
}

void connectControls(QDialog* dialog, const Controls& controls)
{
	controls.pad->released = [dialog, controls] {
		const QSignalBlocker quiet(controls.enabled);
		controls.enabled->setChecked(true);  // placing the channel turns the panner on
		const QPointF point = controls.pad->point();
		controls.commit(dialog, {{QStringLiteral("x"), point.x()}, {QStringLiteral("y"), point.y()}, {QStringLiteral("enabled"), true}});
	};
	commitOnChange(controls.lfe.slider, dialog, controls, QStringLiteral("lfe"));
	commitOnChange(controls.spread.slider, dialog, controls, QStringLiteral("spread"));
	QObject::connect(controls.enabled, &QCheckBox::toggled, dialog, [dialog, controls](bool checked) {
		controls.commit(dialog, {{QStringLiteral("enabled"), checked}});
	});
}

} // namespace

void showSurroundPanner(const QString& channelId, QWidget* parent)
{
	const QJsonArray channels = ControlRegistry::instance()->invoke(QStringLiteral("mixer.surround_get"),
		{{QStringLiteral("channel"), channelId}}).result.value(QStringLiteral("channels")).toArray();
	const QJsonObject state = channels.isEmpty() ? QJsonObject() : channels.at(0).toObject();
	const QJsonObject pan = state.value(QStringLiteral("pan")).toObject();
	QString into;
	const surround::Format format = targetFormat(state, &into);

	auto* dialog = new QDialog(parent);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->setWindowTitle(QObject::tr("Surround Panner - %1").arg(state.value(QStringLiteral("name")).toString()));
	dialog->setProperty("controlCommand", QStringLiteral("mixer.surround_pan"));
	Controls controls{channelId, new PannerPad(format, {pan.value(QStringLiteral("x")).toDouble(0.0), pan.value(QStringLiteral("y")).toDouble(1.0)}, dialog),
		percentControl(QStringLiteral("surroundLfeValue"), pan.value(QStringLiteral("lfe")).toDouble(), dialog),
		percentControl(QStringLiteral("surroundSpreadValue"), pan.value(QStringLiteral("spread")).toDouble(), dialog),
		new QCheckBox(QObject::tr("Panner on"), dialog), new QLabel(destinationText(into), dialog)};
	controls.enabled->setChecked(pan.value(QStringLiteral("enabled")).toBool());
	controls.lfe.slider->setAccessibleName(QObject::tr("LFE send"));
	controls.spread.slider->setAccessibleName(QObject::tr("Spread"));

	auto* layout = new QVBoxLayout(dialog);
	layout->addWidget(controls.destination);
	layout->addWidget(controls.pad, 1);
	auto* form = new QFormLayout;
	form->addRow(QObject::tr("LFE"), percentRow(controls.lfe, dialog));
	form->addRow(QObject::tr("Spread"), percentRow(controls.spread, dialog));
	form->addRow(QString(), controls.enabled);
	layout->addLayout(form);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
	layout->addWidget(buttons);
	connectControls(dialog, controls);
	auto* refresh = new QTimer(dialog);
	refresh->setObjectName(QStringLiteral("surroundPannerRefresh"));
	refresh->setInterval(250);
	QObject::connect(refresh, &QTimer::timeout, dialog, [controls] { refreshRoute(controls); });
	refresh->start();
	dialog->show();
}

} // namespace lmms::gui
