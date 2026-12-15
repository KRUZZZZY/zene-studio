/*
 * AccessibilityReportWindow.h - the report Help > Accessibility Check leaves to read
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

#ifndef LMMS_GUI_ACCESSIBILITY_REPORT_WINDOW_H
#define LMMS_GUI_ACCESSIBILITY_REPORT_WINDOW_H

#include <QDialog>
#include <QString>

#include "lmms_export.h"

class QPlainTextEdit;

namespace lmms::gui
{

/*! gui-1129: the answer Help > Accessibility Check has to leave behind. A menu command's answer is
 *  floated in a notice that closes after eight seconds (src/gui/CommandRun.cpp:111-112), so an audit
 *  read a moment later is gone - the sweep that found this waited and found nothing to inspect. This
 *  window holds the same answer, in full and read-only, until the person closes it; asking again
 *  updates the one window instead of stacking another, as the tuner and the large clock do.
 *  gui-1202: a State query answers the same kind of thing - how the server is doing - and its answer
 *  went the same way when the notice closed, so Customise > State entries show their reply here too,
 *  under their own name, so one entry's report never replaces another's. */
class LMMS_EXPORT AccessibilityReportWindow : public QDialog
{
	Q_OBJECT
public:
	explicit AccessibilityReportWindow(QWidget* parent = nullptr);

	//! Show @a text under @a title, named for the keyboard and for the test.
	void setReport(const QString& title, const QString& text);
	//! The report as shown - what a reader selects and copies.
	QString reportText() const;

private:
	QPlainTextEdit* m_report;
};

//! The one report window of @a parent's window named @a name: raised with the new @a text, or made and shown; null
//! when there is no window to show it in. @a name keeps separate reports apart - the audit's (the default) and a
//! command's ("commandReport") - so asking one entry again updates its own window and never replaces another's.
LMMS_EXPORT AccessibilityReportWindow* showAccessibilityReport(QWidget* parent, const QString& title, const QString& text,
	const QString& name = QStringLiteral("accessibilityReport"));

} // namespace lmms::gui

#endif // LMMS_GUI_ACCESSIBILITY_REPORT_WINDOW_H
