/*
 * AccessibilityReportWindow.cpp - the report Help > Accessibility Check leaves to read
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

#include "AccessibilityReportWindow.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace lmms::gui
{

AccessibilityReportWindow::AccessibilityReportWindow(QWidget* parent) :
	QDialog(parent),
	m_report(new QPlainTextEdit(this))
{
	// What the Help entry's regression looks for: the window that keeps the answer, not the notice.
	setObjectName(QStringLiteral("accessibilityReport"));
	setWindowTitle(tr("Accessibility Check"));
	setAttribute(Qt::WA_DeleteOnClose);
	m_report->setObjectName(QStringLiteral("accessibilityReportText"));
	m_report->setReadOnly(true);
	m_report->setLineWrapMode(QPlainTextEdit::NoWrap);
	m_report->setMinimumSize(520, 320);
	auto* copy = new QPushButton(tr("Copy"), this);
	copy->setToolTip(tr("Copy the whole report to the clipboard"));
	auto* close = new QPushButton(tr("Close"), this);
	connect(copy, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(m_report->toPlainText()); });
	connect(close, &QPushButton::clicked, this, &QDialog::close);
	auto* buttons = new QHBoxLayout;
	buttons->addStretch();
	buttons->addWidget(copy);
	buttons->addWidget(close);
	auto* layout = new QVBoxLayout(this);
	layout->addWidget(m_report);
	layout->addLayout(buttons);
	resize(560, 420);
}

void AccessibilityReportWindow::setReport(const QString& title, const QString& text)
{
	setWindowTitle(title);
	setAccessibleName(title);
	m_report->setAccessibleName(tr("%1 report").arg(title));
	m_report->setPlainText(text);
}

QString AccessibilityReportWindow::reportText() const
{
	return m_report->toPlainText();
}

AccessibilityReportWindow* showAccessibilityReport(QWidget* parent, const QString& title, const QString& text,
	const QString& name)
{
	QWidget* host = parent != nullptr ? parent->window() : nullptr;
	if (host == nullptr) { return nullptr; }
	AccessibilityReportWindow* open = nullptr;
	for (AccessibilityReportWindow* shown : host->findChildren<AccessibilityReportWindow*>(name))
	{
		// A closed one waits for its deferred delete; the next run makes a new one instead of reviving it.
		if (shown->isVisible()) { open = shown; }
	}
	if (open == nullptr)
	{
		open = new AccessibilityReportWindow(host);
		open->setObjectName(name);  // gui-1202: its own window, not the report another entry shows
		open->setModal(false);
	}
	open->setReport(title, text);
	open->show();
	open->raise();
	return open;
}

} // namespace lmms::gui
