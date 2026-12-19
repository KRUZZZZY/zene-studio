/*
 * SideBarCloseLifetimeTest.cpp - cluster new-p15-208: the SideBar close callback
 * must not run after its toolbar button is gone.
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
 */

/*! cluster new-p15-208: `SideBar::appendTab` connected a tab widget's
 *  `closeButtonClicked` to a contextless lambda capturing the raw toolbar
 *  button (`src/gui/SideBar.cpp:120`). A contextless functor connection stays
 *  connected until the *sender* dies; destroying the `SideBar` (and its child
 *  buttons) while the `SideBarWidget` outlives it left a live connection whose
 *  lambda dereferenced a freed `SideBarButton`. The connection must be bound
 *  to the button (or the toolbar) as its context so Qt disconnects it when
 *  that object is destroyed. This test drives the exact sequence: append a
 *  tab, delete the toolbar, then emit the close signal on the still-alive
 *  widget and require a harmless no-op. It also checks the live path still
 *  works: while the toolbar is alive, the close signal clicks the button. */

#include <QtTest>

#include <QDir>
#include <QPointer>
#include <QPushButton>
#include <QToolButton>

#include "Engine.h"
#include "GuiTestApplication.h"
#include "SideBar.h"
#include "SideBarWidget.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The toolbar button `SideBar::appendTab` created for @a widget, if it is still there.
QToolButton* tabButton(SideBar* bar, SideBarWidget* widget)
{
	for (QToolButton* button : bar->findChildren<QToolButton*>())
	{
		if (button->text().contains(widget->title())) { return button; }
	}
	return nullptr;
}

//! Finds the close `QPushButton` inside a `SideBarWidget` (its only push button).
QPushButton* closeButton(SideBarWidget* widget)
{
	return widget->findChild<QPushButton*>();
}

//! Evidence (the same seam MixerSelectionIdentityTest uses): with
//! ZENE_GUI_CAPTURE_DIR set, save @a widget's own render there - the real
//! interface after the driven interaction. Unset (the normal case, and CI),
//! nothing is written.
void captureWidget(QWidget* widget, const QString& name)
{
	const QByteArray dir = qgetenv("ZENE_GUI_CAPTURE_DIR");
	if (dir.isEmpty() || widget == nullptr) { return; }
	const QString folder = QString::fromLocal8Bit(dir);
	QDir().mkpath(folder);
	const QString path = folder + QLatin1Char('/') + name + QStringLiteral(".png");
	if (widget->grab().save(path)) { qInfo("gui capture: %s", qPrintable(path)); }
}

} // namespace

class SideBarCloseLifetimeTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! Normal path: while the toolbar is alive the close signal still clicks its button.
	void closeSignalClicksTheButtonWhileTheToolbarLives()
	{
		SideBar bar(Qt::Vertical, nullptr);
		auto* widget = new SideBarWidget(QStringLiteral("Alpha"), QPixmap(), nullptr);
		bar.appendTab(widget);

		QToolButton* button = tabButton(&bar, widget);
		QVERIFY2(button != nullptr, "appendTab created no toolbar button for the tab");
		QVERIFY(!button->isChecked());

		QPushButton* close = closeButton(widget);
		QVERIFY2(close != nullptr, "the tab widget has no close button");
		close->click();

		// The click toggles the checkable button on, which shows its tab.
		QVERIFY(button->isChecked());
		QVERIFY(widget->isVisible());

		// Evidence frame (only with ZENE_GUI_CAPTURE_DIR set): the toolbar with its
		// checked "Alpha" tab button and the shown tab widget beside it, i.e. the
		// state the driven close click left.
		bar.show();
		widget->show();
		bar.resize(240, 320);
		widget->resize(480, 320);
		QCoreApplication::processEvents();
		captureWidget(&bar, QStringLiteral("sidebar-close-clicked-button"));
		captureWidget(widget, QStringLiteral("sidebar-close-shown-widget"));

		delete widget;
	}

	//! The bug: the toolbar (and its buttons) die while the tab widget outlives
	//! them; the widget's close must then be a harmless no-op, not a dereference
	//! of the freed button.
	void closeAfterTheToolbarIsDestroyedDoesNotTouchTheDeadButton()
	{
		auto* widget = new SideBarWidget(QStringLiteral("Beta"), QPixmap(), nullptr);
		QPointer<QToolButton> button;
		{
			SideBar bar(Qt::Vertical, nullptr);
			bar.appendTab(widget);
			button = tabButton(&bar, widget);
			QVERIFY2(button != nullptr, "appendTab created no toolbar button for the tab");
		} // the toolbar and its child buttons are destroyed here

		QVERIFY2(button.isNull(), "the toolbar button survived its toolbar");

		QPushButton* close = closeButton(widget);
		QVERIFY2(close != nullptr, "the tab widget has no close button after its toolbar died");
		// Reaching the next line is the assertion: with the contextless lambda
		// this dereferences the freed button and the process dies here.
		close->click();
		QVERIFY(widget->isVisible() == false);

		delete widget;
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(SideBarCloseLifetimeTest)
#include "SideBarCloseLifetimeTest.moc"
