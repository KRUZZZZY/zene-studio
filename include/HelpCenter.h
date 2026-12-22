/*
 * HelpCenter.h - the manual, the command reference and the guided tours inside the application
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
#ifndef LMMS_GUI_HELP_CENTER_H
#define LMMS_GUI_HELP_CENTER_H

#include <QDialog>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>

#include "lmms_export.h"

class QFrame;
class QLabel;
class QLineEdit;
class QMenuBar;
class QPushButton;
class QTabWidget;
class QTextBrowser;

namespace lmms::gui
{

/*! 0.5.0 L14 (WF-136): the manual inside the application - the bundled HTML (data/manual) in one tab
 *  and, in another, the command reference built from the registry itself: every command's id, its
 *  description and its arguments, filtered as you type. It cannot drift from the program: the
 *  reference is the registry.
 *  0.5.0 design theme 21: the manual has a find field (Enter finds the next match, Shift+Enter the one
 *  before); the reference is grouped by task - the manual's own sections, each linking to it - names each
 *  command by its friendly name (CommandMetadata) with its id and shortcut secondary, and finds by task
 *  words too ("mixer" finds the mixing commands); and in-context help (F1, app.help's 'context') shows
 *  what the focused control is and does above the manual, opened at its section - help that needs no
 *  hovering (HelpTasks.h). */
class LMMS_EXPORT HelpCenter : public QDialog
{
	Q_OBJECT
public:
	//! Show it (one window), on the manual at @a topic (an anchor, e.g. "mix") or on the reference.
	static HelpCenter* showHelp(const QString& topic, bool reference = false);
	QString referenceText() const;
	void filterReference(const QString& text);
	//! The reference tab, its find field holding @a text (app.help's 'query').
	void findCommand(const QString& text);
	//! Show @a context (help::contextHelp) above the tabs; an empty one hides the panel.
	void showContext(const QJsonObject& context);
	//! The in-context panel's text; empty while it is hidden.
	QString contextText() const;
	//! Find @a text in the manual after (or, @a backward, before) the last match, wrapping round; false when absent.
	bool findInManual(const QString& text, bool backward = false);
	//! Q050-323: scroll the manual to @a anchor (a task anchor such as "task-mix-export" or an area such
	//! as "mix") and bring the manual tab forward; false when the anchor is not in the manual.
	bool scrollManualTo(const QString& anchor);
	//! Q050-323 (r2): the anchor the manual is currently scrolled to - the named anchor whose rendered
	//! position is at (or just above) the top of the viewport - or empty when none is named there. This
	//! is what a navigation check reads instead of searching: it names where the view actually is.
	QString manualAnchorAtView() const;
	//! Q050-323 (r2): scroll the manual to the heading whose text is @a title (an <h2>/<h3>), then return
	//! the anchor the view is at; empty when no heading carries that title. Test support for checking a
	//! destination without searching for its body text.
	QString scrollManualToTitle(const QString& title);
	//! Q050-323 (r2): the anchor of the block that holds the text cursor's position in the manual, by
	//! walking back through the rendered blocks to the nearest heading anchor; empty at the top.
	QString manualAnchorAtCursor() const;
	//! Q050-323: the manual's vertical scrollbar value after the last scroll (0 at its top).
	int manualScroll() const;

protected:
	//! Shift+Enter in the manual's find field finds backwards.
	bool eventFilter(QObject* watched, QEvent* event) override;

private:
	explicit HelpCenter(QWidget* parent);
	QWidget* makeManualTab();
	//! A "topic:<anchor>" link opens the manual there; any other opens outside.
	void follow(const QUrl& url);
	//! A manual link: "tour:<name>" starts that tour over the main window, "topic:<anchor>" opens the manual
	//! there, a link inside the manual stays in it, and any other opens where it belongs.
	void followManualLink(const QUrl& url);
	QTabWidget* m_tabs;
	QTextBrowser* m_manual;
	QTextBrowser* m_reference;
	QLineEdit* m_filter;
	QLineEdit* m_manualFind = nullptr;
	QLabel* m_manualFound = nullptr;
	QLabel* m_context = nullptr;
	QHash<QString, QString> m_shortcuts;  //!< command id -> its menu shortcut, read when the window is shown
};

/*! 0.5.0 L14 (WF-140): a guided tour - steps (data/tours/<name>.json: target, panel, title, text)
 *  shown one at a time in a frame beside the widget each points at (found by object name), the rest of
 *  the window dimmed. A step whose target is hidden shows its panel first (window.toggle). Back,
 *  Next and Close; Close, Escape or the last Next ends it. */
class LMMS_EXPORT GuidedTour : public QWidget
{
	Q_OBJECT
public:
	//! The usable tours there are: their names (the file names) and titles. A file that is not a usable tour
	//! (not JSON, no steps, or a step with no title or text) is left out and reported.
	static QJsonArray tours();
	//! The usable tour @a name as its file has it (title, steps); an empty object, and @a error, when there is none.
	static QJsonObject tour(const QString& name, QString* error);
	//! Start the tour @a name over @a window; nullptr (and @a error) when there is no such usable tour.
	static GuidedTour* start(const QString& name, QWidget* window, QString* error);
	int stepCount() const { return static_cast<int>(m_steps.size()); }
	int step() const { return m_step; }
	void showStep(int index);

protected:
	void paintEvent(QPaintEvent* event) override;
	//! Escape ends the tour.
	void keyPressEvent(QKeyEvent* event) override;
	//! The window, target or a scrolling ancestor changed: update the overlay, hole and step frame.
	bool eventFilter(QObject* watched, QEvent* event) override;

private slots:
	void place();

private:
	GuidedTour(const QJsonArray& steps, QWidget* window);
	QWidget* targetOf(int index) const;

	QJsonArray m_steps;
	int m_step = 0;
	QRect m_hole;
	QFrame* m_bubble;
	QLabel* m_title;
	QLabel* m_text;
	QPushButton* m_back = nullptr;
	QPushButton* m_next = nullptr;
};

//! Help menu entries: What's This?, Help for This (F1), Manual, Command Reference, Tours, Appearance.
LMMS_EXPORT void installHelpEntries(QMenuBar* bar);

} // namespace lmms::gui

#endif // LMMS_GUI_HELP_CENTER_H
