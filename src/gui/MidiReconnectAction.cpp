/*
 * MidiReconnectAction.cpp - Edit > MIDI Controller Reconnect: a status dialog that also arms it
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

#include "MidiReconnectAction.h"

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QPointer>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "ControlRegistry.h"

namespace lmms::gui
{

namespace
{

//! The one status dialog the Edit item keeps open. It is re-created on every request, so the counts are
//! read again rather than left over from the last look; QPointer clears itself if it is destroyed.
QPointer<QDialog> s_statusDialog;

//! Every count a midi.reconnect_status reply carries, zeros included - "0 bound, 0 live, 0 lost" for an
//! empty reply, which is what a session with nothing bound reports.
QString countsText(const QJsonObject& status)
{
	return QMenu::tr("%1 bound, %2 live, %3 lost").arg(status.value(QStringLiteral("assignment_count")).toInt())
		.arg(status.value(QStringLiteral("live_count")).toInt())
		.arg(status.value(QStringLiteral("lost_count")).toInt());
}

void showMenuStatus(QAction* action)
{
	const ControlResult status = ControlRegistry::instance()->invoke(QStringLiteral("midi.reconnect_status"), QJsonObject{});
	action->setEnabled(status.ok);
	// A reply that failed is not a session with nothing bound: it gets the name without counts.
	action->setText(status.ok ? midiReconnectText(status.result) : QMenu::tr("MIDI Controller Reconnect"));
}

//! Re-read midi.reconnect_status into the dialog's counts line and arm switch.
void refreshStatusDialog(QLabel* counts, QCheckBox* arm)
{
	const ControlResult status = ControlRegistry::instance()->invoke(QStringLiteral("midi.reconnect_status"), QJsonObject{});
	const QSignalBlocker block(arm);
	counts->setText(status.ok ? countsText(status.result) : QMenu::tr("Status unavailable"));
	arm->setEnabled(status.ok);
	arm->setChecked(status.ok && status.result.value(QStringLiteral("enabled")).toBool());
}

QDialog* createStatusDialog(QWidget* parent)
{
	QDialog* dialog = new QDialog(parent);
	dialog->setObjectName(QStringLiteral("midiReconnectStatus"));
	dialog->setWindowTitle(QMenu::tr("MIDI Controller Reconnect"));

	QLabel* counts = new QLabel(dialog);
	counts->setObjectName(QStringLiteral("midiReconnectCounts"));
	QCheckBox* arm = new QCheckBox(QMenu::tr("Re-attach unplugged controllers automatically"), dialog);
	arm->setObjectName(QStringLiteral("midiReconnectArm"));
	arm->setToolTip(QMenu::tr("Re-attach a MIDI controller that was unplugged and plugged back in to the "
		"tracks it was bound to"));
	QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);

	QVBoxLayout* layout = new QVBoxLayout(dialog);
	layout->addWidget(counts);
	layout->addWidget(arm);
	layout->addWidget(buttons);

	QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
	QObject::connect(arm, &QCheckBox::toggled, dialog, [counts, arm](bool on) {
		ControlRegistry::instance()->invoke(QStringLiteral("midi.reconnect_arm"), {{QStringLiteral("enabled"), on}});
		refreshStatusDialog(counts, arm);
	});
	refreshStatusDialog(counts, arm);
	return dialog;
}

} // namespace

QString midiReconnectText(const QJsonObject& status)
{
	return QMenu::tr("MIDI Controller Reconnect (%1)").arg(countsText(status));
}

QAction* addMidiReconnectAction(QMenu* menu)
{
	QAction* action = menu->addAction(QMenu::tr("MIDI Controller Reconnect"));
	action->setData(QStringLiteral("midi.reconnect_status"));
	action->setToolTip(QMenu::tr("Read how many MIDI controllers are bound, live and lost, and arm or disarm "
		"re-attaching one that was unplugged and plugged back in"));
	QObject::connect(action, &QAction::triggered, action, [action] {
		delete s_statusDialog;
		QWidget* window = action->parentWidget() != nullptr ? action->parentWidget()->window() : nullptr;
		s_statusDialog = createStatusDialog(window);
		s_statusDialog->open();
	});
	QObject::connect(menu, &QMenu::aboutToShow, action, [action] { showMenuStatus(action); });
	showMenuStatus(action);
	return action;
}

} // namespace lmms::gui
