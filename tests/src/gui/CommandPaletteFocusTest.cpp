/*
 * CommandPaletteFocusTest.cpp - the palette opens with its search field holding the keyboard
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

/*! The palette's one input is its filter line, so opening the palette has to hand that line the
 *  keyboard - at once, from the palette itself, not whenever (or if) the platform activates the new
 *  window. The sweep opened View > Command Palette... and typed "undo" before clicking the field: the
 *  field stayed empty and the keys went to the window, which is what a window with no focus widget
 *  does. This suite opens the palette through the product's own menu action and types at its WINDOW -
 *  the way the platform delivers a keystroke - with no click on the field and no event-loop turn in
 *  between, and keeps the resulting screen as the GUI artifact.
 *  Its own executable because CommandPaletteTest.cpp is at the 500-code-line file-length cap
 *  (gui-1203 B19); the behaviour belongs to that palette all the same.
 */

#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMetaObject>
#include <QTemporaryDir>
#include <QWindow>

#include "CommandPalette.h"
#include "ControlRegistry.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "MainWindow.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! @a text typed at @a window, the way the platform delivers a keystroke: to the window, which hands the
//! key to the widget that holds the window's keyboard focus. No widget is named here, so a field that
//! does not hold that focus does not receive the key - exactly what the person's keyboard does.
void typeAtWindow(QWindow* window, const QString& text)
{
	for (const QChar character : text)
	{
		QKeyEvent press(QEvent::KeyPress, character.toUpper().unicode(), Qt::NoModifier, QString(character));
		QCoreApplication::sendEvent(window, &press);
	}
}

//! The View menu's Command Palette... entry: the product's own action, found by the command it declares.
//! The View menu rebuilds itself on show (MainWindow::updateViewMenu), so it is asked to rebuild first.
QAction* paletteEntry(QMenuBar* bar)
{
	for (QAction* top : bar->actions())
	{
		QMenu* menu = top->menu();
		if (menu == nullptr) { continue; }
		QMetaObject::invokeMethod(menu, "aboutToShow");
		for (QAction* entry : menu->actions())
		{
			if (entry->property("controlCommand").toString() == QStringLiteral("window.command_palette")) { return entry; }
		}
	}
	return nullptr;
}

//! The palette on screen, or nullptr when none is visible.
CommandPalette* openPalette()
{
	for (QWidget* widget : QApplication::topLevelWidgets())
	{
		auto* palette = qobject_cast<CommandPalette*>(widget);
		if (palette != nullptr && palette->isVisible()) { return palette; }
	}
	return nullptr;
}

} // namespace

class CommandPaletteFocusTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr && getGUI()->mainWindow() != nullptr);
		ControlRegistry::setReady(true);
		m_captures = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (m_captures.isEmpty()) { m_captures = m_home.filePath(QStringLiteral("capture")); }
		QVERIFY2(QDir().mkpath(m_captures), qPrintable(m_captures));
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! The reported bug: the palette opened without focusing its search field, so the query typed at the
	//! freshly opened palette (the sweep's "undo") never reached it. The field holds the window's keyboard
	//! focus the moment the palette opens - before any event-loop turn, without a click on the field and
	//! without waiting for the platform to activate the new window - and a key typed at the window lands
	//! in the query, which filters the list.
	void theSearchFieldHoldsTheKeyboardFocusWhenThePaletteOpens()
	{
		MainWindow* window = getGUI()->mainWindow();
		window->show();
		QCoreApplication::processEvents();
		QAction* entry = paletteEntry(window->menuBar());
		QVERIFY2(entry != nullptr, "the View menu has no Command Palette... entry");
		entry->trigger();
		CommandPalette* palette = openPalette();
		QVERIFY2(palette != nullptr, "Command Palette... opened no palette");
		QLineEdit* filter = palette->findChild<QLineEdit*>();
		QVERIFY(filter != nullptr);
		// Nothing has turned the event loop since the trigger: the palette itself gives the field the keyboard.
		QVERIFY2(palette->focusWidget() == filter, "the palette opened without focusing its search field");
		typeAtWindow(palette->windowHandle(), QStringLiteral("undo"));
		QCOMPARE(filter->text(), QStringLiteral("undo"));
		QVERIFY2(!palette->shown().isEmpty() && palette->shown().size() < palette->entries().size(),
			"the query typed at the open palette did not filter its list");
		// The GUI artifact: the palette, opened from the menu and typed at without a click, on screen.
		palette->raise();
		palette->activateWindow();
		QCoreApplication::processEvents();
		QVERIFY2(capture(*palette), qPrintable(m_captureMechanism));
		palette->close();
		QCoreApplication::processEvents();
		QVERIFY2(openPalette() == nullptr, "the palette stayed open after it was closed");
	}

private:
	//! @a widget rendered with the product's own window.screenshot command, and the mechanism recorded.
	//! The offscreen platform keeps no active-window bookkeeping of its own, so when it names another
	//! window the palette's own grab() stands in and the PNG is still the palette as it is on screen.
	bool capture(QWidget& widget)
	{
		const QString path = m_captures + QStringLiteral("/palette-focused-typed-undo.png");
		const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
			{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("active")}});
		const bool named = QApplication::activeWindow() == &widget;
		m_captureMechanism = (taken.ok && named) ? QStringLiteral("window.screenshot -> ")
			: QStringLiteral("QWidget::grab() -> ");
		m_captureMechanism += path;
		qInfo().noquote() << "captured with" << m_captureMechanism;
		if (taken.ok && named) { return true; }
		return widget.grab().save(path, "PNG") && QFileInfo(path).size() > 0;
	}

	QTemporaryDir m_home;
	QString m_captures;
	QString m_captureMechanism;
};

QTEST_MAIN(CommandPaletteFocusTest)
#include "CommandPaletteFocusTest.moc"
