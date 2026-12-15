/*
 * AccessibleWindowHeightTest.cpp - accessible mode must not make the window taller than a 1000 px screen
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
/*! GUI sweep 050/m0-train-62 (cluster gui-1204-session-b-accessible-mode-large-targets): after a restart in
 *  accessible mode on a 1600 x 1000 screen the main window measured 1600 x 1055, with the footer and the
 *  bottom region below the edge. A window shown maximised cannot be smaller than its layout's own minimum,
 *  so a panel whose content needs more height than the screen has to scroll; it must not set the window's
 *  minimum past the screen. The mixer's strips are a column of 44 px targets in accessible mode
 *  (tokens::targetSize), which is the panel that outgrew a 1000 px screen - docked below the arrangement
 *  (the sweep's state) and as the Mix view's centre panel.
 *
 *  The process starts with ui/density="accessible" in its config, exactly as a restart after the choice.
 */

#include <QtTest>

#include <QEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"
#include "MixerView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The screen the sweep ran on: 1600 x 1000, so the window's own minimum height has to stay at or under 1000.
constexpr int ScreenHeight = 1000;

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Settle the layout, then what the window cannot go below: what a maximised window is forced to.
int minimumWindowHeight()
{
	QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
	QCoreApplication::processEvents();
	return getGUI()->mainWindow()->minimumSizeHint().height();
}

//! The scroll fallback the mixer's strips live in: the panel scrolls rather than growing the window.
QScrollArea* zoneScroll(MixerView* mixer)
{
	return mixer != nullptr ? mixer->findChild<QScrollArea*>(QStringLiteral("mixerZoneScroll")) : nullptr;
}

//! Show the panel @a id, and nothing when it already is: what a person's View-menu click does, without
//! depending on the state the previous case left behind.
bool ensurePanel(const QString& id)
{
	const QJsonObject state = ControlRegistry::instance()->invoke(QStringLiteral("window.get_state")).result;
	for (const QJsonValue& panel : state.value(QStringLiteral("panels")).toArray())
	{
		const QJsonObject entry = panel.toObject();
		if (entry.value(QStringLiteral("id")).toString() == id && entry.value(QStringLiteral("visible")).toBool()) { return true; }
	}
	return ControlRegistry::instance()->invoke(QStringLiteral("window.toggle"),
		{{QStringLiteral("editor"), id}}).ok;
}

} // namespace

class AccessibleWindowHeightTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		// A restart after the choice reads the density from the config file, before any widget exists.
		{
			QFile seed(m_home.filePath(QStringLiteral("zene.xml")));
			QVERIFY(seed.open(QIODevice::WriteOnly));
			seed.write("<?xml version=\"1.0\"?>\n<!DOCTYPE lmms-config-file>\n"
				"<lmmsconfig version=\"0.2.0-alpha\" configversion=\"3\">\n"
				"  <ui density=\"accessible\"/>\n"
				"</lmmsconfig>\n");
			seed.close();
		}
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		ControlRegistry::setReady(true);
		getGUI()->mainWindow()->show();
		QCoreApplication::processEvents();
		QVERIFY2(tokens::accessibleMode(), "the process did not start in accessible mode");
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The Mix view: the mixer is its centre panel and the note editor sits below it, the layout the first-run
	//! Mix view offers. The window must fit a 1000 px screen.
	void theMixViewFitsA1000PixelScreen()
	{
		QVERIFY(run(QStringLiteral("window.set_view"), {{QStringLiteral("view"), QStringLiteral("mix")}}).ok);
		QVERIFY(ensurePanel(QStringLiteral("detail")));
		const int minimum = minimumWindowHeight();
		QVERIFY2(minimum <= ScreenHeight,
			qPrintable(QStringLiteral("the main window needs %1 px in the Mix view, more than the %2 px screen")
				.arg(minimum).arg(ScreenHeight)));
	}

	//! The sweep's state: the Arrange view with the mixer docked in the bottom region. The window must still
	//! fit a 1000 px screen, and the strips - not the window - are what scrolls.
	void theDockedMixerFitsA1000PixelScreen()
	{
		QVERIFY(run(QStringLiteral("window.set_view"), {{QStringLiteral("view"), QStringLiteral("arrange")}}).ok);
		QVERIFY(ensurePanel(QStringLiteral("mixer")));
		const int minimum = minimumWindowHeight();
		QVERIFY2(minimum <= ScreenHeight,
			qPrintable(QStringLiteral("the main window needs %1 px with the mixer docked, more than the %2 px screen")
				.arg(minimum).arg(ScreenHeight)));
		MixerView* mixer = getGUI()->mixerView();
		QVERIFY(mixer != nullptr && mixer->isVisible());
		QScrollArea* scroll = zoneScroll(mixer);
		QVERIFY2(scroll != nullptr, "the mixer's zones have no scroll fallback");
		// A panel shorter than one strip scrolls to it: the strips keep their whole height, so every control
		// stays reachable instead of being cut by the region's edge.
		QVERIFY2(scroll->verticalScrollBar()->isVisible(),
			qPrintable(QStringLiteral("the strips are cut: %1 px of panel for a %2 px strip and no scroll bar")
				.arg(scroll->viewport()->height()).arg(scroll->widget()->minimumSizeHint().height())));
		QVERIFY(scroll->widget()->height() >= scroll->widget()->minimumSizeHint().height());
	}

	//! The fallback changes nothing when there is room: a window taller than a strip shows no scroll bar.
	void aWindowWithRoomForTheStripsShowsNoScrollBar()
	{
		QVERIFY(run(QStringLiteral("window.set_view"), {{QStringLiteral("view"), QStringLiteral("mix")}}).ok);
		MainWindow* window = getGUI()->mainWindow();
		MixerView* mixer = getGUI()->mixerView();
		QVERIFY(mixer != nullptr);
		window->resize(1600, ScreenHeight + 400);  // a taller window: the Mix view's centre has the room
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		QCoreApplication::processEvents();
		QScrollArea* scroll = zoneScroll(mixer);
		QVERIFY(scroll != nullptr);
		QVERIFY2(!scroll->verticalScrollBar()->isVisible(),
			qPrintable(QStringLiteral("a %1 px tall panel scrolls a strip that needs %2 px")
				.arg(scroll->viewport()->height()).arg(scroll->widget()->minimumSizeHint().height())));
		window->resize(1600, ScreenHeight);
		QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
		QCoreApplication::processEvents();
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AccessibleWindowHeightTest)
#include "AccessibleWindowHeightTest.moc"
