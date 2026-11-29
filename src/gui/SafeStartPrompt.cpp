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
#include <QScopedPointer>

#include <cstdio>
#include <string>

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

//! The modal offer a person answers: no answer other than the two offered, safe mode the default.
bool askWithBox()
{
	QScopedPointer<QMessageBox> box(buildSafeStartPrompt());
	box->exec();
	return box->clickedButton() == box->findChild<QAbstractButton*>(QStringLiteral("safeStartAccept"));
}

#ifdef LMMS_TESTING
//! TEST SEAM, compiled only under LMMS_TESTING and inert unless its variables are set, so an
//! out-of-process regression can drive the REAL startup path (main() -> announceSafeStart() ->
//! offerSafeStart()): ZENE_SAFE_START_ANSWER=accept|decline answers the prompt, and
//! ZENE_SAFE_START_CAPTURE=<png> saves the box as the product draws it. The answer is taken from
//! the real buttons - the chosen one is clicked, so the result is the widget's own answer.
bool answerFromTestEnvironment(const QString& answer)
{
	QScopedPointer<QMessageBox> box(buildSafeStartPrompt());
	box->show();
	const QString capture = qEnvironmentVariable("ZENE_SAFE_START_CAPTURE");
	const bool captured = capture.isEmpty() || box->grab().save(capture);
	QAbstractButton* safely = box->findChild<QAbstractButton*>(QStringLiteral("safeStartAccept"));
	QAbstractButton* anyway = box->findChild<QAbstractButton*>(QStringLiteral("safeStartDecline"));
	if (safely == nullptr || anyway == nullptr)
	{
		fprintf(stderr, "Safe-start prompt: shown but has no answer buttons\n");
		fflush(stderr);
		return false;
	}
	(answer == QLatin1String("decline") ? anyway : safely)->click();
	const bool startSafely = box->clickedButton() == safely;
	box->hide();
	const std::string where = capture.isEmpty() ? std::string()
		: (captured ? std::string(" (captured to ") + capture.toStdString() + ")"
			: std::string(" (capture failed)"));
	fprintf(stderr, "Safe-start prompt: shown%s and answered %s\n", where.c_str(),
		startSafely ? "accept" : "decline");
	fflush(stderr);
	return startSafely;
}
#endif // LMMS_TESTING

} // namespace

QMessageBox* buildSafeStartPrompt()
{
	auto* box = new QMessageBox;
	box->setObjectName(QStringLiteral("SafeStartPrompt"));
	box->setWindowTitle(QMessageBox::tr("Safe start"));
	box->setIcon(QMessageBox::Warning);
	box->setTextFormat(Qt::PlainText);
	box->setText(promptText());
	QAbstractButton* safely = box->addButton(QMessageBox::tr("Start in Safe Mode"),
		QMessageBox::AcceptRole);
	safely->setObjectName(QStringLiteral("safeStartAccept"));
	QAbstractButton* anyway = box->addButton(QMessageBox::tr("Load Plug-ins Anyway"),
		QMessageBox::DestructiveRole);
	anyway->setObjectName(QStringLiteral("safeStartDecline"));
	box->setDefaultButton(qobject_cast<QPushButton*>(safely));
	return box;
}

bool offerSafeStart(const std::function<bool(const QString&)>& ask)
{
	if (!safestart::safeStartActive())
	{
		// An ordinary session: safe-start has nothing to offer and nothing to ask.
		return false;
	}
#ifdef LMMS_TESTING
	const QString testAnswer = qEnvironmentVariable("ZENE_SAFE_START_ANSWER").trimmed().toLower();
	const bool drivenByTest = testAnswer == QLatin1String("accept") || testAnswer == QLatin1String("decline");
#else
	const bool drivenByTest = false;
#endif // LMMS_TESTING
	if (!ask && !drivenByTest && isUnattendedRun())
	{
		// Nobody can click it: main() prints the same offer on stderr and
		// safestart.get_state holds it for an agent (task #625). A test that sets the
		// answer variable above stands in for that person, which is why it is exempt.
		return false;
	}
	bool startSafely = true;
#ifdef LMMS_TESTING
	if (drivenByTest && !ask) { startSafely = answerFromTestEnvironment(testAnswer); }
	else
#endif // LMMS_TESTING
	{
		startSafely = ask ? ask(promptText()) : askWithBox();
	}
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
