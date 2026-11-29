/*
 * SafeStartPrompt.cpp - the safe-start offer a person gets at startup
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

#include "SafeStartPrompt.h"

#include <QAbstractButton>
#include <QMessageBox>
#include <QPushButton>

#include "SafeStart.h"
#include "UnattendedRun.h"

namespace lmms::gui
{

namespace
{

//! What happened and what this launch did, naming the project the crash left open.
QString promptText()
{
	const QString project = QString::fromStdString(safestart::lastSession().projectPath);
	QString text = QMessageBox::tr("The previous session ended unexpectedly, so this launch "
		"started with third-party plug-ins disabled: Zene Studio's own dummy plug-in stands in "
		"for each one, exactly as it does for a plug-in that is missing.\n\n"
		"Start in safe mode, or load your third-party plug-ins anyway?");
	if (!project.isEmpty())
	{
		text += QMessageBox::tr("\n\nThe project that was open was %1").arg(project);
	}
	return text;
}

//! The box itself: no answer other than the two offered, and safe mode is the default.
bool askWithBox(const QString& text)
{
	QMessageBox box;
	box.setWindowTitle(QMessageBox::tr("Safe start"));
	box.setIcon(QMessageBox::Warning);
	box.setTextFormat(Qt::PlainText);
	box.setText(text);
	QAbstractButton* safely = box.addButton(QMessageBox::tr("Start in Safe Mode"),
		QMessageBox::AcceptRole);
	box.addButton(QMessageBox::tr("Load Plug-ins Anyway"), QMessageBox::DestructiveRole);
	box.setDefaultButton(qobject_cast<QPushButton*>(safely));
	box.exec();
	return box.clickedButton() == safely;
}

} // namespace

bool offerSafeStart(const std::function<bool(const QString&)>& ask)
{
	if (!safestart::safeStartActive())
	{
		// An ordinary session: safe-start has nothing to offer and nothing to ask.
		return false;
	}
	if (!ask && isUnattendedRun())
	{
		// Nobody can click it: main() prints the same offer on stderr and
		// safestart.get_state holds it for an agent (task #625).
		return false;
	}
	const bool startSafely = ask ? ask(promptText()) : askWithBox(promptText());
	if (!startSafely)
	{
		// "Load them anyway" is THIS session's answer only: it is the
		// session-scoped half of the load-time predicate (safestart.set_skip),
		// and the marker stays, so the next launch is offered again.
		safestart::setSkipEnabled(false);
	}
	return true;
}

} // namespace lmms::gui
