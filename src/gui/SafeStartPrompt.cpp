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

namespace lmms::gui
{

namespace
{

//! What happened and what this launch did, naming the project the crash left open.
QString noticeText()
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

//! "Load Plug-ins Anyway" is THIS session's answer only: it is the session-scoped half of the
//! load-time predicate (safestart.set_skip), and the marker stays, so the next launch is
//! offered again. "Start in Safe Mode" needs no code - the session is already in it.
void declineSafeStart()
{
	safestart::setSkipEnabled(false);
}

//! The two answers, as real buttons of the box: safe mode the default and the escape answer, so
//! the answer that keeps the safe start is the one a stray Return or Escape gives. Returns the
//! safe answer, which is the one that holds the focus.
QAbstractButton* addAnswers(QMessageBox* box)
{
	QAbstractButton* safely = box->addButton(QMessageBox::tr("Start in Safe Mode"),
		QMessageBox::AcceptRole);
	safely->setObjectName(QStringLiteral("safeStartAccept"));
	QAbstractButton* anyway = box->addButton(QMessageBox::tr("Load Plug-ins Anyway"),
		QMessageBox::DestructiveRole);
	anyway->setObjectName(QStringLiteral("safeStartDecline"));
	box->setDefaultButton(qobject_cast<QPushButton*>(safely));
	box->setEscapeButton(safely);
	QObject::connect(anyway, &QAbstractButton::clicked, box, []() { declineSafeStart(); });
	return safely;
}

} // namespace

QMessageBox* showSafeStartNotice(QWidget* parent)
{
	if (!safestart::safeStartActive())
	{
		// An ordinary session: safe-start has nothing to offer and nothing to show.
		return nullptr;
	}
	auto* box = new QMessageBox(QMessageBox::Warning, QMessageBox::tr("Safe start"), noticeText(),
		QMessageBox::NoButton, parent);
	box->setObjectName(QStringLiteral("SafeStartNotice"));
	box->setTextFormat(Qt::PlainText);
	box->setAttribute(Qt::WA_DeleteOnClose);
	// The MissingDevicesNotice pattern: a startup notice, never a modal - it is on screen while
	// the project loads, and no startup step waits for a click before the event loop runs.
	box->setWindowModality(Qt::NonModal);
	QAbstractButton* safely = addAnswers(box);
	box->show();
	// A startup notice asks the question of whoever is starting: it takes the keyboard while it
	// is up, which is what makes it the interface's active window - the one
	// window.screenshot's "active" names - and what a person answers with Return or Escape.
	safely->setFocus(Qt::OtherFocusReason);
	box->raise();
	box->activateWindow();
	if (!box->isVisible())
	{
		// No window to put it in: nothing was offered, so nothing is claimed. main() then keeps
		// its stderr offer.
		delete box;
		return nullptr;
	}
	safestart::setOfferShown(true);
	return box;
}

} // namespace lmms::gui
