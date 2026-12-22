/*
 * CrashReportMenu.h - Help > Crash Reports: arm the reporter, see its report, keep or delete it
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

#ifndef LMMS_GUI_CRASH_REPORT_MENU_H
#define LMMS_GUI_CRASH_REPORT_MENU_H

#include <functional>

#include <QString>

#include "lmms_export.h"

class QDialog;
class QJsonObject;
class QMenu;
class QWidget;

namespace lmms::gui
{

/*! KNOWN-LIMITATIONS "The crash reporter is drivable, and there is no way to see or send a report
 *  from the interface": a "Crash Reports" submenu of @a menu. Report Crashes arms and disarms the
 *  reporter (crash.enable / crash.disable - disarming deletes nothing); a disabled line re-reads
 *  crash.list_reports each time the submenu opens; Show Reports... opens the list itself (every
 *  report the reporter holds, or a line saying there is none - createCrashReportList below); Show
 *  Report Folder opens its directory, and a notice says so when the system has no program that
 *  opens it; Stop Offering the Report acknowledges a pending one
 *  (crash.acknowledge_report, the file stays) and Delete the Report... discards it
 *  (crash.discard_report) after a confirmation, because the report's content cannot be recovered.
 *  There is no Send: this build has no upload. */
LMMS_EXPORT QMenu* addCrashReportMenu(QMenu* menu);

/*! The report list Show Reports... opens: one row per report crash.list_reports names, with its
 *  size and last-written time, or the empty-state line when there is none - an empty list is an
 *  answer, not an error. Read-only: nothing is uploaded, acknowledged or deleted here. @a parent
 *  is the window the dialog belongs to (the menu's own window, so the list outlives the menu);
 *  the caller owns the returned dialog. */
LMMS_EXPORT QDialog* createCrashReportList(QWidget* parent);

//! The status line for a crash.list_reports reply.
LMMS_EXPORT QString crashReportStatusText(const QJsonObject& state);

//! Tests replace the confirmation (default: a question box) and the folder opener (default:
//! QDesktopServices::openUrl). Passing an empty function restores the default. The opener answers
//! whether the folder opened, the way openUrl does: a false answer is SHOWN to the user, because a
//! system with no program that opens a folder would otherwise do nothing and say nothing.
LMMS_EXPORT void setCrashReportDeleteConfirm(std::function<bool(const QString& reportPath)> confirm);
LMMS_EXPORT void setCrashReportFolderOpener(std::function<bool(const QString& directory)> opener);

} // namespace lmms::gui

#endif // LMMS_GUI_CRASH_REPORT_MENU_H
