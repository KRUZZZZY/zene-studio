/*
 * SessionGridKeys.cpp - cluster new-p15-201: the clip-launch grid's keyboard hold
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
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 *
 */

/*! Cluster new-p15-201: SessionGridView's keyboard half. Return or Enter on a cell is the two halves of one
 *  press - the press while the key is down and the release when it comes up, which is what Space already is
 *  for a QAbstractButton - so a Gate or Repeat cell plays for the whole hold, where one click() emitted
 *  pressed and released together and let the cell go in its launch's own audio period. The cell that was
 *  pressed is the one let go, wherever the focus is when the key comes up, and a focus-out or a rebuild
 *  (which take the key-up away) let it go too. Auto-repeat does neither twice, and a scene or stop button's
 *  whole action is still its press.
 *
 *  Split out of SessionGridView.cpp for Gate 7's per-file length ratchet, as SessionGridSelect.cpp and
 *  SessionGridDrop.cpp already are: the same code, in the file the ratchet has room for. */

#include <algorithm>

#include <QKeyEvent>
#include <QToolButton>

#include "ControlRegistry.h"
#include "SessionGridView.h"

namespace lmms::gui
{

/*! The keyboard's half of a cell's hold. False for every event this file does not own, so the button hears
 *  the rest as before; a focus-out is one of those - it lets the held cell go and is passed on. */
bool SessionGridView::keyboardButton(QToolButton* button, QEvent* event)
{
	if (event->type() == QEvent::FocusOut)
	{
		releaseHeldCell(true);  // no key-up can reach the cell from here: it lets go now
		return false;           // not ours to consume: the button hears its own focus-out as before
	}
	const bool down = event->type() == QEvent::KeyPress;
	if (!down && event->type() != QEvent::KeyRelease) { return false; }  // not a key event
	const auto* key = static_cast<QKeyEvent*>(event);
	if (key->key() != Qt::Key_Return && key->key() != Qt::Key_Enter) { return false; }
	if (!key->isAutoRepeat())
	{
		if (down) { pressKey(button); }
		else { releaseHeldCell(true); }  // the cell Enter pressed, wherever the focus is now
	}
	return true;
}


void SessionGridView::pressKey(QToolButton* button)
{
	const auto cell = std::find(m_cells.begin(), m_cells.end(), button);
	// A press whose key-up was lost holds nothing any more. Straight through the command, with no redraw:
	// a refresh here could rebuild the grid and invalidate @a cell in the middle of this press.
	releaseHeldCell(false, false);
	if (cell == m_cells.end())
	{
		button->click();  // a scene or stop button: one command per press
		return;
	}
	const int index = static_cast<int>(cell - m_cells.begin());
	m_heldTrack = index / m_scenes;
	m_heldScene = index % m_scenes;
	emit button->pressed();
}


void SessionGridView::releaseHeldCell(bool redraw, bool throughButton)
{
	const int track = m_heldTrack;
	const int scene = m_heldScene;
	m_heldTrack = -1;
	m_heldScene = -1;
	if (track < 0 || scene < 0) { return; }  // no Enter press of ours is waiting for its release
	QToolButton* cell = cellButton(track, scene);
	if (throughButton && cell != nullptr)
	{
		emit cell->released();  // the held cell's own release half: the same connection the mouse runs
		return;                 // (its handler sends the command and redraws)
	}
	ControlRegistry::instance()->invoke(QStringLiteral("session.release_slot"),
		{{QStringLiteral("track"), track}, {QStringLiteral("scene"), scene}});
	if (redraw) { refresh(); }
}

} // namespace lmms::gui
