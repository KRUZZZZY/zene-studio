/*
 * AccessibleShellSizingTest.cpp - accessible mode must not grow the shell past a 1600 px screen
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
/*! GUI sweep 050/m0-train-56 (cluster gui-1129-session-b-accessible-mode-large-targets): with accessible
 *  mode on, the main window grew to 1762 px on a 1600 px screen and clipped the Browser. The shell's
 *  layout minimum (what keeps the window from shrinking, and grows it past the screen) must stay within
 *  a 1600 px wide screen with the note editor open. The process starts with ui/density="accessible" in its
 *  config, exactly as a restart after the choice.
 */

#include <QtTest>

#include <QAction>
#include <QSplitter>
#include <QTemporaryDir>

#include "Appearance.h"
#include "ConfigManager.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "NoteEditor.h"
#include "NotePlayHandle.h"
#include "Shell.h"
#include "ShellChrome.h"
#include "ShellOverflow.h"
#include "ShellLayout.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A shell at @a width with the note editor open in it and a plain widget in every other panel.
struct World
{
	Shell shell;
	NoteEditor* editor = new NoteEditor;

	explicit World(int width)
	{
		for (const ShellPanelSpec& spec : ShellLayout::panels())
		{
			shell.mount(spec.id, spec.id == QLatin1String("detail") ? static_cast<QWidget*>(editor) : new QWidget);
		}
		shell.resize(width, 1000);
		shell.show();
		QVERIFY(QTest::qWaitForWindowExposed(&shell));
		if (!editor->isVisible()) { shell.togglePanel(QStringLiteral("detail")); }
		QVERIFY(editor->isVisible());
	}

	ShellButton* toolButton(const QString& name) const
	{
		for (ShellButton* button : editor->findChildren<ShellButton*>())
		{
			if (button->defaultAction() != nullptr && button->defaultAction()->text() == name) { return button; }
		}
		return nullptr;
	}
};

} // namespace

class AccessibleShellSizingTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		qputenv("HOME", m_home.path().toLocal8Bit());
		qputenv("ZENE_UI_SCALE_FILE", m_home.filePath(QStringLiteral("scale")).toLocal8Bit());
		ConfigManager::inst()->loadConfigFile(m_home.filePath(QStringLiteral("zene.xml")));
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("density"), QStringLiteral("accessible"));
		Engine::init(true);
		NotePlayHandleManager::init();
	}

	void cleanupTestCase() { Engine::destroy(); }

	//! Accessible mode, note editor open: the shell's minimum width fits a 1600 px screen.
	void theAccessibleShellsMinimumFitsA1600PixelScreen()
	{
		QVERIFY(tokens::accessibleMode());
		QVERIFY(appearance::startedWith().accessible);
		World world(1600);
		const int minimum = world.shell.minimumSizeHint().width();
		QVERIFY2(minimum <= 1600, qPrintable(QStringLiteral("shell minimum width is %1").arg(minimum)));
	}

	//! On a window narrower than the toolbar's controls, none is cut off: each is on the bar or in its More menu,
	//! and the tools stay on the bar longest.
	void everyToolbarControlIsOnTheBarOrInItsMoreMenu()
	{
		World world(1300);
		const auto* row = world.editor->findChild<ShellOverflowRow*>();
		QVERIFY2(row != nullptr, "the note editor's toolbar has no overflow row");
		const QList<QToolButton*> overflowed = row->moreButton()->overflowed();
		QVERIFY2(!overflowed.isEmpty(), "at 1300 px the accessible toolbar should overflow");
		int buttons = 0;
		for (const ShellButton* button : world.editor->findChildren<ShellButton*>())
		{
			if (button->defaultAction() == nullptr || !row->isAncestorOf(button)) { continue; }
			++buttons;
			const bool reachable = button->isVisibleTo(row) || overflowed.contains(const_cast<ShellButton*>(button));
			QVERIFY2(reachable, qPrintable(button->defaultAction()->text() + QStringLiteral(" is cut off")));
		}
		QVERIFY(buttons > 0);
		QVERIFY2(!overflowed.contains(world.toolButton(QStringLiteral("Paint"))), "the Paint tool went into More first");
	}

	//! GUI sweep 050/m0-train-59: the docked note editor was clipped at 1600 x 1000 because the bottom region
	//! kept its fixed 120 px minimum while its tabs, panel header and the editor's toolbar grew with the targets.
	void theDockedNoteEditorIsNotClippedAt1600x1000()
	{
		World world(1600);
		world.shell.resize(1600, 1000);
		QApplication::processEvents();
		const int needed = world.editor->minimumSizeHint().height();
		QVERIFY(needed > 0);
		QVERIFY2(world.editor->height() >= needed,
			qPrintable(QStringLiteral("the note editor is %1 px tall and needs %2").arg(world.editor->height()).arg(needed)));
	}

	//! Dragging the splitter handle down cannot squeeze the docked editor below what its controls need.
	void theBottomRegionCannotBeSqueezedBelowItsEditor()
	{
		World world(1600);
		world.shell.resize(1600, 1000);
		QApplication::processEvents();
		const auto splitters = world.shell.findChildren<QSplitter*>();
		for (QSplitter* splitter : splitters)
		{
			if (splitter->orientation() == Qt::Vertical) { splitter->setSizes({splitter->height() - 100, 100}); }
		}
		QApplication::processEvents();
		const int needed = world.editor->minimumSizeHint().height();
		QVERIFY2(world.editor->height() >= needed,
			qPrintable(QStringLiteral("squeezed: the note editor is %1 px tall and needs %2").arg(world.editor->height()).arg(needed)));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(AccessibleShellSizingTest)
#include "AccessibleShellSizingTest.moc"
