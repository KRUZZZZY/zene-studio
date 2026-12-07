/*
 * TrackRenderMenu.h - a track's Freeze / Unfreeze / Bounce in place items, and DAWproject files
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

#ifndef LMMS_GUI_TRACK_RENDER_MENU_H
#define LMMS_GUI_TRACK_RENDER_MENU_H

#include <QString>

#include <functional>

#include "lmms_export.h"

class QDialog;
class QJsonObject;
class QMenu;

namespace lmms
{
class Track;
}

namespace lmms::gui
{

/*! For an instrument or sample track's operations menu, Freeze track and Bounce in place queue a
 *  cancellable child render shown in the task indicator; Unfreeze applies immediately; an unfrozen track
 *  also gets Freeze several tracks... (openBatchFreezeDialog, freeze.tracks). Other track
 *  types get nothing. */
LMMS_EXPORT void addTrackRenderActions(QMenu* menu, Track* track);

/*! Q050-327: the dialog behind the track menu's "Freeze several tracks...": every unfrozen instrument or
 *  sample track as a checkable row (@a preselected ticked), and Freeze - enabled from two ticks on - sends
 *  freeze.tracks, the command an agent sends. Opened non-modally (QDialog::open) and deleted on close. */
LMMS_EXPORT QDialog* openBatchFreezeDialog(Track* preselected);

/*! KNOWN-LIMITATIONS "DAWproject import / export has no interface": File menu items Import
 *  DAWproject... and Export DAWproject... (dawproject.import / dawproject.export), each through a
 *  file dialog; the result or the refusal is shown. */
LMMS_EXPORT void addDawProjectActions(QMenu* fileMenu);

/*! The text the Import DAWproject action shows after an import that succeeded but could not take
 *  everything in the container as written: one line per entry of the reply's `deviations`. Empty
 *  when the container was clean. */
LMMS_EXPORT QString dawProjectImportNotice(const QJsonObject& result);

/*! The text the Export DAWproject action shows after an export that wrote its file but could not carry
 *  every clip of the session: how many audio clips (and automation clips) the file omits, from the
 *  reply's `loss` object. Empty when nothing was left out. */
LMMS_EXPORT QString dawProjectExportNotice(const QJsonObject& result);

/*! A seam for driving the DAWproject File actions without a human: a test or driver can answer the file
 *  dialog and have the notice shown as a real dialog even in an unattended (offscreen) run, where the
 *  notice is otherwise only logged. A default-constructed value is the shipped behaviour. */
struct DawProjectMenuHooks
{
	//! Answers the Import / Export file dialog with a path (empty = cancelled); unset = the real QFileDialog.
	std::function<QString(const QString& title)> chooseFile;
	//! Show the notice as a QMessageBox even when isUnattendedRun().
	bool forceDialogs = false;
};

LMMS_EXPORT void setDawProjectMenuHooks(const DawProjectMenuHooks& hooks);

} // namespace lmms::gui

#endif // LMMS_GUI_TRACK_RENDER_MENU_H
