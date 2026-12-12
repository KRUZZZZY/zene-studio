/*
 * ChannelDelayFormLifetimeTest.cpp - a delay form opened from a nested menu outlives that menu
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

/*! gui-1211 Step 1 (050/m0-train-63): the Channel Delay form is destroyed when its submenu closes.
 *  From a mixer strip's context menu (More > Strip > "Channel Delay (0 samples)...") the form must
 *  outlive the menu chain that opened it: MixerChannelView::contextMenuEvent exec()s the menu and
 *  deletes it the moment an action is chosen, so a form parented to the enclosing QMenu dies with
 *  it before a value can be entered (the patrol could not enter 220 samples, twice). The form's
 *  host is the first non-menu widget above the menu - the persistent widget the context menu
 *  belongs to, never the main window blanket-style, so the track header's form stays inside the
 *  header (TrackHeaderOwnedDialogTest) and this form's buttons keep the standard chrome.
 *
 *  The test builds the menu the way MixerChannelView builds it (a caption menu on a persistent
 *  host, populateChannel on its "More" submenu), triggers the real Channel Delay entry, deletes
 *  the whole menu chain as contextMenuEvent does, then types in the surviving form and accepts
 *  it. Needs the real application. */

#include <QtTest>

#include <QAction>
#include <QCoreApplication>
#include <QMenu>
#include <QPointer>
#include <QLatin1String>
#include <QTemporaryDir>

#include "CommandForm.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "Mixer.h"
#include "ShellCommandMenus.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QString ch(int index) { return control::channelIdOf(Engine::mixer()->mixerChannel(index)); }

//! The submenu under @a menu at @a path (each element a menu title), or nullptr.
QMenu* submenu(QMenu* menu, const QStringList& path)
{
	QMenu* at = menu;
	for (const QString& title : path)
	{
		QMenu* next = nullptr;
		for (QAction* action : at->actions())
		{
			if (action->menu() != nullptr && action->text().remove(QLatin1Char('&')) == title) { next = action->menu(); }
		}
		if (next == nullptr) { return nullptr; }
		at = next;
	}
	return at;
}

//! The action whose text starts with @a text under the submenus @a path of @a menu, or nullptr.
QAction* findAction(QMenu* menu, const QStringList& path, const QString& text)
{
	QMenu* at = submenu(menu, path);
	if (at == nullptr) { return nullptr; }
	for (QAction* action : at->actions())
	{
		if (action->text().remove(QLatin1Char('&')).startsWith(text)) { return action; }
	}
	return nullptr;
}

//! gui-1211 evidence: CHANNEL_DELAY_SHOT=<png> renders @a form after the menu chain is gone, through
//! the product's own window.screenshot where this platform names it active, else the form's own
//! grab() (the offscreen platform keeps no active-window bookkeeping).
bool saveFormShot(QWidget* form, const QString& path)
{
	form->raise();
	QCoreApplication::processEvents();
	if (QApplication::activeWindow() == form)
	{
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		if (taken.ok)
		{
			qInfo() << "captured the Channel Delay form with window.screenshot window=active:" << path;
			return true;
		}
	}
	qInfo() << "captured the Channel Delay form with its own grab() (no active window here):" << path;
	return form->grab().save(path, "PNG");
}

} // namespace

class ChannelDelayFormLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		while (Engine::mixer()->numChannels() < 3) { Engine::mixer()->createChannel(); }
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! gui-1211: from the strip's More > Strip menu - the shape MixerChannelView builds and
	//! deletes - the Channel Delay entry's form lives past the menu, takes a value, and the
	//! channel keeps it. 220 samples is the finding's value; 0 is the starting point.
	void theChannelDelayFormOutlivesItsContextMenu()
	{
		QWidget channelHost;
		auto* channelMenu = new QMenu(&channelHost);
		ShellCommandMenus::populateChannel(channelMenu->addMenu(QStringLiteral("More")), ch(2));
		QAction* channelEntry = findAction(channelMenu, {QStringLiteral("More"), QStringLiteral("Strip")},
			QStringLiteral("Channel Delay"));
		QVERIFY2(channelEntry != nullptr, "the More > Strip menu offers no Channel Delay entry");
		QCOMPARE(channelEntry->property("controlCommand").toString(), QStringLiteral("pdc.set_offset"));
		channelEntry->trigger();
		auto* form = channelHost.findChild<CommandForm*>();
		QVERIFY2(form != nullptr, "the Channel Delay entry opened no form");
		const QPointer<CommandForm> guard = form;
		// What MixerChannelView::contextMenuEvent does on exec() returning: the whole menu chain
		// is deleted while the modeless form is still on screen.
		delete channelMenu;
		QVERIFY2(!guard.isNull(), "the Channel Delay form died with its context menu");
		QVERIFY(form->windowTitle().contains(QStringLiteral("delay"), Qt::CaseInsensitive)
			|| form->windowTitle().contains(QStringLiteral("offset"), Qt::CaseInsensitive));
		if (const QString shot = qEnvironmentVariable("CHANNEL_DELAY_SHOT"); !shot.isEmpty())
		{
			QVERIFY2(saveFormShot(form, shot), "the evidence capture of the Channel Delay form failed");
		}
		QVERIFY2(form->setField(QStringLiteral("offset_samples"), 220), "the form took no offset value");
		form->accept();
		QCOMPARE(Engine::mixer()->mixerChannel(2)->offsetFrames(), 220);
		// And the menu entry now names the stored value, as the finding expects.
		QMenu again(&channelHost);
		ShellCommandMenus::populateChannel(again.addMenu(QStringLiteral("More")), ch(2));
		QVERIFY(findAction(&again, {QStringLiteral("More"), QStringLiteral("Strip")},
			QStringLiteral("Channel Delay (220 samples)")) != nullptr);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(ChannelDelayFormLifetimeTest)
#include "ChannelDelayFormLifetimeTest.moc"
