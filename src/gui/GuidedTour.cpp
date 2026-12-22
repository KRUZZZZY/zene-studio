/*
 * GuidedTour.cpp - the guided tours: a tour file read and checked, and its steps shown over the window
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
#include "HelpCenter.h"

#include <algorithm>

#include <QAbstractScrollArea>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>

#include "ConfigManager.h"
#include "ControlRegistry.h"

namespace lmms::gui
{

namespace
{

QString toursFolder() { return QDir(ConfigManager::inst()->dataDir()).filePath(QStringLiteral("tours")); }

//! Where a tour step's frame (@a bubble) goes: beside its target (@a hole) on the right, on the left when
//! the right has no room, below when neither side has; centred with no target. The caller keeps it inside.
QPoint bubbleAt(const QRect& hole, const QSize& bubble, const QSize& area)
{
	constexpr int Gap = 12;
	constexpr int Margin = 8;
	if (hole.isNull()) { return QRect(QPoint(), area).center() - QPoint(160, 60); }
	if (hole.right() + Gap + bubble.width() <= area.width() - Margin) { return {hole.right() + Gap, hole.top()}; }
	if (hole.left() - Gap - bubble.width() >= Margin) { return {hole.left() - Gap - bubble.width(), hole.top()}; }
	return {hole.left(), hole.bottom() + Gap};
}

bool shouldRepositionTour(QEvent::Type type)
{
	switch (type) {
	case QEvent::Move: case QEvent::Resize: case QEvent::Show:
	case QEvent::Hide: case QEvent::LayoutRequest: case QEvent::Scroll:
		return true;
	default:
		return false;
	}
}

//! Whether @a name is a plain tour file name - no directory part, so it names a file in the tours folder only.
bool isTourName(const QString& name)
{
	return !name.isEmpty() && QFileInfo(name).fileName() == name && !name.contains(QLatin1Char('\\'));
}

//! Whether @a step has something to show: an object with a title or some text. One with neither would show blank.
bool isUsableStep(const QJsonValue& step)
{
	const QJsonObject object = step.toObject();
	return step.isObject() && (!object.value(QStringLiteral("title")).toString().isEmpty()
		|| !object.value(QStringLiteral("text")).toString().isEmpty());
}

//! The tour in @a in when it is usable: a JSON object whose 'steps' are a non-empty array of usable steps.
//! An empty object otherwise - the file is not JSON, has no steps, or has a step that would show blank.
QJsonObject usableTour(QFile& in)
{
	const QJsonObject tour = QJsonDocument::fromJson(in.readAll()).object();
	const QJsonArray steps = tour.value(QStringLiteral("steps")).toArray();
	const bool usable = !steps.isEmpty() && std::all_of(steps.begin(), steps.end(), isUsableStep);
	return usable ? tour : QJsonObject();
}

} // namespace

QJsonArray GuidedTour::tours()
{
	QJsonArray out;
	const QDir dir(toursFolder());
	for (const QString& file : dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name))
	{
		QFile in(dir.filePath(file));
		if (!in.open(QIODevice::ReadOnly)) { continue; }
		const QJsonObject tour = usableTour(in);
		if (tour.isEmpty())
		{
			qWarning() << "guided tour" << in.fileName() << "is left out: it is not JSON, has no steps, or has a step with no title or text";
			continue;
		}
		out.append(QJsonObject{{QStringLiteral("name"), QFileInfo(file).completeBaseName()}, {QStringLiteral("title"), tour.value(QStringLiteral("title"))},
			{QStringLiteral("steps"), tour.value(QStringLiteral("steps")).toArray().size()}});
	}
	return out;
}

QJsonObject GuidedTour::tour(const QString& name, QString* error)
{
	QFile in(QDir(toursFolder()).filePath(name + QStringLiteral(".json")));
	if (!isTourName(name) || !in.open(QIODevice::ReadOnly))
	{
		*error = tr("there is no tour '%1'").arg(name);
		return {};
	}
	const QJsonObject tour = usableTour(in);
	if (tour.isEmpty())
	{
		*error = tr("the tour '%1' is not usable: its file is empty, not valid JSON, or has a step with no title or text").arg(name);
	}
	return tour;
}

GuidedTour* GuidedTour::start(const QString& name, QWidget* window, QString* error)
{
	if (window == nullptr)
	{
		*error = tr("there is no window to show a tour in");
		return nullptr;
	}
	const QJsonArray steps = tour(name, error).value(QStringLiteral("steps")).toArray();
	if (steps.isEmpty()) { return nullptr; }
	for (auto* old : window->findChildren<GuidedTour*>())
	{
		old->hide();  // gone from the screen now, deleted once control returns to the event loop
		old->deleteLater();
	}
	auto* started = new GuidedTour(steps, window);
	started->showStep(0);
	return started;
}

GuidedTour::GuidedTour(const QJsonArray& steps, QWidget* window) :
	QWidget(window),
	m_steps(steps),
	m_bubble(new QFrame(this)),
	m_title(new QLabel(m_bubble)),
	m_text(new QLabel(m_bubble))
{
	setObjectName(QStringLiteral("guidedTour"));
	m_bubble->setObjectName(QStringLiteral("guidedTourStep"));
	m_bubble->setAutoFillBackground(true);
	m_bubble->setFrameShape(QFrame::StyledPanel);
	m_bubble->setFixedWidth(320);
	m_text->setWordWrap(true);
	auto* column = new QVBoxLayout(m_bubble);
	column->addWidget(m_title);
	column->addWidget(m_text);
	auto* buttons = new QHBoxLayout;
	m_back = new QPushButton(tr("Back"), m_bubble);
	m_next = new QPushButton(tr("Next"), m_bubble);
	auto* close = new QPushButton(tr("Close"), m_bubble);
	close->setToolTip(tr("End the tour (Escape)"));
	buttons->addWidget(m_back);
	buttons->addStretch(1);
	buttons->addWidget(close);
	buttons->addWidget(m_next);
	column->addLayout(buttons);
	connect(m_back, &QPushButton::clicked, this, [this] { showStep(std::max(0, m_step - 1)); });
	connect(m_next, &QPushButton::clicked, this, [this] {
		if (m_step + 1 >= stepCount()) { deleteLater(); return; }
		showStep(m_step + 1);
	});
	connect(close, &QPushButton::clicked, this, &QObject::deleteLater);
	window->installEventFilter(this);  // the overlay follows the window's size
}

bool GuidedTour::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == parentWidget() && event->type() == QEvent::Resize) { place(); }
	else if (shouldRepositionTour(event->type()))
	{
		for (QWidget* ancestor = targetOf(m_step); ancestor != nullptr; ancestor = ancestor->parentWidget())
		{
			if (ancestor == watched) { place(); break; }
			if (ancestor == parentWidget()) { break; }
		}
	}
	return QWidget::eventFilter(watched, event);
}

QWidget* GuidedTour::targetOf(int index) const
{
	const QString name = m_steps.at(index).toObject().value(QStringLiteral("target")).toString();
	return name.isEmpty() ? nullptr : parentWidget()->findChild<QWidget*>(name);
}

void GuidedTour::showStep(int index)
{
	m_step = std::clamp(index, 0, stepCount() - 1);
	const QJsonObject step = m_steps.at(m_step).toObject();
	const QWidget* target = targetOf(m_step);  // place() finds it again once its panel is shown
	const QString panel = step.value(QStringLiteral("panel")).toString();
	if ((target == nullptr || !target->isVisible()) && !panel.isEmpty())
	{
		ControlRegistry::instance()->invoke(QStringLiteral("window.toggle"), {{QStringLiteral("editor"), panel}});
	}
	m_title->setText(QStringLiteral("<b>%1</b>  <small>(%2/%3)</small>").arg(step.value(QStringLiteral("title")).toString().toHtmlEscaped())
		.arg(m_step + 1).arg(stepCount()));
	m_text->setText(step.value(QStringLiteral("text")).toString());
	// The step for a screen reader, and the keyboard on the tour rather than on the dimmed window.
	m_bubble->setAccessibleName(tr("Tour step %1 of %2: %3").arg(m_step + 1).arg(stepCount()).arg(step.value(QStringLiteral("title")).toString()));
	m_bubble->setAccessibleDescription(m_text->text());
	m_back->setEnabled(m_step > 0);
	place();
	show();
	raise();
	m_next->setFocus();
}

void GuidedTour::place()
{
	setGeometry(parentWidget()->rect());
	QWidget* target = targetOf(m_step);
	for (QWidget* ancestor = target; ancestor != nullptr; ancestor = ancestor->parentWidget())
	{
		ancestor->installEventFilter(this);
		if (auto* scrollArea = qobject_cast<QAbstractScrollArea*>(ancestor))
		{
			connect(scrollArea->horizontalScrollBar(), &QScrollBar::valueChanged, this, &GuidedTour::place, Qt::UniqueConnection);
			connect(scrollArea->verticalScrollBar(), &QScrollBar::valueChanged, this, &GuidedTour::place, Qt::UniqueConnection);
		}
		if (ancestor == parentWidget()) { break; }
	}
	m_hole = target != nullptr && target->isVisible() ? QRect(target->mapTo(parentWidget(), QPoint(0, 0)), target->size()) : QRect();
	m_bubble->adjustSize();
	const QPoint beside = bubbleAt(m_hole, m_bubble->size(), size());
	m_bubble->move(std::clamp(beside.x(), 8, std::max(8, width() - m_bubble->width() - 8)),
		std::clamp(beside.y(), 8, std::max(8, height() - m_bubble->height() - 8)));
	update();
}

void GuidedTour::keyPressEvent(QKeyEvent* event)
{
	if (event->key() == Qt::Key_Escape) { deleteLater(); return; }
	QWidget::keyPressEvent(event);
}

void GuidedTour::paintEvent(QPaintEvent*)
{
	QPainter p(this);
	QPainterPath dim;
	dim.addRect(rect());
	if (!m_hole.isNull())
	{
		QPainterPath hole;
		hole.addRoundedRect(m_hole.adjusted(-4, -4, 4, 4), 6, 6);
		dim = dim.subtracted(hole);
	}
	p.fillPath(dim, QColor(0, 0, 0, 120));
	if (!m_hole.isNull())
	{
		p.setPen(QPen(palette().highlight().color(), 2));
		p.drawRoundedRect(m_hole.adjusted(-4, -4, 4, 4), 6, 6);
	}
}

} // namespace lmms::gui
