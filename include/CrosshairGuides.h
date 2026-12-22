/*
 * CrosshairGuides.h - the cross-hair guide shared by the arranger, the note
 *                     editor and the automation editor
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

#ifndef LMMS_GUI_CROSSHAIR_GUIDES_H
#define LMMS_GUI_CROSSHAIR_GUIDES_H

#include <QWidget>

#include "lmms_export.h"

namespace lmms::gui
{

class CrosshairGuides;

/*! 0.5.0 Q050-476 / WF-109: the cross-hair guides one preference turns on in
 *  every editing canvas - the arranger, the note (piano roll) editor and
 *  the automation editor. An overlay child covers its canvas, never takes a
 *  mouse event, and while shown follows the pointer with a dashed vertical
 *  and horizontal line through it. One shared state (guidesShown())
 *  drives every overlay, so view.crosshair and Window > Cross-Hair Cursor
 *  turn the guides on and off in all three editors at once. */
class LMMS_EXPORT CrosshairGuides : public QWidget
{
public:
	//! Covers @a canvas when shown; named @a objectName so a canvas can be found.
	CrosshairGuides(QWidget* canvas, const QString& objectName);

	void setShown(bool shown);

protected:
	bool eventFilter(QObject* watched, QEvent* event) override;
	void paintEvent(QPaintEvent*) override;

private:
	void follow();
	void coverCanvas();

	QTimer* m_timer;
	QPoint m_at{-1, -1};
};

//! The one preference behind view.crosshair: true while the guides show.
LMMS_EXPORT bool guidesShown();

/*! Installs a guide overlay on @a canvas (named @a objectName), shown while
 *  guidesShown(). A second install on the same canvas is ignored. */
LMMS_EXPORT void installCrosshairGuides(QWidget* canvas, const QString& objectName);

//! Shows or hides the guide in every canvas that has one installed.
LMMS_EXPORT void showCrosshairGuides(bool shown);

} // namespace lmms::gui

#endif // LMMS_GUI_CROSSHAIR_GUIDES_H
