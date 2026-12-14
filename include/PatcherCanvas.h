/*
 * PatcherCanvas.h - the device-chain patcher canvas: a chain as nodes and cables (Q050-087)
 *
 * This file is part of Zene Studio, derived from LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#ifndef LMMS_GUI_PATCHER_CANVAS_H
#define LMMS_GUI_PATCHER_CANVAS_H

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QTimer>
#include <QWidget>

#include "PatcherGraph.h"
#include "lmms_export.h"

class QLabel;
class QPainter;
class QTouchEvent;

namespace lmms::gui
{

/*! The chain of one track or mixer channel drawn as its patcher graph: the input, one node per device in chain order,
 *  the cables in force, and the node the chain leaves through. It draws what patcher.get_state reports and edits
 *  through the registered commands only - patcher.set_wiring for cables, plugin.load / plugin.move / plugin.unload
 *  for devices - each one undo step, refreshing from patcher.get_state after every edit, so what is on screen is
 *  always what an agent reads.
 *
 *  Mouse: drag from a node's output port to another node's input port to connect; Shift-click a cable and drag to
 *  give its source a second destination (the first cable stays); click a cable and press Delete to disconnect it;
 *  drag a node sideways to reorder the chain; right-click a node or a cable for its menu. The wiring can only be
 *  edited where the engine routes the chain through its graph (patcher.get_state's `editable`); on any other chain
 *  the canvas shows the cables read-only and says why, while adding, reordering and removing devices work as ever.
 *
 *  Touch (Q050-443): one finger acts as the left mouse button - a touch drag from a port's touch target to another
 *  node's input target connects, as a mouse drag does - except that a node is moved only by holding the finger on
 *  it first (a long press) and then dragging, so a tap or a quick slide that selects a node never reorders the
 *  chain by accident. In the touch workspace a port's hit target is at least 44 x 44 logical pixels (the workspace's
 *  touchTargetSide), so a finger does not have to find the drawn dot; in the standard workspace it is the small
 *  mouse-sized target the mouse path has always had. A TouchCancel aborts the gesture in flight - no cable drawn
 *  in, no node moved, nothing written - and two fingers are not a chain gesture, so they are left untouched. */
class LMMS_EXPORT PatcherCanvas : public QWidget
{
	Q_OBJECT
public:
	explicit PatcherCanvas(const QString& target, QWidget* parent = nullptr);
	~PatcherCanvas() override;

	const QString& target() const { return m_target; }
	const PatcherGraph& graph() const { return m_graph; }
	//! Read patcher.get_state again and redraw.
	void refresh();

	//! Where a node and its ports are drawn (widget coordinates), for the mouse and for the tests.
	QRectF nodeRect(int node) const;
	QPointF outputPort(int node, int port = 0) const;
	QPointF inputPort(int node, int port = 0) const;
	//! The square a finger aims at: a port's centre with the side the workspace in force demands - at least
	//! 44 px in the touch workspace, the small mouse-sized square otherwise. The mouse hit test is the
	//! circular radius of the mouse path and does not widen with the workspace.
	QRectF portTouchTarget(bool output, int node, int port) const;
	//! The point of cable \a edge nearest to its middle, where a click lands on it.
	QPointF cableMiddle(int edge) const;
	int selectedEdge() const { return m_selectedEdge; }
	int selectedNode() const { return m_selectedNode; }

public slots:
	//! The device picker, then plugin.load at the end of the chain.
	void addDevice();
	//! plugin.move of the selected device by \a delta slots.
	void moveSelected(int delta);
	//! plugin.unload of the selected device.
	void removeSelected();
	//! patcher.set_wiring without the selected cable.
	void disconnectSelected();
	//! patcher.set_wiring with no edges: the derived, linear wiring.
	void resetWiring();
	//! The selected device becomes the node the chain leaves through.
	void useSelectedAsOutput();

signals:
	void changed();

protected:
	QSize sizeHint() const override;
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void keyPressEvent(QKeyEvent* event) override;
	void contextMenuEvent(QContextMenuEvent* event) override;
	bool event(QEvent* event) override;

private:
	enum class Drag { None, Cable, Node };

	int nodeAt(const QPointF& point) const;
	int outputPortAt(const QPointF& point, int* port) const;
	int inputPortAt(const QPointF& point, int* port) const;
	//! The touch workspace's square port targets (portTouchTarget), for a finger only; the mouse keeps
	//! the small circular radius above in every workspace (Q050-443 round 2).
	int outputPortInTouchTarget(const QPointF& point, int* port) const;
	int inputPortInTouchTarget(const QPointF& point, int* port) const;
	int edgeAt(const QPointF& point) const;
	int edgeAt(const QPointF& point, double grab) const;
	QPointF cablePoint(const PatcherEdge& edge, double t) const;
	void beginCable(const QString& sourceRef, int sourcePort);
	//! Land a dragged cable at \a point: the finger releases onto the square touch target, the mouse
	//! onto its small circular radius - the same hit test that started the drag (Q050-443 round 2).
	void finishCable(const QPointF& point, bool touch);
	void finishNodeDrag(const QPointF& point);
	void applyWiring(const PatcherGraph& wiring);
	bool dispatch(const QString& command, const QJsonObject& args);
	QString effectId(int node) const;
	void paintCables(QPainter& painter) const;
	void paintNodes(QPainter& painter) const;
	void paintDraggedCable(QPainter& painter) const;
	bool touchBegin(QTouchEvent* event);
	bool touchMove(QTouchEvent* event);
	bool touchEnd(QTouchEvent* event);
	void touchCancel();
	void touchLongPressed();
	void resetTouch();
	void updateButtons();
	QPointF touchPosition(const QTouchEvent* event) const;
	//! The side of a port's square finger target now: the workspace's touch minimum in the touch workspace,
	//! the small mouse-sized square otherwise (re-read each press, so it follows the workspace in force).
	double portTargetSide() const;

	QString m_target;
	PatcherGraph m_graph;
	QStringList m_deviceNames;
	Drag m_drag = Drag::None;
	QString m_cableSource;
	int m_cableSourcePort = 0;
	QPointF m_cursor;
	QPointF m_pressed;
	int m_selectedNode = -1;
	int m_selectedEdge = -1;
	bool m_touchActive = false;		//!< one finger is down and its gesture is ours
	bool m_touchSuppressed = false;	//!< a second finger took the sequence: a gesture, not a chain edit
	int m_touchId = -1;			//!< the accepted finger, so a later finger never steers its drag
	bool m_nodeArmed = false;		//!< a long press armed the node under the finger for moving
	QTimer* m_longPressTimer = nullptr;	//!< fires the long press that arms the node (Q050-443)
};

//! The window around a canvas: its target's name, an Add device button, Move Left / Move Right / Remove for the
//! selected device, Reset Wiring, and the reason when the wiring cannot be edited.
class LMMS_EXPORT PatcherCanvasWindow : public QWidget
{
	Q_OBJECT
public:
	explicit PatcherCanvasWindow(const QString& target, QWidget* parent = nullptr);
	PatcherCanvas* canvas() const { return m_canvas; }

private:
	PatcherCanvas* m_canvas;
	QLabel* m_note;
};

//! Opens (or raises) the canvas window of \a target ("trk-<n>" or "ch-<n>"); one window per target.
LMMS_EXPORT PatcherCanvasWindow* showPatcherCanvas(const QString& target, QWidget* parent = nullptr);

} // namespace lmms::gui

#endif // LMMS_GUI_PATCHER_CANVAS_H
