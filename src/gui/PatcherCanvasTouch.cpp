/*
 * PatcherCanvasTouch.cpp - the device-chain patcher canvas under one finger (Q050-443)
 *
 * This file is part of Zene Studio, derived from LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

/*! Q050-443: one finger acts as the left mouse button on the chain canvas, with the long-press
 *  gate on node movement - a touch drag from a port connects, a hold-then-drag reorders, and
 *  a TouchCancel aborts with nothing written. Lives beside PatcherCanvas.cpp (the
 *  PianoViewTouch.cpp pattern) because the canvas file is at the 500-line ratchet; the touch
 *  path has its own Qt 5.15 / Qt 6 point spellings. GUI thread only: QWidget touch handling,
 *  and every edit goes through the same registered commands the mouse path dispatches. */

#include "PatcherCanvas.h"

#include <QApplication>
#include <QEvent>
#include <QLineF>
#include <QPushButton>
#include <QTimer>
#include <QTouchEvent>

#include <algorithm>

#include "Appearance.h"
#include "DesignTokens.h"

namespace lmms::gui
{

namespace
{

// The canvas's own geometry constants, mirrored from PatcherCanvas.cpp (the two files share
// no header of their own - PianoViewTouch.cpp's constants sit beside its class member alike).
constexpr double PortGrab = 10.0;
constexpr int CableSamples = 28;
constexpr double CableTouchGrab = 22.0;
constexpr int LongPressMs = 500;
//! A touch point's position in this widget, in both Qt's spellings (5.15 and 6).
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
QPointF touchPointPos(const QWidget* widget, const QEventPoint& point)
{
	return widget->mapFromGlobal(point.globalPosition());
}
const QList<QEventPoint>& touchPointsOf(const QTouchEvent* event) { return event->points(); }
#else
QPointF touchPointPos(const QWidget* widget, const QTouchEvent::TouchPoint& point)
{
	// Qt 5.15's QWidget::mapFromGlobal takes a QPoint (unlike Qt 6's QPointF overload), and
	// screenPos() is a QPointF: round it to the nearest pixel through toPoint() (Q050-443 r2).
	return widget->mapFromGlobal(point.screenPos().toPoint());
}
const QList<QTouchEvent::TouchPoint>& touchPointsOf(const QTouchEvent* event) { return event->touchPoints(); }
#endif

} // namespace

QRectF PatcherCanvas::portTouchTarget(bool output, int node, int port) const
{
	const double side = portTargetSide();
	const QPointF centre = output ? outputPort(node, port) : inputPort(node, port);
	const double half = side / 2;
	return QRectF(centre.x() - half, centre.y() - half, side, side);
}

double PatcherCanvas::portTargetSide() const
{
	// The touch workspace holds every finger target to its 44 px side (Q050-235); the standard
	// workspace keeps the small mouse-sized square. Re-read per press, so it follows the workspace.
	return tokens::touchWorkspace()
		? static_cast<double>(std::max(appearance::touchTargetSide, tokens::tapTargetSize()))
		: 2 * PortGrab;
}

int PatcherCanvas::outputPortInTouchTarget(const QPointF& point, int* port) const
{
	for (int i = 0; i < m_graph.nodes.size(); ++i)
	{
		for (int p = 0; p < m_graph.nodes.at(i).outputs; ++p)
		{
			if (portTouchTarget(true, i, p).contains(point)) { *port = p; return i; }
		}
	}
	return -1;
}

int PatcherCanvas::inputPortInTouchTarget(const QPointF& point, int* port) const
{
	for (int i = 1; i < m_graph.nodes.size(); ++i)  // the chain's input node takes no cable
	{
		for (int p = 0; p < m_graph.nodes.at(i).inputs; ++p)
		{
			if (portTouchTarget(false, i, p).contains(point)) { *port = p; return i; }
		}
	}
	return -1;
}

int PatcherCanvas::edgeAt(const QPointF& point, double grab) const
{
	for (int e = 0; e < m_graph.edges.size(); ++e)
	{
		QPointF previous = cablePoint(m_graph.edges.at(e), 0.0);
		for (int s = 1; s <= CableSamples; ++s)
		{
			const QPointF next = cablePoint(m_graph.edges.at(e), static_cast<double>(s) / CableSamples);
			const QLineF segment(previous, next);
			const QPointF toPoint = point - previous;
			const double along = segment.length() > 0 ? QPointF::dotProduct(toPoint, next - previous) / (segment.length() * segment.length()) : 0.0;
			const QPointF nearest = previous + std::clamp(along, 0.0, 1.0) * (next - previous);
			if (QLineF(point, nearest).length() <= grab) { return e; }
			previous = next;
		}
	}
	return -1;
}

void PatcherCanvas::updateButtons()
{
	// The window's buttons are the canvas's own targets: the touch workspace holds them to
	// its side too (44 px at 100% zoom), the standard workspace leaves them at Qt's sizing.
	// A stylesheet min-height wins over setMinimumHeight (the zene theme gives every
	// QPushButton min-height 18px + padding = 30px), so the size goes in as a per-widget
	// stylesheet - the TrackOperationsWidget pattern - cleared again in the standard workspace.
	const int side = tokens::touchWorkspace() ? tokens::tapTargetSize() : 0;
	QWidget* owner = parentWidget() != nullptr ? parentWidget() : this;
	for (QPushButton* button : owner->findChildren<QPushButton*>())
	{
		button->setStyleSheet(side > 0 ? QStringLiteral("min-height: %1px").arg(side) : QString());
	}
	updateGeometry();
	update();
}

QPointF PatcherCanvas::touchPosition(const QTouchEvent* event) const
{
	for (const auto& point : touchPointsOf(event))
	{
		if (point.id() == m_touchId) { return touchPointPos(this, point); }
	}
	return touchPointsOf(event).isEmpty() ? m_cursor : touchPointPos(this, touchPointsOf(event).first());
}

void PatcherCanvas::resetTouch()
{
	m_longPressTimer->stop();
	m_touchActive = false;
	m_touchSuppressed = false;
	m_touchId = -1;
	m_nodeArmed = false;
	m_drag = Drag::None;
}

void PatcherCanvas::touchCancel()
{
	if (!m_touchActive && !m_touchSuppressed) { return; }
	resetTouch();
	update();
}

void PatcherCanvas::touchLongPressed()
{
	if (!m_touchActive || m_touchSuppressed || m_drag != Drag::None) { return; }
	const int node = nodeAt(m_pressed);
	if (node <= 0) { return; }
	m_selectedNode = node;
	m_selectedEdge = -1;
	m_nodeArmed = true;
	m_drag = Drag::Node;
	update();
}

bool PatcherCanvas::touchBegin(QTouchEvent* event)
{
	resetTouch();
	if (touchPointsOf(event).size() != 1)
	{
		// Two fingers from the start: a gesture, not a chain edit - left to Qt's recognisers.
		m_touchSuppressed = true;
		return false;
	}
	const auto& point = touchPointsOf(event).first();
	m_touchId = point.id();
	m_pressed = m_cursor = touchPointPos(this, point);
	m_touchActive = true;
	setFocus();
	m_drag = Drag::None;
	m_nodeArmed = false;

	int port = 0;
	if (const int source = outputPortInTouchTarget(m_pressed, &port); source >= 0)
	{
		beginCable(m_graph.nodes.at(source).ref, port);
	}
	else if (const int cable = edgeAt(m_pressed, CableTouchGrab); cable >= 0)
	{
		m_selectedEdge = cable;
		m_selectedNode = -1;
	}
	else
	{
		m_selectedNode = nodeAt(m_pressed);
		m_selectedEdge = -1;
		// A node is movable only after a hold: arm the long press, and until it fires a
		// slide is a selection, never a reorder.
		if (m_selectedNode > 0) { m_longPressTimer->start(LongPressMs); }
	}
	update();
	event->accept();
	return true;
}

bool PatcherCanvas::touchMove(QTouchEvent* event)
{
	if (m_touchSuppressed) { return false; }
	if (!m_touchActive) { return false; }
	if (touchPointsOf(event).size() != 1)
	{
		// A second finger turns the sequence into a gesture: drop the drag it started.
		touchCancel();
		m_touchSuppressed = true;
		return false;
	}
	m_cursor = touchPosition(event);
	if (m_nodeArmed && m_drag == Drag::Node)
	{
		// The long press fired: the finger may travel - keep the arming, or a wiggle would
		// disarm a move the person has already committed to.
	}
	else if (m_selectedNode > 0 && QLineF(m_pressed, m_cursor).length() > QApplication::startDragDistance())
	{
		m_longPressTimer->stop();
	}
	if (m_drag != Drag::None) { update(); }
	event->accept();
	return true;
}

bool PatcherCanvas::touchEnd(QTouchEvent* event)
{
	if (m_touchSuppressed) { resetTouch(); return false; }
	if (!m_touchActive) { return false; }
	m_cursor = touchPosition(event);
	const Drag drag = m_drag;
	const bool wasNode = drag == Drag::Node;
	const bool armed = m_nodeArmed;
	resetTouch();
	if (drag == Drag::Cable) { finishCable(m_cursor, true); }
	else if (wasNode && armed) { finishNodeDrag(m_cursor); }
	update();
	event->accept();
	return true;
}

bool PatcherCanvas::event(QEvent* ev)
{
	switch (ev->type())
	{
	case QEvent::TouchBegin: return touchBegin(static_cast<QTouchEvent*>(ev)) || QWidget::event(ev);
	case QEvent::TouchUpdate: return touchMove(static_cast<QTouchEvent*>(ev)) || QWidget::event(ev);
	case QEvent::TouchEnd: return touchEnd(static_cast<QTouchEvent*>(ev)) || QWidget::event(ev);
	case QEvent::TouchCancel:
		touchCancel();
		ev->accept();
		return true;
	default: break;
	}
	return QWidget::event(ev);
}

} // namespace lmms::gui
