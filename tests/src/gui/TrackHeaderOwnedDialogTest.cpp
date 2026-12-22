/*
 * TrackHeaderOwnedDialogTest.cpp - a window the track header owns keeps the standard chrome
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

/*! Cluster gui-1129-session-c-track-delay-offset-v03: the form the track header's More menu opens
 *  (Track Delay..., and on a sample track Insert Test Signal...) drew Run and Cancel as the
 *  header's own 14 px squares, their labels squeezed into each other at the bottom right.
 *
 *  Cause: the theme scoped the header's square buttons with an ancestor-CLASS selector
 *  (`lmms--gui--TrackOperationsWidget QPushButton`, data/themes/zene/zene.qss). Qt applies an
 *  application stylesheet to a dialog through its parent chain, and CommandRun's hostOf() parents
 *  a form to the widget the menu belongs to - for the header's Actions menu that is the
 *  TrackOperationsWidget itself, whose menu is `new QMenu(this)` - so every QPushButton in the
 *  form took the header's rule.
 *
 *  Held here, on the real header of a real track row: the two forms the finding names lay Run and
 *  Cancel out exactly as the same form does with no track header above it, and each button is wide
 *  enough for its own label; the header's gear stays the small square that opens its menu.
 */

#include <QtTest>

#include <QAction>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QTemporaryDir>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "SampleTrack.h"
#include "ShellCommandMenus.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackOperationsWidget.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The arranger row of @a track, or null.
TrackView* rowOf(Track* track)
{
	for (TrackView* view : getGUI()->songEditor()->m_editor->trackViews())
	{
		if (view->getTrack() == track) { return view; }
	}
	return nullptr;
}

//! The header of @a track's row, or null.
TrackOperationsWidget* headerOf(Track* track)
{
	TrackView* row = rowOf(track);
	return row != nullptr ? row->findChild<TrackOperationsWidget*>() : nullptr;
}

//! The header's own menu button (the gear): the one push button that carries a menu.
QPushButton* gearButton(TrackOperationsWidget* header)
{
	for (QPushButton* button : header->findChildren<QPushButton*>())
	{
		if (button->menu() != nullptr) { return button; }
	}
	return nullptr;
}

//! The action at any depth under @a menu whose text begins with @a start, or null.
QAction* actionStartingWith(QMenu* menu, const QString& start)
{
	for (QAction* action : menu->actions())
	{
		if (action->menu() != nullptr)
		{
			if (QAction* found = actionStartingWith(action->menu(), start)) { return found; }
			continue;
		}
		if (action->text().remove(QLatin1Char('&')).startsWith(start)) { return action; }
	}
	return nullptr;
}

//! The button of @a form whose text (without its mnemonic) is @a text, or null.
QPushButton* buttonNamed(QWidget* form, const QString& text)
{
	for (QPushButton* button : form->findChildren<QPushButton*>())
	{
		if (button->text().remove(QLatin1Char('&')) == text) { return button; }
	}
	return nullptr;
}

struct ActionWidths
{
	int run = 0;     //!< the Run button's width as laid out
	int cancel = 0;  //!< the Cancel button's width as laid out
};

//! What a form's footer actions were laid out at; run of -1 when a button is missing.
ActionWidths actionWidths(QWidget* form)
{
	ActionWidths widths;
	QDialogButtonBox* box = form->findChild<QDialogButtonBox*>();
	QPushButton* run = buttonNamed(form, QStringLiteral("Run"));
	QPushButton* cancel = box != nullptr ? box->button(QDialogButtonBox::Cancel) : nullptr;
	widths.run = run != nullptr ? run->width() : -1;
	widths.cancel = cancel != nullptr ? cancel->width() : -1;
	return widths;
}

QString describe(const ActionWidths& widths)
{
	return QStringLiteral("Run %1 px, Cancel %2 px").arg(widths.run).arg(widths.cancel);
}

//! Evidence for a run that asks for it: ZENE_TEST_FORM_SHOT=<dir> writes the form as rendered.
void saveShot(QWidget* form, const QString& name)
{
	const QString dir = qEnvironmentVariable("ZENE_TEST_FORM_SHOT");
	if (dir.isEmpty()) { return; }
	QCoreApplication::processEvents();
	form->grab().save(dir + QLatin1Char('/') + name);
}

//! The same form built for @a call with no widget above it: the chrome every dialog starts from.
ActionWidths parentlessActionWidths(const CommandCall& call)
{
	CommandForm form(call);
	form.show();
	QCoreApplication::processEvents();
	return actionWidths(&form);
}

//! @a button is wide enough for the label it draws, so nothing is drawn over its neighbour.
bool labelFits(QWidget* form, const QString& text)
{
	QPushButton* button = buttonNamed(form, text);
	return button != nullptr && button->width() >= button->fontMetrics().horizontalAdvance(button->text()) + 8;
}

//! @a window sits inside @a ancestor: the header itself or anything it owns, its menu included.
bool inside(const QWidget* window, const QWidget* ancestor)
{
	for (const QWidget* at = window; at != nullptr; at = at->parentWidget())
	{
		if (at == ancestor) { return true; }
	}
	return false;
}

//! Render @a form to @a path with the product's own window.screenshot command, in its "active" form. "active"
//! is the form only when the platform reports one; the offscreen platform keeps no active-window bookkeeping of
//! its own, so the form is asked to activate itself first, and when even that leaves another window active the
//! capture uses the form's own grab() and says which mechanism produced the PNG (cluster new-p15-298).
bool captureWithWindowScreenshot(QWidget* form, const QString& path)
{
	form->raise();
	form->activateWindow();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == form)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const QSize shot(taken.result.value(QStringLiteral("width")).toInt(),
			taken.result.value(QStringLiteral("height")).toInt());
		if (taken.ok && shot == form->size())
		{
			qInfo().noquote() << "captured with window.screenshot window=active ->" << path;
			return true;
		}
	}
	qInfo().noquote() << "captured with the form's own grab() (no active window on this platform) ->" << path;
	return form->grab().save(path, "PNG") && QFileInfo(path).size() > 0;
}

} // namespace

class TrackHeaderOwnedDialogTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		Engine::getSong()->clearProject();
		QCoreApplication::processEvents();
	}

	//! The finding's first form: Track Delay... from a track's header, its Run and Cancel as the
	//! same form lays them out with no header above it.
	void theTrackDelayFormFromTheHeaderKeepsTheStandardActions()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(track != nullptr);
		QCoreApplication::processEvents();
		TrackOperationsWidget* header = headerOf(track);
		QVERIFY2(header != nullptr, "the track has no header row in the arranger");

		CommandForm* form = openFormFromHeader(header, track, QStringLiteral("Track Delay"));
		QVERIFY2(form != nullptr, "the header's Track Delay entry opened no form");
		QVERIFY2(inside(form, header), "the form is not parented inside the track header");
		saveShot(form, QStringLiteral("track-delay-form.png"));

		// The header still owns its gear: the square that opens this very menu.
		QPushButton* gear = gearButton(header);
		QVERIFY2(gear != nullptr, "the track header has no menu button");
		QCOMPARE(gear->width(), gear->height());
		QVERIFY2(gear->width() < 40, qPrintable(QStringLiteral("the header's gear grew to %1 px").arg(gear->width())));

		const ActionWidths here = actionWidths(form);
		const ActionWidths plain = parentlessActionWidths(
			CommandCall{QStringLiteral("pdc.set_offset"), {{QStringLiteral("target"), control::trackIdOf(track)}},
				{}, QStringLiteral("Track Delay"), true});
		QVERIFY2(here.run > 0 && here.cancel > 0, qPrintable(describe(here)));
		QVERIFY2(labelFits(form, QStringLiteral("Run")), qPrintable(QStringLiteral("Run's label does not fit: ") + describe(here)));
		QVERIFY2(labelFits(form, QStringLiteral("Cancel")),
			qPrintable(QStringLiteral("Cancel's label does not fit: ") + describe(here)));
		QVERIFY2(here.run == plain.run && here.cancel == plain.cancel,
			qPrintable(QStringLiteral("the header changed the form's actions: %1 here, %2 with no header above it")
				.arg(describe(here), describe(plain))));
	}

	//! The finding's second form: Insert Test Signal... on a sample track's header, same contract.
	void theInsertTestSignalFormFromASampleTracksHeaderKeepsTheStandardActions()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(track != nullptr);
		QCoreApplication::processEvents();
		TrackOperationsWidget* header = headerOf(track);
		QVERIFY2(header != nullptr, "the track has no header row in the arranger");

		CommandForm* form = openFormFromHeader(header, track, QStringLiteral("Insert Test Signal"));
		QVERIFY2(form != nullptr, "the header's Insert Test Signal entry opened no form");
		QVERIFY2(inside(form, header), "the form is not parented inside the track header");
		saveShot(form, QStringLiteral("insert-test-signal-form.png"));

		const ActionWidths here = actionWidths(form);
		CommandCall plainCall{QStringLiteral("sample.generate"), {{QStringLiteral("track"), control::trackIdOf(track)}},
			{{QStringLiteral("position"), 0}, {QStringLiteral("length"), 192}, {QStringLiteral("kind"), QStringLiteral("tone")}},
			QStringLiteral("Insert Test Signal"), true};
		const ActionWidths plain = parentlessActionWidths(plainCall);
		QVERIFY2(here.run > 0 && here.cancel > 0, qPrintable(describe(here)));
		QVERIFY2(here.run == plain.run && here.cancel == plain.cancel,
			qPrintable(QStringLiteral("the header changed the form's actions: %1 here, %2 with no header above it")
				.arg(describe(here), describe(plain))));
	}

	//! cluster new-p15-298: a form's fixed row names the track it acts on from the project's own data, so the
	//! name is shown, not interpreted. A track called `<b>Muted</b>` must read literally there - a reviewer of
	//! the command's target is not shown a word the project does not hold.
	void theFixedTargetRowReadsTheTracksNameLiterally()
	{
		Track* track = Track::create(Track::Type::Sample, Engine::getSong());
		QVERIFY(track != nullptr);
		track->setName(QStringLiteral("<b>Muted</b>"));
		QCoreApplication::processEvents();
		TrackOperationsWidget* header = headerOf(track);
		QVERIFY2(header != nullptr, "the track has no header row in the arranger");
		CommandForm* form = openFormFromHeader(header, track, QStringLiteral("Track Delay"));
		QVERIFY2(form != nullptr, "the header's Track Delay entry opened no form");
		QLabel* value = form->findChild<QLabel*>(QStringLiteral("fixed:target"));
		QVERIFY2(value != nullptr, "the Track Delay form has no fixed row for the track it acts on");
		QVERIFY2(value->text().contains(QStringLiteral("<b>Muted</b>")), qPrintable(value->text()));
		QVERIFY2(value->textFormat() == Qt::PlainText,
			qPrintable(QStringLiteral("the fixed row renders the project's own name '%1' as rich text").arg(value->text())));
		const QString dir = qEnvironmentVariable("ZENE_TEST_FORM_SHOT");
		if (!dir.isEmpty())
		{
			QVERIFY2(captureWithWindowScreenshot(form, dir + QStringLiteral("/fixed-target-name.png")), qPrintable(dir));
		}
		form->close();
	}

private:
	//! Trigger the header-menu action whose label begins with @a start, the way the header's More
	//! submenu carries it (`new QMenu(header)`, so every form it opens is parented inside the header),
	//! and the form that opened, or null.
	CommandForm* openFormFromHeader(TrackOperationsWidget* header, Track* track, const QString& start)
	{
		QMenu* gearMenu = new QMenu(header);  // what TrackOperationsWidget's own m_trackOps->setMenu() gets
		QMenu* more = gearMenu->addMenu(QStringLiteral("More"));  // updateMenu(): populateTrack(toMenu->addMenu(tr("More")))
		ShellCommandMenus::populateTrack(more, track);
		QAction* entry = actionStartingWith(more, start);
		if (entry == nullptr) { return nullptr; }
		entry->trigger();
		QCoreApplication::processEvents();
		return header->findChild<CommandForm*>();
	}

	QTemporaryDir m_home;
};

QTEST_MAIN(TrackHeaderOwnedDialogTest)

#include "TrackHeaderOwnedDialogTest.moc"
