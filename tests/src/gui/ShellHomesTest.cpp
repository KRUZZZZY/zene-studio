/*
 * ShellHomesTest.cpp - design themes 8 and 22 in the 0.5.0 shell: a home for each tool, layouts that behave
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

/*! Theme 8: a side region names its panels as tabs (a tab opens its panel, the hide button closes the region, a
 *  floating panel leaves the tabs, one panel shows no strip); a row of the chrome labels its buttons while they fit,
 *  shows icons only when narrower and moves the rest into More - the least kept last, a user-hidden button never;
 *  the header does the same with its right-hand buttons; the footer's Tools home lists every tool window; and
 *  window.get_state's shell part reports the regions and the footer's fit.
 *  Theme 22: a project's layout puts the personal one aside once and gives it back, also at the next start;
 *  replacing a saved layout asks first and a No changes nothing; a tool window's remembered place is fitted inside
 *  the screen, and a window that is no tool has none. */

#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontMetrics>
#include <QImage>
#include <QPainter>
#include <QJsonArray>
#include <QLayout>
#include <QMdiArea>
#include <QMenu>
#include <QPointer>
#include <QSignalSpy>
#include <QSpacerItem>
#include <QTabBar>
#include <QTemporaryDir>
#include <QToolButton>
#include <QtTest>

#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "LayoutMenu.h"
#include "Shell.h"
#include "ShellChrome.h"
#include "ShellIcons.h"
#include "ShellOverflow.h"
#include "ShellRegionTabs.h"
#include "ShellToolsMenu.h"
#include "Song.h"
#include "SubWindow.h"
#include "ToolWindowMemory.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! A shell with a plain widget mounted in every panel, shown at a desktop size.
struct World
{
	Shell shell;
	QHash<QString, QPointer<QWidget>> content;

	World()
	{
		for (const ShellPanelSpec& spec : ShellLayout::panels())
		{
			auto* w = new QWidget;
			w->setObjectName(QStringLiteral("content_") + spec.id);
			content.insert(spec.id, w);
			shell.mount(spec.id, w);
		}
		shell.resize(1600, 1000);
		shell.show();
	}
};

QJsonObject headerEntry(const ShellHeader* header, const QString& name)
{
	for (const QJsonValue& value : header->buttons())
	{
		if (value.toObject().value(QStringLiteral("name")).toString() == name) { return value.toObject(); }
	}
	return {};
}

//! Evidence for the review: with ZENE_HEADER_MENU_SHOT=<dir> set, the header and its open context menu are
//! saved as one PNG (header above, menu below); without it nothing is written and the test is unchanged.
void saveMenuEvidence(QWidget* header, QWidget* popup, const QString& label)
{
	const QString dir = qEnvironmentVariable("ZENE_HEADER_MENU_SHOT");
	if (dir.isEmpty()) { return; }
	const QImage top = header->grab().toImage();
	const QImage menu = popup->grab().toImage();
	QImage both(qMax(top.width(), menu.width()), top.height() + menu.height() + 4, QImage::Format_ARGB32);
	both.fill(Qt::white);
	QPainter painter(&both);
	painter.drawImage(0, 0, top);
	painter.drawImage(0, top.height() + 4, menu);
	painter.end();
	both.save(dir + QStringLiteral("/header-menu-open.png"));
	QFile note(dir + QStringLiteral("/header-menu-states.txt"));
	if (note.open(QIODevice::WriteOnly | QIODevice::Append)) { note.write(label.toUtf8() + '\n'); }
}

//! The states after the header was destroyed inside the menu's loop (see saveMenuEvidence).
void saveMenuStates(bool menuAliveAfterDelete)
{
	const QString dir = qEnvironmentVariable("ZENE_HEADER_MENU_SHOT");
	if (dir.isEmpty()) { return; }
	QFile note(dir + QStringLiteral("/header-menu-states.txt"));
	if (!note.open(QIODevice::WriteOnly | QIODevice::Append)) { return; }
	note.write(QByteArray("header destroyed inside menu exec; menu alive after delete: ")
		+ (menuAliveAfterDelete ? "yes" : "no") + "\nexec returned, no double free\n");
}

QAction* item(const QMenu* menu, const QString& text)
{
	for (QAction* action : menu->actions())
	{
		if (action->text() == text) { return action; }
	}
	return nullptr;
}

//! The widest gap of @a row's layout: the stretch asks for no width, the gaps addSpacing made ask for theirs.
int widestGap(const QWidget* row)
{
	int widest = 0;
	for (int i = 0; i < row->layout()->count(); ++i)
	{
		if (const QSpacerItem* spacer = row->layout()->itemAt(i)->spacerItem())
		{
			if (spacer->sizeHint().width() > widest) { widest = spacer->sizeHint().width(); }
		}
	}
	return widest;
}

} // namespace

class ShellHomesTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_dir.isValid());
		ConfigManager::inst()->setWorkingDir(m_dir.path());
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		init();  // nothing this run wrote is left for the next one
		LayoutMenu::setQuestion({});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		// Every test starts from the first-run layout, with no personal layout put aside.
		for (const char* key : {"shell.layout", "shell.personal", "shell.layouts", "tools.geometry"})
		{
			ConfigManager::inst()->setValue(QStringLiteral("ui"), QLatin1String(key), QString());
		}
	}

	void theBottomRegionNamesItsPanelsAsTabs()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QVERIFY(tabs != nullptr);
		QVERIFY(tabs->isVisible());
		const QStringList bottom{QStringLiteral("mixer"), QStringLiteral("detail"), QStringLiteral("devices"),
			QStringLiteral("automation"), QStringLiteral("pattern")};
		QCOMPARE(tabs->tabIds(), bottom);
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		QCOMPARE(tabs->bar()->tabText(0), QStringLiteral("Mixer"));
		QVERIFY(!tabs->bar()->accessibleName().isEmpty());
		QCOMPARE(tabs->bar()->focusPolicy(), Qt::TabFocus);
		// The Edit view's main panel is the note editor: it is no tab below itself.
		world.shell.setView(ShellView::Edit);
		QVERIFY(!tabs->tabIds().contains(QStringLiteral("detail")));
		QCOMPARE(tabs->currentId(), world.shell.model().openIn(ShellRegion::Bottom));
	}

	void aTabOpensItsPanelAndTheHideButtonClosesTheRegion()
	{
		World world;
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QVERIFY(tabs->choose(QStringLiteral("mixer")));
		QVERIFY(world.shell.model().isVisible(QStringLiteral("mixer")));
		QVERIFY(world.content.value(QStringLiteral("mixer"))->isVisible());
		QCOMPARE(tabs->currentId(), QStringLiteral("mixer"));
		QVERIFY(!tabs->choose(QStringLiteral("arranger")));  // no tab of its own here
		// A click on a tab is the same choice.
		tabs->bar()->setCurrentIndex(static_cast<int>(tabs->tabIds().indexOf(QStringLiteral("devices"))));
		QVERIFY(world.shell.model().isVisible(QStringLiteral("devices")));
		ShellButton* hide = nullptr;
		for (ShellButton* button : tabs->findChildren<ShellButton*>())
		{
			if (button->accessibleName().startsWith(QStringLiteral("Hide"))) { hide = button; }
		}
		QVERIFY(hide != nullptr);
		hide->click();
		QVERIFY(!world.shell.model().isVisible(QStringLiteral("devices")));
		QVERIFY(!world.shell.findChild<QWidget*>(QStringLiteral("shellBottom"))->isVisible());
	}

	void aMouseClickOnATabOpensItsPanel()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QVERIFY(tabs->isVisible());
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));  // a fresh shell: the Note Editor is open
		for (const QString& id : {QStringLiteral("mixer"), QStringLiteral("devices"), QStringLiteral("detail")})
		{
			const int index = static_cast<int>(tabs->tabIds().indexOf(id));
			QVERIFY(index >= 0);
			QTest::mouseClick(tabs->bar(), Qt::LeftButton, Qt::NoModifier, tabs->bar()->tabRect(index).center());
			QVERIFY2(world.shell.model().isVisible(id), qPrintable(id));
			QVERIFY2(world.content.value(id)->isVisible(), qPrintable(id));
			QCOMPARE(tabs->currentId(), id);
		}
	}

	//! gui-1105-main-automation: a real mouse click on the Automation tab, from a fresh layout with the Note
	//! Editor open below, opens Automation in its place - also after the Inspector has gone to a window of its
	//! own and the tabs have moved (the sweep's click had landed on that floating window, not on the tab).
	void aMouseClickOnTheAutomationTabOpensIt()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		const QString automation = QStringLiteral("automation");
		const QString detail = QStringLiteral("detail");
		auto clickTab = [&](const QString& id) {
			const QRect rect = tabs->bar()->tabRect(static_cast<int>(tabs->tabIds().indexOf(id)));
			QVERIFY(rect.isValid());
			QTest::mouseClick(tabs->bar(), Qt::LeftButton, Qt::NoModifier, rect.center());
		};
		QCOMPARE(tabs->currentId(), detail);
		clickTab(automation);
		QVERIFY(world.shell.model().isVisible(automation));
		QVERIFY(!world.shell.model().isVisible(detail));
		QVERIFY(world.content.value(automation)->isVisible());
		QCOMPARE(tabs->currentId(), automation);

		clickTab(detail);
		QCOMPARE(tabs->currentId(), detail);
		QVERIFY(world.shell.detachPanel(QStringLiteral("inspector")));
		clickTab(automation);
		QVERIFY(world.shell.model().isVisible(automation));
		QCOMPARE(tabs->currentId(), automation);
		QVERIFY(world.shell.attachPanel(QStringLiteral("inspector")));
	}


	void aMouseClickOnATabOpensItsPanelWithTheInspectorFloating()
	{
		// gui-1105: the GUI sweep clicked "Pattern Editor" where the Inspector it had popped out was lying over the
		// strip. The click itself, delivered to the tab, opens the panel - also with the left region emptied.
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		QVERIFY(world.shell.detachPanel(QStringLiteral("inspector")));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		QTabBar* bar = tabs->bar();
		const int index = static_cast<int>(tabs->tabIds().indexOf(QStringLiteral("pattern")));
		QVERIFY(index >= 0);
		QVERIFY(bar->rect().contains(bar->tabRect(index)));  // the whole tab is on the bar, none scrolled away
		QTest::mouseClick(bar, Qt::LeftButton, {}, bar->tabRect(index).center());
		QVERIFY(world.shell.model().isVisible(QStringLiteral("pattern")));
		QVERIFY(world.content.value(QStringLiteral("pattern"))->isVisible());
		QCOMPARE(tabs->currentId(), QStringLiteral("pattern"));
		QVERIFY(world.shell.attachPanel(QStringLiteral("inspector")));
	}

	//! gui-1106: on a fresh layout the Note Editor is the bottom region's open panel; Hide closes the region with
	//! no tab chosen first, and the footer switch that reopens it stays.
	void theHideButtonClosesAFreshNoteEditorRegion()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QCOMPARE(world.shell.model().openIn(ShellRegion::Bottom), QStringLiteral("detail"));
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		ShellButton* hide = nullptr;
		for (ShellButton* button : tabs->findChildren<ShellButton*>())
		{
			if (button->accessibleName() == QStringLiteral("Hide the bottom panels")) { hide = button; }
		}
		QVERIFY(hide != nullptr);
		QVERIFY(hide->isVisible());
		QTest::mouseClick(hide, Qt::LeftButton);
		QVERIFY(!world.shell.model().isVisible(QStringLiteral("detail")));
		QVERIFY(world.shell.model().openIn(ShellRegion::Bottom).isEmpty());
		QVERIFY(!world.shell.findChild<QWidget*>(QStringLiteral("shellBottom"))->isVisible());
		QAction* footerSwitch = world.shell.panelAction(QStringLiteral("detail"));
		QVERIFY(footerSwitch != nullptr);
		QVERIFY(footerSwitch->isEnabled());
		QVERIFY(!footerSwitch->isChecked());
		// The footer switch's window.toggle lands in Shell::togglePanel (no MainWindow here to dispatch to).
		QVERIFY(world.shell.togglePanel(QStringLiteral("detail")));
		QVERIFY(world.shell.model().isVisible(QStringLiteral("detail")));
		QVERIFY(footerSwitch->isChecked());
	}

	//! A real left-click on the Pattern Editor tab's own rectangle opens its panel (finding gui-1106-main-pattern-editor:
	//! the sweep's click had landed outside the strip, not on the tab).
	void aMouseClickOnThePatternEditorTabOpensIt()
	{
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		const int index = static_cast<int>(tabs->tabIds().indexOf(QStringLiteral("pattern")));
		QVERIFY(index >= 0);
		QCOMPARE(tabs->bar()->tabText(index), QStringLiteral("Pattern Editor"));
		QTest::mouseClick(tabs->bar(), Qt::LeftButton, Qt::NoModifier, tabs->bar()->tabRect(index).center());
		QVERIFY(world.shell.model().isVisible(QStringLiteral("pattern")));
		QVERIFY(world.content.value(QStringLiteral("pattern"))->isVisible());
		QCOMPARE(tabs->currentId(), QStringLiteral("pattern"));
		QCOMPARE(world.shell.model().openIn(ShellRegion::Bottom), QStringLiteral("pattern"));
	}

	void aRegionWithOnePanelShowsNoTabs()
	{
		World world;
		for (ShellRegion region : {ShellRegion::Left, ShellRegion::Right})
		{
			ShellRegionTabs* tabs = world.shell.regionTabs(region);
			QVERIFY(tabs != nullptr);
			QCOMPARE(tabs->tabIds().size(), 1);
			QVERIFY(!tabs->isVisible());
		}
		QVERIFY(world.shell.regionTabs(ShellRegion::Center) == nullptr);
	}

	void aFloatingPanelLeavesTheTabs()
	{
		World world;
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QVERIFY(world.shell.detachPanel(QStringLiteral("devices")));
		QVERIFY(!tabs->tabIds().contains(QStringLiteral("devices")));
		QVERIFY(world.shell.attachPanel(QStringLiteral("devices")));
		QVERIFY(tabs->tabIds().contains(QStringLiteral("devices")));
	}

	void aMouseClickOnATabOpensItsPanelAfterTheSidePanelsPopOut()
	{
		// gui-1105-main-devices: the sweep popped out the Browser and the Inspector, then clicked the bottom tabs.
		// The tabs move left with the empty left region and still open their panel on a real click.
		World world;
		QVERIFY(QTest::qWaitForWindowExposed(&world.shell));
		ShellRegionTabs* tabs = world.shell.regionTabs(ShellRegion::Bottom);
		QTabBar* bar = tabs->bar();
		const auto devicesRect = [&] {
			return bar->tabRect(static_cast<int>(tabs->tabIds().indexOf(QStringLiteral("devices"))));
		};
		const int docked = bar->mapTo(&world.shell, devicesRect().center()).x();
		QVERIFY(world.shell.detachPanel(QStringLiteral("browser")));
		QVERIFY(world.shell.detachPanel(QStringLiteral("inspector")));
		QCoreApplication::processEvents();
		QVERIFY(bar->mapTo(&world.shell, devicesRect().center()).x() < docked);  // where the sweep's click went
		QCOMPARE(tabs->currentId(), QStringLiteral("detail"));
		QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, devicesRect().center());
		QCOMPARE(tabs->currentId(), QStringLiteral("devices"));
		QVERIFY(world.shell.model().isVisible(QStringLiteral("devices")));
		QVERIFY(world.content.value(QStringLiteral("devices"))->isVisible());
		QVERIFY(!world.shell.model().isVisible(QStringLiteral("detail")));
		QVERIFY(world.shell.attachPanel(QStringLiteral("inspector")));
		QVERIFY(world.shell.attachPanel(QStringLiteral("browser")));
	}

	void aRowLabelsThenCompactsThenOverflows()
	{
		QWidget host;  // no layout: the test sets the row's width itself
		auto* row = new ShellOverflowRow(QStringLiteral("More"), &host);
		QList<ShellButton*> buttons;
		for (int i = 0; i < 6; ++i)
		{
			auto* button = new ShellButton;
			button->setIcon(shellicons::icon(QStringLiteral("mixer")));
			button->setText(QStringLiteral("Panel number %1").arg(i));
			row->addButton(button, i == 0 ? 1 : 0);
			buttons << button;
		}
		host.show();
		row->resize(2000, 32);
		QCOMPARE(row->fitting(), shelloverflow::Fit::Labelled);
		QCOMPARE(buttons.first()->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
		QVERIFY(!row->moreButton()->isVisible());
		const int labelled = row->layout()->sizeHint().width();
		row->resize(labelled - 1, 32);
		QCOMPARE(row->fitting(), shelloverflow::Fit::Compact);
		QCOMPARE(buttons.first()->toolButtonStyle(), Qt::ToolButtonIconOnly);
		// Narrowing step by step: the last button goes into More first, the one kept longest last. More lists its
		// buttons in row order, and one step can move two (the step that first shows More pays for More's own
		// width), so each step is read from its end: within a step the later button went first.
		QList<QToolButton*> order;
		for (int width = labelled; width > 0; width -= 3)
		{
			row->resize(width, 32);
			const QList<QToolButton*> overflowed = row->moreButton()->overflowed();
			for (auto gone = overflowed.crbegin(); gone != overflowed.crend(); ++gone)
			{
				if (!order.contains(*gone)) { order.append(*gone); }
			}
		}
		QCOMPARE(row->fitting(), shelloverflow::Fit::Overflowing);
		QVERIFY(row->moreButton()->isVisible());
		QCOMPARE(order.size(), buttons.size());
		QCOMPARE(order.first(), static_cast<QToolButton*>(buttons.last()));
		QCOMPARE(order.last(), static_cast<QToolButton*>(buttons.first()));
		// A button the user hid stays hidden, and More does not offer it.
		buttons.at(2)->setProperty(shelloverflow::userHiddenProperty(), true);
		row->resize(2000, 32);
		QCOMPARE(row->fitting(), shelloverflow::Fit::Labelled);
		QVERIFY(!buttons.at(2)->isVisible());
		QVERIFY(row->moreButton()->overflowed().isEmpty());
	}

	//! new-p16-225: a gap a row adds with addSpacing() is decoration. A row narrower than its gaps plus More gives
	//! the gaps up, so the More button - and with it every control it holds, one click away - keeps its room on the
	//! row instead of being squeezed by a leftover gap.
	void aGapGivesWayBeforeMoreIsClipped()
	{
		QWidget host;  // no layout: the test sets the row's width itself
		auto* row = new ShellOverflowRow(QStringLiteral("More"), &host);
		QList<ShellButton*> buttons;
		for (const char* name : {"Panel", "Tool"})
		{
			auto* button = new ShellButton;
			button->setIcon(shellicons::icon(QStringLiteral("mixer")));
			button->setText(QString::fromLatin1(name));
			row->addButton(button);
			buttons << button;
		}
		row->addSpacing(120);  // the footer and the note editor's toolbar group their buttons this way
		host.show();
		const auto moreKeepsItsRoom = [row] {
			const QRect placed = row->moreButton()->geometry();
			const int wanted = row->moreButton()->sizeHint().width();
			QVERIFY2(row->rect().contains(placed) && placed.width() >= wanted,
				qPrintable(QStringLiteral("More is %1x%2 at %3,%4 on a %5 px row (its own width %6, widest gap %7)")
					.arg(placed.width()).arg(placed.height()).arg(placed.x()).arg(placed.y())
					.arg(row->width()).arg(wanted).arg(widestGap(row))));
		};
		const auto everythingIsInMore = [row, &buttons] {
			for (const ShellButton* button : buttons)
			{
				QVERIFY2(row->moreButton()->overflowed().contains(const_cast<ShellButton*>(button)),
					qPrintable(QStringLiteral("%1 is neither on the row nor in More").arg(button->text())));
			}
		};
		const auto everyButtonKeepsItsRoom = [&buttons] {
			for (const ShellButton* button : buttons)
			{
				QVERIFY2(button->isVisible() && button->width() >= button->sizeHint().width(),
					qPrintable(QStringLiteral("%1 is %2 px wide of the %3 it asks for")
						.arg(button->text()).arg(button->width()).arg(button->sizeHint().width())));
			}
		};
		// Wide: the gap separates the groups and More is not needed.
		row->resize(1000, 32);
		row->layout()->activate();
		QCOMPARE(row->fitting(), shelloverflow::Fit::Labelled);
		QVERIFY(!row->moreButton()->isVisible());
		QCOMPARE(widestGap(row), 120);
		// The finding's width, the More button's own minimum: both controls are in More, and the gap no longer
		// squeezes More into half the room it needs.
		row->resize(row->moreButton()->sizeHint().width(), 32);
		row->layout()->activate();
		QCOMPARE(row->fitting(), shelloverflow::Fit::Overflowing);
		QVERIFY(row->moreButton()->isVisible());
		everythingIsInMore();
		moreKeepsItsRoom();
		// 40 px more than More alone: the gap gives way, so both controls stay on the row at full size instead of
		// going into More behind a squeezed More button.
		row->resize(row->moreButton()->sizeHint().width() + 40, 32);
		row->layout()->activate();
		QCOMPARE(row->fitting(), shelloverflow::Fit::Compact);
		QVERIFY(!row->moreButton()->isVisible());
		everyButtonKeepsItsRoom();
		// Widened again, the gap is back and More is gone.
		row->resize(1000, 32);
		row->layout()->activate();
		QCOMPARE(row->fitting(), shelloverflow::Fit::Labelled);
		QVERIFY(!row->moreButton()->isVisible());
		QCOMPARE(widestGap(row), 120);
		// Narrower than More itself there is nothing left to give up, and the controls are in More, not lost.
		row->resize(4, 32);
		row->layout()->activate();
		QCOMPARE(row->fitting(), shelloverflow::Fit::Overflowing);
		QVERIFY(row->moreButton()->isVisible());
		everythingIsInMore();
	}

	void aLabelPreservesAnEscapedAmpersand()
	{
		ShellButton button;
		button.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button.setText(QStringLiteral("Rock && Roll"));
		const QFontMetrics fm(tokens::font(tokens::TextRole::Small));
		const int expected = button.iconSize().width() + tokens::space::xs +
			fm.horizontalAdvance(QStringLiteral("Rock & Roll")) + 2 * tokens::space::md;
		QCOMPARE(button.sizeHint().width(), expected);
	}

	void theFooterHasAToolsHomeForEveryToolWindow()
	{
		World world;
		auto* tools = world.shell.findChild<ShellButton*>(QStringLiteral("footerTools"));
		QVERIFY(tools != nullptr);
		QVERIFY(!tools->accessibleName().isEmpty());
		QVERIFY(tools->menu() != nullptr);
		emit tools->menu()->aboutToShow();
		QStringList commands;
		int toggles = 0;
		for (const QAction* action : tools->menu()->actions())
		{
			if (action->isSeparator()) { continue; }
			commands << action->property("controlCommand").toString();
			toggles += action->isCheckable() ? 1 : 0;
		}
		QCOMPARE(commands.size(), shelltools::tools().size());
		QVERIFY(commands.contains(QStringLiteral("window.undo_history")));
		QVERIFY(commands.contains(QStringLiteral("window.tempo_map")));
		QCOMPARE(toggles, 4);  // the four window.toggle windows: controller rack, notes, microtuner, classic piano roll
		QCOMPARE(shelltools::state().size(), shelltools::tools().size());
	}

	void aNarrowHeaderPutsItsRightButtonsInMore()
	{
		World world;
		ShellHeader* header = world.shell.header();
		const qsizetype listed = header->buttons().size();
		header->strip()->resize(40, header->strip()->height());
		header->refit();
		QVERIFY(header->moreButton()->isVisible());
		const QJsonObject tools = headerEntry(header, QStringLiteral("project_tools"));
		QVERIFY(tools.value(QStringLiteral("overflowed")).toBool());
		QVERIFY(tools.value(QStringLiteral("visible")).toBool());  // the user still shows it: it is in More
		QCOMPARE(header->buttons().size(), listed);  // More is not one of the header's buttons
		header->strip()->resize(4000, header->strip()->height());
		header->refit();
		QVERIFY(!header->moreButton()->isVisible());
		QVERIFY(!headerEntry(header, QStringLiteral("project_tools")).value(QStringLiteral("overflowed")).toBool());
	}

	void destroyingTheHeaderWhileItsMenuIsOpenDoesNotDeleteTheMenuTwice()
	{
		auto* header = new ShellHeader;
		header->resize(600, 40);
		header->show();
		bool sawMenu = false;
		bool menuAliveAfterDelete = false;
		QTimer::singleShot(0, [&] {  // runs inside the menu's nested event loop
			QPointer<QWidget> popup = QApplication::activePopupWidget();
			sawMenu = !popup.isNull();
			if (!sawMenu) { return; }
			saveMenuEvidence(header, popup, QStringLiteral("menu open, header alive"));
			delete header;  // the menu may go with it; the event handler must not destroy it a second time
			menuAliveAfterDelete = !popup.isNull();
			if (!popup.isNull()) { popup->close(); }
		});
		QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(10, 10), header->mapToGlobal(QPoint(10, 10)));
		QApplication::sendEvent(header, &event);
		QVERIFY(sawMenu);  // reaching here at all: the old code aborted with a double free
		saveMenuStates(menuAliveAfterDelete);
	}

	void theStateReportsTheRegionsAndTheFooterFit()
	{
		World world;
		const QJsonObject state = world.shell.state();
		const QJsonObject bottom = state.value(QStringLiteral("regions")).toObject().value(QStringLiteral("bottom")).toObject();
		QCOMPARE(bottom.value(QStringLiteral("open")).toString(), QStringLiteral("detail"));
		QVERIFY(bottom.value(QStringLiteral("tabs")).toArray().contains(QStringLiteral("mixer")));
		const QStringList fits{QStringLiteral("labelled"), QStringLiteral("compact"), QStringLiteral("overflowing")};
		QVERIFY(fits.contains(state.value(QStringLiteral("footer")).toString()));
	}

	void aProjectLayoutPutsThePersonalOneAsideOnce()
	{
		World world;
		world.shell.restoreConfiguredLayout();
		world.shell.setView(ShellView::Mix);  // the user's own layout
		QVERIFY(!Shell::personalAside());
		world.shell.setPersonalAside();
		world.shell.setView(ShellView::Edit);  // a project's layout on screen
		world.shell.setPersonalAside();        // a second project's: the user's stays aside
		QVERIFY(Shell::personalAside());
		QVERIFY(world.shell.restorePersonal());
		QCOMPARE(world.shell.model().view(), ShellView::Mix);
		QVERIFY(!Shell::personalAside());
		QVERIFY(!world.shell.restorePersonal());  // nothing aside: nothing changes
		QCOMPARE(world.shell.model().view(), ShellView::Mix);
	}

	void aMalformedPersonalLayoutRemainsAvailableForRecovery()
	{
		World world;
		const QString malformed = QStringLiteral("{\"view\":");
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.personal"), malformed);
		world.shell.setView(ShellView::Edit);

		QVERIFY(Shell::personalAside());
		QVERIFY(!world.shell.restorePersonal());
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("shell.personal")), malformed);
		QCOMPARE(world.shell.model().view(), ShellView::Edit);
	}

	void theNextStartPrefersThePersonalLayout()
	{
		{
			World world;
			world.shell.restoreConfiguredLayout();
			world.shell.setView(ShellView::Mix);
			world.shell.setPersonalAside();
			world.shell.setView(ShellView::Edit);  // persisted as the layout on screen
		}
		World again;
		again.shell.restoreConfiguredLayout();
		QCOMPARE(again.shell.model().view(), ShellView::Mix);
		QVERIFY(!Shell::personalAside());
	}

	void replacingASavedLayoutAsksFirst()
	{
		const QString layouts = QStringLiteral("{\"layouts\":{\"mine\":{\"view\":\"mix\"}}}");
		ConfigManager::inst()->setValue(QStringLiteral("ui"), QStringLiteral("shell.layouts"), layouts);
		QString asked;
		LayoutMenu::setQuestion([&asked](const QString& question) {
			asked = question;
			return false;
		});
		QMenu menu;
		LayoutMenu::populate(&menu);
		QAction* replace = item(&menu, QStringLiteral("Replace"));
		QVERIFY(replace != nullptr && replace->menu() != nullptr);
		QAction* mine = item(replace->menu(), QStringLiteral("mine"));
		QVERIFY(mine != nullptr);
		QCOMPARE(mine->property("controlCommand").toString(), QStringLiteral("window.layout_save"));
		mine->trigger();
		QVERIFY2(asked.contains(QStringLiteral("mine")), qPrintable(asked));
		// The answer was No: the saved layout is as it was.
		QCOMPARE(ConfigManager::inst()->value(QStringLiteral("ui"), QStringLiteral("shell.layouts")), layouts);
		// The menu says what a layout keeps and what it does not, and whose layouts these are.
		bool limits = false;
		for (const QAction* action : menu.actions())
		{
			limits = limits || (!action->isEnabled() && action->text().contains(QStringLiteral("not the zoom")));
		}
		QVERIFY(limits);
		LayoutMenu::setQuestion({});
	}

	void aToolWindowIsFittedIntoItsScreen()
	{
		const QRect area(0, 0, 1000, 800);
		QCOMPARE(toolwindows::fitted(QRect(100, 100, 300, 200), area), QRect(100, 100, 300, 200));
		QCOMPARE(toolwindows::fitted(QRect(5000, 5000, 300, 200), area), QRect(700, 600, 300, 200));
		QCOMPARE(toolwindows::fitted(QRect(-50, -50, 2000, 2000), area), area);
		QCOMPARE(toolwindows::fitted(QRect(10, 10, 30, 20), QRect()), QRect(10, 10, 30, 20));
		// A window that is no tool has no remembered place and is never placed from one.
		QWidget other;
		QVERIFY(toolwindows::keyOf(nullptr).isEmpty());
		QVERIFY(toolwindows::keyOf(&other).isEmpty());
		QVERIFY(!toolwindows::placeRemembered(&other));
		toolwindows::remember(&other);
		other.show();
		other.move(40, 40);
		QVERIFY(toolwindows::remembered().isEmpty());
	}

	//! The inherited SubWindow's float path asks the memory first: a window that is no tool still floats as before,
	//! centred, and nothing starts remembering it.
	void aWindowThatIsNoToolFloatsAsBefore()
	{
		const bool before = SubWindow::floatsOutsideWorkspace();
		SubWindow::setFloatOutsideWorkspace(true);
		QMdiArea area;
		area.resize(800, 600);
		area.show();
		auto* content = new QWidget;
		content->resize(300, 200);
		auto* window = new SubWindow(area.viewport());
		window->setWidget(content);
		area.addSubWindow(window);
		window->show();
		QVERIFY(content->isWindow());
		QVERIFY(content->findChild<QObject*>(QStringLiteral("zeneToolGeometry"), Qt::FindDirectChildrenOnly) == nullptr);
		QVERIFY(toolwindows::remembered().isEmpty());
		SubWindow::setFloatOutsideWorkspace(before);
	}

	//! new-p9-421: the header's Record button follows a recording switch that happens while playback
	//! stays on. Song::record() (the song editor's Record action, SongEditorWindow::record) sets the
	//! recording flag and latches it for the next Play without emitting playbackStateChanged, so a
	//! header synced only on that signal kept its old unchecked state for the rest of the run.
	void theRecordButtonFollowsRecordingWhilePlaying()
	{
		World world;
		Song* song = Engine::getSong();
		QVERIFY(song != nullptr);
		auto* record = world.shell.findChild<QToolButton*>(QStringLiteral("header_record"));
		auto* play = world.shell.findChild<QToolButton*>(QStringLiteral("header_play"));
		QVERIFY(record != nullptr && play != nullptr);

		song->stop();
		song->playSong();
		QVERIFY(song->isPlaying());
		QVERIFY(!song->isRecording());
		QVERIFY(play->isChecked());
		QVERIFY(!record->isChecked());

		QSignalSpy playbackSpy(song, &Song::playbackStateChanged);
		song->record();
		QCOMPARE(playbackSpy.count(), 0);  // playback itself did not change
		QVERIFY(song->isRecording());
		QVERIFY(record->isChecked());  // the regression: stale without a recording notification

		// Evidence capture (new-p9-421): with QWEN_CAPTURE_DIR set, render the shell in exactly
		// this state - playing, recording switched on mid-run, Record checked. window.screenshot
		// needs a MainWindow this manual shell lacks, so its failure falls back to the shell's
		// own grab(), the mechanism recorded in the log (the socket has no widget-click verb).
		const QString captureDir = qEnvironmentVariable("QWEN_CAPTURE_DIR");
		if (!captureDir.isEmpty())
		{
			QVERIFY(QDir().mkpath(captureDir));
			const QString path = captureDir + QStringLiteral("/record-button-recording.png");
			QCoreApplication::processEvents();
			const ControlResult taken = ControlRegistry::instance()->invoke(QStringLiteral("window.screenshot"),
				{{QStringLiteral("path"), path}, {QStringLiteral("window"), QStringLiteral("main")}});
			const bool saved = taken.ok || world.shell.grab().save(path, "PNG");
			qInfo().noquote() << "captured" << path << "window.screenshot ok:" << taken.ok;
			QVERIFY2(saved, qPrintable(path));
		}

		song->stop();
		QVERIFY(!song->isPlaying());
		QVERIFY(!play->isChecked());
		QVERIFY(!record->isChecked());
	}

private:
	QTemporaryDir m_dir;
};

int main(int argc, char** argv)
{
	if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")
		&& qEnvironmentVariableIsEmpty("DISPLAY")
		&& qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
	{
		qputenv("QT_QPA_PLATFORM", "offscreen");
	}
	QApplication app(argc, argv);
	ShellHomesTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "ShellHomesTest.moc"
