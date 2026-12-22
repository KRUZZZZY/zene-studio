/*
 * HelpCenter.cpp - the manual, the command reference and the guided tours inside the application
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
#include "HelpCenter.h"

#include <algorithm>

#include "DeprecationHelper.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QScrollBar>
#include <QTabWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFragment>
#include <QUrl>
#include <QVBoxLayout>

#include "AccessibleWidgets.h"
#include "CommandForm.h"
#include "ConfigManager.h"
#include "GuiApplication.h"
#include "HelpTasks.h"
#include "MainWindow.h"

namespace lmms::gui
{

namespace
{

QString dataPath(const QString& sub) { return QDir(ConfigManager::inst()->dataDir()).filePath(sub); }

QPointer<HelpCenter> s_center;

} // namespace

HelpCenter::HelpCenter(QWidget* parent) :
	QDialog(parent),
	m_tabs(new QTabWidget(this)),
	m_manual(new QTextBrowser(this)),
	m_reference(new QTextBrowser(this)),
	m_filter(new QLineEdit(this))
{
	setWindowTitle(tr("Zene Studio Help"));
	resize(760, 620);
	auto* layout = new QVBoxLayout(this);
	m_context = new QLabel(this);
	m_context->setObjectName(QStringLiteral("helpContext"));
	m_context->setWordWrap(true);
	m_context->setTextFormat(Qt::RichText);
	m_context->setTextInteractionFlags(Qt::TextBrowserInteraction);  // its manual link is reached with Tab
	m_context->setFrameShape(QFrame::StyledPanel);
	m_context->setAccessibleName(tr("Help for the focused control"));
	m_context->hide();
	connect(m_context, &QLabel::linkActivated, this, [this](const QString& link) { follow(QUrl(link)); });
	layout->addWidget(m_context);
	layout->addWidget(m_tabs);
	m_manual->setOpenLinks(false);  // every manual link is followed here: a tour, a section of it, or outside
	connect(m_manual, &QTextBrowser::anchorClicked, this, &HelpCenter::followManualLink);
	const QString manual = dataPath(QStringLiteral("manual/index.html"));
	if (QFileInfo::exists(manual)) { m_manual->setSource(QUrl::fromLocalFile(manual)); }
	else
	{
		// A broken install says so instead of showing an empty page.
		m_manual->setHtml(tr("<p>The manual was not found (%1). Reinstalling Zene Studio puts it back; the Command "
			"Reference tab still lists every command.</p>").arg(manual.toHtmlEscaped()));
	}
	m_manual->setAccessibleName(tr("Manual"));
	m_tabs->addTab(makeManualTab(), tr("Manual"));
	auto* reference = new QWidget(this);
	auto* column = new QVBoxLayout(reference);
	m_filter->setPlaceholderText(tr("Find a command: its name, a task (mixing, recording...), a shortcut or a word of its description"));
	m_filter->setAccessibleName(tr("Find a command"));
	m_reference->setAccessibleName(tr("Command reference, by task"));
	m_reference->setOpenLinks(false);  // a task's "read the manual" opens the Manual tab there (follow)
	connect(m_reference, &QTextBrowser::anchorClicked, this, &HelpCenter::follow);
	column->addWidget(m_filter);
	column->addWidget(m_reference);
	m_tabs->addTab(reference, tr("Command Reference"));
	connect(m_filter, &QLineEdit::textChanged, this, &HelpCenter::filterReference);
}

QWidget* HelpCenter::makeManualTab()
{
	auto* tab = new QWidget(this);
	auto* column = new QVBoxLayout(tab);
	auto* row = new QHBoxLayout;
	m_manualFind = new QLineEdit(tab);
	m_manualFind->setObjectName(QStringLiteral("helpManualFind"));
	m_manualFind->setPlaceholderText(tr("Find in the manual (Enter: next, Shift+Enter: previous)"));
	m_manualFind->setAccessibleName(tr("Find in the manual"));
	m_manualFind->setClearButtonEnabled(true);
	m_manualFind->installEventFilter(this);
	m_manualFound = new QLabel(tab);
	m_manualFound->setAccessibleName(tr("Find result"));
	row->addWidget(m_manualFind, 1);
	row->addWidget(m_manualFound);
	column->addLayout(row);
	column->addWidget(m_manual, 1);
	connect(m_manualFind, &QLineEdit::returnPressed, this, [this] { findInManual(m_manualFind->text()); });
	connect(m_manualFind, &QLineEdit::textEdited, this, [this](const QString& text) {
		m_manual->moveCursor(QTextCursor::Start);  // as typed: the first match from the top
		findInManual(text);
	});
	return tab;
}

bool HelpCenter::findInManual(const QString& text, bool backward)
{
	const QString needle = text.trimmed();
	m_manualFound->clear();
	if (needle.isEmpty()) { return false; }
	const QTextDocument::FindFlags flags = backward ? QTextDocument::FindBackward : QTextDocument::FindFlags();
	bool found = m_manual->find(needle, flags);
	if (!found)
	{
		m_manual->moveCursor(backward ? QTextCursor::End : QTextCursor::Start);  // round again from the other end
		found = m_manual->find(needle, flags);
	}
	if (!found)
	{
		m_manualFound->setText(tr("Not in the manual - try other words, the Command Reference or Help > Ask"));
		a11y::announceStatus(m_manualFound, m_manualFound->text());
	}
	return found;
}

bool HelpCenter::eventFilter(QObject* watched, QEvent* event)
{
	if (watched == m_manualFind && event->type() == QEvent::KeyPress)
	{
		const auto* key = static_cast<QKeyEvent*>(event);
		const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
		if (enter && (key->modifiers() & Qt::ShiftModifier))
		{
			findInManual(m_manualFind->text(), true);
			return true;
		}
	}
	return QDialog::eventFilter(watched, event);
}

void HelpCenter::follow(const QUrl& url)
{
	if (url.scheme() != QLatin1String("topic")) { return; }
	m_manual->scrollToAnchor(url.path());
	m_tabs->setCurrentIndex(0);
}

void HelpCenter::followManualLink(const QUrl& url)
{
	if (url.scheme() == QLatin1String("tour"))  // Q050-323: a task's tour is a link, so it starts the tour
	{
		QString error;
		QWidget* window = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
		if (GuidedTour::start(url.path(), window, &error) == nullptr)
		{
			qWarning() << "the manual's tour link" << url.toString() << "started no tour:" << error;
			return;
		}
		hide();  // the tour points at the window this dialog was covering
		return;
	}
	if (url.scheme() == QLatin1String("topic")) { follow(url); return; }
	if (!url.scheme().isEmpty() && url.scheme() != QLatin1String("file"))
	{
		QDesktopServices::openUrl(url);  // a page outside the manual, opened where it belongs
		return;
	}
	// A link inside the manual: another section of its page, or another page of it.
	if (!url.fragment().isEmpty()) { m_manual->scrollToAnchor(url.fragment()); return; }
	m_manual->setSource(url);
}

void HelpCenter::showContext(const QJsonObject& context)
{
	m_context->setText(context.isEmpty() ? QString() : help::contextHtml(context));
	m_context->setVisible(!context.isEmpty());
	if (!context.isEmpty()) { a11y::announceStatus(m_context, m_context->text()); }
}

QString HelpCenter::contextText() const
{
	return m_context->isHidden() ? QString() : QTextDocumentFragment::fromHtml(m_context->text()).toPlainText();
}

HelpCenter* HelpCenter::showHelp(const QString& topic, bool reference)
{
	if (s_center.isNull())
	{
		QWidget* parent = getGUI() != nullptr ? getGUI()->mainWindow() : nullptr;
		s_center = new HelpCenter(parent);
	}
	// The shortcuts as the menus have them now (the user may have rebound one), in the reference's entries.
	QMenuBar* bar = getGUI() != nullptr && getGUI()->mainWindow() != nullptr ? getGUI()->mainWindow()->menuBar() : nullptr;
	s_center->m_shortcuts = help::commandShortcuts(bar);
	s_center->filterReference(s_center->m_filter->text());
	s_center->showContext({});
	if (!topic.isEmpty()) { s_center->scrollManualTo(topic); }
	s_center->m_tabs->setCurrentIndex(reference ? 1 : 0);
	s_center->QDialog::show();
	// Raise AND activate: an already-open centre behind other open windows (About, Keyboard Shortcuts) stays
	// behind them when only raised, so Help > Manual seemed to do nothing (gui-1106).
	s_center->raise();
	s_center->activateWindow();
	return s_center;
}

bool HelpCenter::scrollManualTo(const QString& anchor)
{
	if (anchor.isEmpty()) { return false; }
	m_manual->verticalScrollBar()->setValue(0);
	m_manual->scrollToAnchor(anchor);
	m_tabs->setCurrentIndex(0);
	QCoreApplication::processEvents();
	return m_manual->verticalScrollBar()->value() != 0;
}

int HelpCenter::manualScroll() const { return m_manual->verticalScrollBar()->value(); }

//! Q050-323 (r2): the named anchor at or before @a position (an <a name> / <h2> id as a block char format).
QString anchorAtPosition(const QTextDocument* doc, int position)
{
	QString found;
	for (QTextBlock block = doc->begin(); block.isValid(); block = block.next())
	{
		if (block.position() > position) { break; }
		for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
		{
			const QTextFragment fragment = it.fragment();
			if (!fragment.isValid()) { continue; }
			const QStringList anchors = fragment.charFormat().anchorNames();
			if (!anchors.isEmpty()) { found = anchors.first(); }
		}
	}
	return found;
}

QString HelpCenter::manualAnchorAtView() const
{
	// The visible top (not the cursor, which scrollToAnchor need not move): the first block reaching the
	// viewport's top edge, then back to its heading anchor.
	const QRect view = m_manual->viewport()->rect();
	const QTextDocument* doc = m_manual->document();
	for (QTextBlock block = doc->begin(); block.isValid(); block = block.next())
	{
		if (m_manual->cursorRect(QTextCursor(block)).bottom() < view.top()) { continue; }
		return anchorAtPosition(doc, block.position());
	}
	return QString();
}

QString HelpCenter::manualAnchorAtCursor() const { return manualAnchorAtView(); }

QString HelpCenter::scrollManualToTitle(const QString& title)
{
	const QTextDocument* doc = m_manual->document();
	for (QTextBlock block = doc->begin(); block.isValid(); block = block.next())
	{
		if (block.text().trimmed() != title) { continue; }
		// The heading's own anchor: named on this block, so it differs from the anchor before it.
		const QString anchor = anchorAtPosition(doc, block.position() + block.length());
		if (anchor.isEmpty() || (block.position() > 0 && anchorAtPosition(doc, block.position() - 1) == anchor)) { continue; }
		m_manual->scrollToAnchor(anchor);
		m_tabs->setCurrentIndex(0);
		QCoreApplication::processEvents();
		return manualAnchorAtView();
	}
	return QString();
}

QString HelpCenter::referenceText() const { return m_reference->toPlainText(); }

void HelpCenter::findCommand(const QString& text)
{
	m_tabs->setCurrentIndex(1);
	m_filter->setText(text);  // filters as typing does
	filterReference(text);    // and when the text was already there
}

void HelpCenter::filterReference(const QString& text)
{
	const QString html = help::referenceHtml(text, m_shortcuts);
	m_reference->setHtml(html.isEmpty() ? tr("<p>No command matches. Try a task (mixing, recording), other words, "
		"or Help &gt; Ask.</p>") : html);
}

// ---------------------------------------------------------------------------

void installHelpEntries(QMenuBar* bar)
{
	if (bar->actions().isEmpty()) { return; }
	QMenu* help = bar->actions().last()->menu();
	if (help == nullptr || help->findChild<QAction*>(QStringLiteral("helpWhatsThis")) != nullptr) { return; }
	help->addSeparator();
	QAction* whatsThis = addCommandAction(help, HelpCenter::tr("What's This?"), QStringLiteral("app.help"),
		[] { return CommandCall{QStringLiteral("app.help"), {{QStringLiteral("whats_this"), true}}, {}, QString(), false}; });
	whatsThis->setObjectName(QStringLiteral("helpWhatsThis"));
	whatsThis->setShortcut(keySequence(Qt::SHIFT, Qt::Key_F1));
	// Design theme 21: help for the focused control from the keyboard - no hovering, no click needed.
	QAction* forThis = addCommandAction(help, HelpCenter::tr("Help for This"), QStringLiteral("app.help"),
		[] { return CommandCall{QStringLiteral("app.help"), {{QStringLiteral("context"), true}}, {}, QString(), false}; });
	forThis->setObjectName(QStringLiteral("helpForThis"));
	forThis->setShortcut(QKeySequence(Qt::Key_F1));
	addCommandAction(help, HelpCenter::tr("Manual"), QStringLiteral("app.help"),
		[] { return CommandCall{QStringLiteral("app.help"), {}, {}, QString(), false}; });
	addCommandAction(help, HelpCenter::tr("Command Reference"), QStringLiteral("app.help"),
		[] { return CommandCall{QStringLiteral("app.help"), {{QStringLiteral("reference"), true}}, {}, QString(), false}; });
	QMenu* tours = help->addMenu(HelpCenter::tr("Tours"));
	const QJsonArray installed = GuidedTour::tours();
	if (installed.isEmpty()) { tours->addAction(HelpCenter::tr("No tours installed"))->setEnabled(false); }
	for (const QJsonValue& tour : installed)
	{
		const QString name = tour.toObject().value(QStringLiteral("name")).toString();
		addCommandAction(tours, tour.toObject().value(QStringLiteral("title")).toString(name), QStringLiteral("app.tour"),
			[name] { return CommandCall{QStringLiteral("app.tour"), {{QStringLiteral("name"), name}}, {}, QString(), false}; });
	}
	addCommandAction(help, HelpCenter::tr("Appearance..."), QStringLiteral("window.appearance"),
		[] { return CommandCall{QStringLiteral("window.appearance"), {}, {}, QString(), true}; });
}

} // namespace lmms::gui
