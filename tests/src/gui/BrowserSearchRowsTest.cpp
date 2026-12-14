/*
 * BrowserSearchRowsTest.cpp - gui-1129: the Browser Search view's rows in a narrow panel
 *
 * The search field, the kind, source, category, tempo and key filters, the metadata
 * toggle and the action buttons are laid out in rows. The Browser panel is a side
 * column - 280 px at the shell's default, 220 px at its floor - so a row that cannot
 * wrap is wider than its panel and every control past the right edge is clipped away,
 * where nobody can reach it. This test builds the real view at those widths and checks
 * that each control a person clicks lies whole inside the view, at its own minimum size,
 * uncovered; that the metadata toggle is on a row of its own; and that a wide panel still
 * keeps the filters on the search field's line with the field taking the spare width.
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

#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QScrollArea>
#include <QCoreApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>

#include "BrowserSearchView.h"
#include "ControlRegistry.h"
#include "DesignTokens.h"
#include "Engine.h"
#include "GuiTestApplication.h"
#include "SideBarWidget.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

//! The side column's width at the shell's floor (Shell.cpp sets the right host's minimum to 220).
constexpr int PanelFloor = 220;
//! Tall enough that the rows have room however many they need.
constexpr int PanelHeight = 900;
//! Shorter than the wrapped rows need at the floor width, with the results list below them.
constexpr int ShortPanelHeight = 500;
//! The least the results list may be left: its header and a few rows.
constexpr int MinResultsHeight = 60;

QString rectText(const QRect& rect)
{
	return QStringLiteral("(%1,%2 %3x%4)").arg(rect.x()).arg(rect.y()).arg(rect.width()).arg(rect.height());
}

QString nameOf(const QWidget* control)
{
	if (!control->objectName().isEmpty()) { return control->objectName(); }
	if (!control->accessibleName().isEmpty()) { return control->accessibleName(); }
	return QString::fromLatin1(control->metaObject()->className());
}

//! The widget the view's rows live in (SideBarWidget's contents, which fills a chromeless view).
QWidget* contentOf(BrowserSearchView& view)
{
	auto* field = view.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
	return field != nullptr ? field->parentWidget() : nullptr;
}

//! Every control a person clicks in the rows: the field, the filters, the tempo/key facets and the buttons.
QList<QWidget*> rowControls(BrowserSearchView& view, QWidget* content)
{
	QList<QWidget*> controls;
	for (const char* name : {"browserSearch", "browserSearchKind", "browserSearchRoot", "browserSearchIndexed",
			"browserSearchMetadata", "browserSearchTempoMin", "browserSearchTempoMax", "browserSearchKey"})
	{
		if (QWidget* found = view.findChild<QWidget*>(QLatin1String(name))) { controls.append(found); }
	}
	controls.append(view.categoryFilter());
	for (QPushButton* action : view.findChildren<QPushButton*>())
	{
		if (content->isAncestorOf(action)) { controls.append(action); }
	}
	return controls;
}

//! The view laid out at @a width as the Browser panel holds it: chromeless, so its contents fill it.
void layOutAt(BrowserSearchView& view, QWidget* content, int width)
{
	view.resize(width, PanelHeight);
	view.show();
	content->layout()->activate();
	QCoreApplication::processEvents();
}

//! @a control lies whole inside @a content, at least its minimum size, and nothing covers it.
bool liesWhole(QWidget* content, QWidget* control, QString& why)
{
	const QRect at(control->mapTo(content, QPoint(0, 0)), control->size());
	if (!content->rect().contains(at))
	{
		why = QStringLiteral("%1 is clipped: %2 lies outside the %3 px view's %4")
			.arg(nameOf(control), rectText(at)).arg(content->width()).arg(rectText(content->rect()));
		return false;
	}
	const QSize whole = control->minimumSizeHint();
	if (at.width() < whole.width() || at.height() < whole.height())
	{
		why = QStringLiteral("%1 is crushed: %2x%3 for a %4x%5 minimum").arg(nameOf(control))
			.arg(at.width()).arg(at.height()).arg(whole.width()).arg(whole.height());
		return false;
	}
	QWidget* hit = content->childAt(at.center());
	if (hit != control && !control->isAncestorOf(hit))
	{
		why = QStringLiteral("%1 is covered at %2 by %3").arg(nameOf(control)).arg(at.center().y())
			.arg(hit != nullptr ? nameOf(hit) : QStringLiteral("nothing"));
		return false;
	}
	return true;
}

//! The part of @a control a person can see, in @a content's coordinates: its rectangle cut to the
//! viewport of the scroll area it sits in (the filter rows scroll in a short pane).
QRect visibleRect(QWidget* content, QWidget* control)
{
	QRect shown(control->mapTo(content, QPoint(0, 0)), control->size());
	for (auto* area : content->findChildren<QScrollArea*>())
	{
		if (!area->isAncestorOf(control)) { continue; }
		shown &= QRect(area->viewport()->mapTo(content, QPoint(0, 0)), area->viewport()->size());
	}
	return shown;
}

//! No two of @a controls share a visible pixel (a control and its own child may).
bool noneOverlap(QWidget* content, const QList<QWidget*>& controls, QString& why)
{
	for (int a = 0; a < controls.size(); ++a)
	{
		for (int b = a + 1; b < controls.size(); ++b)
		{
			const QRect first = visibleRect(content, controls.at(a));
			const QRect second = visibleRect(content, controls.at(b));
			if (!first.intersects(second)) { continue; }
			why = QStringLiteral("%1 %2 overlaps %3 %4").arg(nameOf(controls.at(a)), rectText(first),
				nameOf(controls.at(b)), rectText(second));
			return false;
		}
	}
	return true;
}

//! The results list is on screen in @a view with room for a few rows, and the filter rows scroll to each control whole.
bool resultsAndRowsReachable(BrowserSearchView& view, QWidget* content, QString& why)
{
	const QRect shown = visibleRect(content, view.results());
	if (!view.results()->isVisibleTo(content) || shown.height() < MinResultsHeight)
	{
		why = QStringLiteral("the results list is %1 px high in %2: off the pane").arg(shown.height()).arg(rectText(content->rect()));
		return false;
	}
	for (auto* area : content->findChildren<QScrollArea*>())
	{
		for (QWidget* control : rowControls(view, content))
		{
			if (!area->isAncestorOf(control)) { continue; }
			area->ensureWidgetVisible(control, 0, 0);
			const QRect at = visibleRect(content, control);
			if (at.size() != control->size())
			{
				why = QStringLiteral("%1 cannot be scrolled whole into view (%2 of %3x%4)").arg(nameOf(control), rectText(at))
					.arg(control->width()).arg(control->height());
				return false;
			}
		}
	}
	return true;
}

//! The filters under the search field: kind, source, category and the two toggles.
QList<QWidget*> topFilters(BrowserSearchView& view)
{
	return {view.findChild<QComboBox*>(QStringLiteral("browserSearchKind")),
		view.findChild<QComboBox*>(QStringLiteral("browserSearchRoot")), view.categoryFilter(),
		view.findChild<QCheckBox*>(QStringLiteral("browserSearchIndexed")),
		view.findChild<QCheckBox*>(QStringLiteral("browserSearchMetadata"))};
}

//! The centre line the filters share while they fit on one row (-1 when the view has none).
int filtersLine(QWidget* content, BrowserSearchView& view)
{
	for (QWidget* filter : topFilters(view))
	{
		if (filter != nullptr) { return filter->mapTo(content, filter->rect().center()).y(); }
	}
	return -1;
}

//! A SideBarWidget whose resize handler, like any subclass's, never forwards to the base and
//! would dereference its event: it only counts the calls that arrive with no event at all.
class ResizeProbe : public SideBarWidget
{
public:
	ResizeProbe() : SideBarWidget(QStringLiteral("Probe"), QPixmap(), nullptr) {}
	QWidget* contents() { return contentParent(); }
	int nullEvents = 0;

protected:
	void resizeEvent(QResizeEvent* event) override
	{
		if (event == nullptr) { ++nullEvents; }
	}
};

} // namespace

class BrowserSearchRowsTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY2(m_home.isValid(), "no temporary home for the GUI browser");
		qputenv("ZENE_BROWSER_INDEX", m_home.filePath(QStringLiteral("index.json")).toLocal8Bit());
		qputenv("ZENE_BROWSER_COLLECTIONS", m_home.filePath(QStringLiteral("collections.json")).toLocal8Bit());
		guitest::startGui(m_home);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		qunsetenv("ZENE_BROWSER_INDEX");
		qunsetenv("ZENE_BROWSER_COLLECTIONS");
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! In the Browser panel's own column (and at the shell's floor) every search control is
	//! reachable: the rows wrap instead of running past the view's right edge.
	void aNarrowPanelShowsEverySearchControl()
	{
		BrowserSearchView view(nullptr);
		view.setChromeless(true);  // as BrowserPanel::addSource holds it
		QWidget* content = contentOf(view);
		QVERIFY2(content != nullptr, "the view has no search field");
		for (const int width : {tokens::size::browserWidth, PanelFloor})
		{
			layOutAt(view, content, width);
			QCOMPARE(view.width(), width);
			const QList<QWidget*> controls = rowControls(view, content);
			QVERIFY2(controls.size() >= 15, qPrintable(QStringLiteral("only %1 controls are visible").arg(controls.size())));
			for (QWidget* control : controls)
			{
				QString why;
				QVERIFY2(liesWhole(content, control, why), qPrintable(QStringLiteral("%1-wide panel: %2").arg(width).arg(why)));
			}
			// Wrapped: the metadata toggle no longer shares the search field's line.
			auto* field = view.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
			auto* metadata = view.findChild<QCheckBox*>(QStringLiteral("browserSearchMetadata"));
			QVERIFY(field != nullptr && metadata != nullptr);
			QVERIFY2(metadata->mapTo(content, QPoint(0, 0)).y() > field->mapTo(content, QPoint(0, 0)).y(),
				qPrintable(QStringLiteral("%1-wide panel: 'Search file metadata' stays on the field's line").arg(width)));
		}
	}

	//! The control the sweep flagged takes a click at its own place in a narrow panel: it is
	//! where its own row puts it, nothing covers it, and the press reaches it.
	void theMetadataToggleTakesAClickInANarrowPanel()
	{
		BrowserSearchView view(nullptr);
		view.setChromeless(true);
		QWidget* content = contentOf(view);
		QVERIFY(content != nullptr);
		layOutAt(view, content, tokens::size::browserWidth);
		auto* metadata = view.findChild<QCheckBox*>(QStringLiteral("browserSearchMetadata"));
		QVERIFY(metadata != nullptr);
		QVERIFY(metadata->isVisibleTo(content));
		QString why;
		QVERIFY2(liesWhole(content, metadata, why), qPrintable(why));
		QTest::mouseClick(metadata, Qt::LeftButton);
		QVERIFY2(metadata->isChecked(), "'Search file metadata' did not take the click at its place in a 280 px panel");
		QTest::mouseClick(metadata, Qt::LeftButton);
		QVERIFY(!metadata->isChecked());
	}

	//! gui-1201: in a short panel the wrapped rows keep every row of their height (the parent may
	//! not squeeze them, or the buttons draw over the labels under them) AND the results list stays
	//! on the pane: what does not fit scrolls, it is not pushed off the bottom.
	void aShortNarrowPanelKeepsTheRowsWholeAndTheResultsReachable()
	{
		BrowserSearchView view(nullptr);
		view.setChromeless(true);
		QWidget* content = contentOf(view);
		QVERIFY(content != nullptr);
		view.resize(PanelFloor, ShortPanelHeight);
		view.show();
		content->layout()->activate();
		QCoreApplication::processEvents();
		QList<QWidget*> shown = rowControls(view, content);
		for (QLabel* label : content->findChildren<QLabel*>())
		{
			if (label->isVisibleTo(content) && !label->text().isEmpty()) { shown.append(label); }
		}
		QString why;
		QVERIFY2(noneOverlap(content, shown, why), qPrintable(why));
		QVERIFY2(resultsAndRowsReachable(view, content, why), qPrintable(why));
	}

	//! A wide view needs no wrapping: the filters share one row as before, and the search field
	//! takes the panel's whole width at every width.
	void aWidePanelKeepsTheFiltersOnOneRow()
	{
		BrowserSearchView view(nullptr);
		view.setChromeless(true);
		QWidget* content = contentOf(view);
		QVERIFY(content != nullptr);
		layOutAt(view, content, 1200);
		auto* field = view.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
		QVERIFY(field != nullptr);
		QVERIFY2(field->width() >= content->width() - 1, "the search field does not fill the panel");
		const int filtersRow = filtersLine(content, view);
		QVERIFY(filtersRow >= 0);
		for (QWidget* control : rowControls(view, content))
		{
			QString why;
			QVERIFY2(liesWhole(content, control, why), qPrintable(why));
		}
		for (QWidget* filter : topFilters(view))
		{
			if (filter == nullptr) { continue; }
			const int centre = filter->mapTo(content, filter->rect().center()).y();
			QVERIFY2(qAbs(centre - filtersRow) <= 1, qPrintable(QStringLiteral("%1 is on a row of its own").arg(nameOf(filter))));
		}
	}

	//! setChromeless() lays the contents out itself: it never invokes the virtual resize handler
	//! with a null event, and a subclass that skips the base handler still gets the right geometry.
	void chromelessLaysOutWithoutAResizeEvent()
	{
		ResizeProbe probe;
		probe.resize(300, 400);
		probe.setChromeless(true);
		QCOMPARE(probe.nullEvents, 0);
		QCOMPARE(probe.contents()->geometry(), probe.rect().adjusted(4, 4, -4, -4));
		probe.setChromeless(false);
		QCOMPARE(probe.nullEvents, 0);
		QCOMPARE(probe.contents()->geometry(), QRect(6, 46, 300 - 12, 400 - 12 - 40));
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(BrowserSearchRowsTest)
#include "BrowserSearchRowsTest.moc"
