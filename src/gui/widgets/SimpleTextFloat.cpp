/*
 * TextFloat.cpp - class textFloat, a floating text-label
 *
 * Copyright (c) LMMS team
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

#include "SimpleTextFloat.h"

#include <QTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QWindow>

#include "GuiApplication.h"
#include "MainWindow.h"

namespace lmms::gui
{


SimpleTextFloat::SimpleTextFloat() :
	// A float with no main window (a widget built without the full GuiApplication, as the
	// R7.3 benchmark builds the piano roll) is a parentless tooltip - it dereferenced the
	// null application instead (the BUGS_FOUND 10.4 class).
	QWidget(getGUI() != nullptr ? getGUI()->mainWindow() : nullptr, Qt::ToolTip)
{
	QHBoxLayout * layout = new QHBoxLayout(this);
	layout->setContentsMargins(3, 3, 3, 3);
	setLayout(layout);

	m_textLabel = new QLabel(this);
	layout->addWidget(m_textLabel);

	m_showTimer = new QTimer(this);
	m_showTimer->setSingleShot(true);
	QObject::connect(m_showTimer, &QTimer::timeout, this, &SimpleTextFloat::show);

	m_hideTimer = new QTimer(this);
	m_hideTimer->setSingleShot(true);
	QObject::connect(m_hideTimer, &QTimer::timeout, this, &SimpleTextFloat::hide);
}

void SimpleTextFloat::setText(const QString & text)
{
	m_textLabel->setText(text);
}

void SimpleTextFloat::showWithDelay(int msecBeforeDisplay, int msecDisplayTime)
{
	if (msecBeforeDisplay > 0)
	{
		m_showTimer->start(msecBeforeDisplay);
	}
	else
	{
		show();
	}

	if (msecDisplayTime > 0)
	{
		m_hideTimer->start(msecBeforeDisplay + msecDisplayTime);
	}
}

void SimpleTextFloat::show()
{
	followWindowOfSource();
	QWidget::show();
}

// This float is one shared widget parented to the main window. A control in another top-level window
// (a popped-out Mixer) would show its value underneath that window, so the float stacks above the
// window of the control that owns it instead.
void SimpleTextFloat::followWindowOfSource()
{
	const auto* sourceWidget = qobject_cast<const QWidget*>(m_source.data());
	if (sourceWidget == nullptr) { return; }

	QWindow* sourceWindow = sourceWidget->window()->windowHandle();
	if (sourceWindow == nullptr) { return; }

	create();  // the native window must exist to take a transient parent
	QWindow* ownWindow = windowHandle();
	if (ownWindow != nullptr && ownWindow != sourceWindow && ownWindow->transientParent() != sourceWindow)
	{
		ownWindow->setTransientParent(sourceWindow);
	}
}

void SimpleTextFloat::hide()
{
	m_source.clear();
	m_showTimer->stop();
	m_hideTimer->stop();
	QWidget::hide();
}

} // namespace lmms::gui
