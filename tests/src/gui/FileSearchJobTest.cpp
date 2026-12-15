/*
 * FileSearchJobTest.cpp - stale queued matches do not enter the current search results, clearing the
 * query cancels the scan that query started, and a query with no included directory keeps none of the
 * rows an earlier query left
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
 * You should have received a copy of the GNU General Public License
 * along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QCheckBox>
#include <QFile>
#include <QLineEdit>
#include <QProgressBar>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include "FileBrowser.h"

using namespace lmms::gui;

namespace {

//! The two result trees a file browser keeps: the search results and the normal file listing. The
//! constructor hides the search tree and leaves the listing shown, so that tells them apart.
struct ResultTrees
{
	QTreeWidget* results = nullptr;
	QTreeWidget* listing = nullptr;
};

ResultTrees resultTrees(FileBrowser& browser)
{
	auto trees = ResultTrees{};
	for (auto* tree : browser.findChildren<QTreeWidget*>())
	{
		if (!tree->property("browserResults").toBool()) { continue; }
		if (tree->isHidden()) { trees.results = tree; }
		else { trees.listing = tree; }
	}
	return trees;
}

//! Put one row in the results list: the state an earlier query leaves after it matched a file. The
//! scan runs on a worker, so a test may not wait for it; the row stands in for its result.
void seedPreviousResults(QTreeWidget* results)
{
	results->clear();
	results->addTopLevelItem(new QTreeWidgetItem(QStringList{QStringLiteral("stale-result.wav")}));
}

//! The search field the user types into (object name set by FileBrowser's constructor).
QLineEdit* searchField(FileBrowser& browser)
{
	return browser.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
}

//! The progress indicator: busy at (0,0) while a search runs, idle at (0,1) when it does not.
QProgressBar* searchIndicator(FileBrowser& browser)
{
	return browser.findChild<QProgressBar*>();
}

bool indicatorIsIdle(FileBrowser& browser)
{
	auto* indicator = searchIndicator(browser);
	return indicator != nullptr && indicator->minimum() == 0 && indicator->maximum() == 1;
}

} // namespace

class NewSearchAfterQueuedMatch final : public QObject
{
public:
	explicit NewSearchAfterQueuedMatch(QLineEdit* search)
		: m_search(search)
	{
	}

	bool eventFilter(QObject* watched, QEvent* event) override
	{
		Q_UNUSED(watched);
		if (event->type() == QEvent::MetaCall && ++m_metaCallCount == 2)
		{
			m_startedNewSearch = QMetaObject::invokeMethod(m_search, "textEdited", Qt::DirectConnection,
				Q_ARG(QString, QStringLiteral("no-such-result")));
		}
		return false;
	}

	bool startedNewSearch() const { return m_startedNewSearch; }

private:
	QLineEdit* m_search;
	int m_metaCallCount = 0;
	bool m_startedNewSearch = false;
};

//! Records the indicator range before each queued lifecycle call reaches FileBrowser, and injects a
//! newer search at one chosen call - the synchronisation hook for the stale-lifecycle regression.
//! @p injectAt is the 1-based queued call whose delivery the newer search precedes (1 = the first
//! search's started, 2 = its finished); -1 never injects. Ranges are taken before the call is
//! delivered, so entry N shows exactly the state calls 1..N-1 left behind.
class NewSearchAtQueuedLifecycle final : public QObject
{
public:
	NewSearchAtQueuedLifecycle(QLineEdit* search, QProgressBar* indicator, int injectAt,
		QWidget* browser = nullptr, int captureAt = -1, const QString& capturePath = {})
		: m_search(search)
		, m_indicator(indicator)
		, m_injectAt(injectAt)
		, m_browser(browser)
		, m_captureAt(captureAt)
		, m_capturePath(capturePath)
	{
	}

	bool eventFilter(QObject* watched, QEvent* event) override
	{
		// Only MetaCalls delivered to FileBrowser itself count; QTest's own signal waiters also
		// post MetaCalls to their recorders and must not shift the injection point.
		if (event->type() != QEvent::MetaCall || watched != m_browser) { return false; }
		++m_metaCallCount;
		m_snapshots.append({m_indicator->minimum(), m_indicator->maximum()});
		if (m_metaCallCount == m_captureAt && m_browser != nullptr && !m_capturePath.isEmpty())
		{
			// No event pumping here: processEvents() would deliver the queued lifecycle calls
			// reentrantly (out of queue order relative to this filter) and corrupt the states
			// under test. grab() paints the shown widget synchronously instead.
			m_browser->resize(380, 560);
			m_browser->show();
			m_browser->grab().save(m_capturePath, "PNG");
		}
		if (m_metaCallCount == m_injectAt)
		{
			// A direct invoke of the textEdited signal alone does not change the field's text, so
			// the newer query is also put in the field (textChanged is not what FileBrowser hears).
			m_search->setText(QStringLiteral("second-query"));
			QMetaObject::invokeMethod(m_search, "textEdited", Qt::DirectConnection,
				Q_ARG(QString, QStringLiteral("second-query")));
		}
		return false;
	}

	int metaCallCount() const { return m_metaCallCount; }
	const QList<QPair<int, int>>& snapshots() const { return m_snapshots; }

private:
	QLineEdit* m_search;
	QProgressBar* m_indicator;
	int m_injectAt;
	QWidget* m_browser;
	int m_captureAt;
	QString m_capturePath;
	int m_metaCallCount = 0;
	QList<QPair<int, int>> m_snapshots;
};

class CancelAtFinished final : public QObject
{
public:
	CancelAtFinished(FileBrowser* browser, QLineEdit* search, bool excludeDirectories)
		: m_browser(browser), m_search(search), m_excludeDirectories(excludeDirectories) {}
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (watched != m_browser || event->type() != QEvent::MetaCall) { return false; }
		if (++m_count == 2)
		{
			if (m_excludeDirectories)
			{
				for (auto* box : m_browser->findChildren<QCheckBox*>()) { box->setChecked(false); }
			}
			const QString query = m_excludeDirectories ? QStringLiteral("next") : QString{};
			m_search->setText(query);
			QMetaObject::invokeMethod(m_search, "textEdited", Qt::DirectConnection, Q_ARG(QString, query));
		}
		return false;
	}
	int count() const { return m_count; }
private:
	FileBrowser* m_browser;
	QLineEdit* m_search;
	bool m_excludeDirectories;
	int m_count = 0;
};

class FileSearchJobTest : public QObject
{
	Q_OBJECT

private slots:
	void cancelWhileBusyStopsIndicator_data()
	{
		QTest::addColumn<bool>("excludeDirectories");
		QTest::newRow("cleared query") << false;
		QTest::newRow("no included directories") << true;
	}

	void cancelWhileBusyStopsIndicator()
	{
		QFETCH(bool, excludeDirectories);
		QTemporaryDir userContent;
		QTemporaryDir factoryContent;
		QVERIFY(userContent.isValid());
		QVERIFY(factoryContent.isValid());
		FileBrowser browser{FileBrowser::Type::Normal,
			userContent.path() + "*" + factoryContent.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr, false, userContent.path(),
			factoryContent.path()};
		auto* search = searchField(browser);
		QVERIFY(search != nullptr);
		QVERIFY(indicatorIsIdle(browser));
		CancelAtFinished transition{&browser, search, excludeDirectories};
		browser.installEventFilter(&transition);
		QVERIFY(QMetaObject::invokeMethod(search, "textEdited", Qt::DirectConnection,
			Q_ARG(QString, QStringLiteral("no-such-probe"))));
		QTRY_VERIFY(transition.count() >= 2);
		QVERIFY(indicatorIsIdle(browser));
	}

	//! BUG new-p15-66: clearing the query must cancel the scan the query started, so the abandoned
	//! scan stops using the thread pool and the next query does not join it on the GUI thread.
	//! The seam (FileBrowser::hasActiveSearchForTesting) reports a committed, not yet collected task.
	void clearingTheQueryCancelsItsScan()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		for (const auto& name : {QStringLiteral("probe-one.wav"), QStringLiteral("probe-two.wav")})
		{
			QFile probe{directory.filePath(name)};
			QVERIFY(probe.open(QIODevice::WriteOnly));
			QVERIFY(probe.write("fixture") == 7);
		}

		FileBrowser browser{FileBrowser::Type::Normal, directory.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr};
		auto* search = browser.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
		QVERIFY(search != nullptr);
		QVERIFY(!browser.hasActiveSearchForTesting());  // nothing typed: no scan to cancel

		// A keystroke edits the real field: QLineEdit emits textEdited synchronously and
		// FileBrowser::onSearch commits the task synchronously, so the seam reads state, not a clock.
		QTest::keyClicks(search, QStringLiteral("probe"));
		QCOMPARE(search->text(), QStringLiteral("probe"));
		QVERIFY2(browser.hasActiveSearchForTesting(), "typing a query must commit a scan");

		for (int i = 0; i < 5; ++i) { QTest::keyClick(search, Qt::Key_Backspace); }
		QVERIFY(search->text().isEmpty());
		QVERIFY2(!browser.hasActiveSearchForTesting(), "clearing the query must cancel the scan it started");

		// The visible outcome is unchanged: the normal file tree is back and the search tree hidden.
		auto visibleTrees = 0;
		for (auto* tree : browser.findChildren<QTreeWidget*>())
		{
			if (tree->property("browserResults").toBool() && !tree->isHidden()) { ++visibleTrees; }
		}
		QCOMPARE(visibleTrees, 1);

		// The cancelled job stays usable: the next query commits and holds a scan again.
		QTest::keyClicks(search, QStringLiteral("probe"));
		QVERIFY2(browser.hasActiveSearchForTesting(), "a cancelled job must start the next scan");
	}

	void queuedResultFromAnOlderSearchIsDiscarded()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());

		const auto stalePath = directory.filePath(QStringLiteral("stale-result.wav"));
		QFile staleFile{stalePath};
		QVERIFY(staleFile.open(QIODevice::WriteOnly));
		QVERIFY(staleFile.write("fixture") == 7);

		FileBrowser browser{FileBrowser::Type::Normal, directory.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr};
		auto* search = browser.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
		QVERIFY(search != nullptr);
		auto transition = NewSearchAfterQueuedMatch{search};
		browser.installEventFilter(&transition);
		QVERIFY(QMetaObject::invokeMethod(search, "textEdited", Qt::DirectConnection,
			Q_ARG(QString, QStringLiteral("stale-result"))));

		auto* results = static_cast<QTreeWidget*>(nullptr);
		for (auto* tree : browser.findChildren<QTreeWidget*>())
		{
			if (tree->property("browserResults").toBool() && !tree->isHidden())
			{
				results = tree;
				break;
			}
		}
		QVERIFY(results != nullptr);
		QCOMPARE(results->topLevelItemCount(), 0);

		// The second queued call to FileBrowser is the first search's foundMatch. Start a newer
		// search while that real queued result is waiting to reach onSearchMatch.
		QTRY_VERIFY(transition.startedNewSearch());

		QCOMPARE(results->topLevelItemCount(), 0);
	}

	//! BUG new-p20-48: a previous search finishing after a newer one starts resets the progress
	//! indicator to idle while the newer search is still running.
	void staleFinishedDoesNotStopTheIndicatorOfANewerSearch()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		// No file matches either query, so no foundMatch call interleaves with the lifecycle
		// calls the recorder counts - the queued sequence stays started/finished only.

		FileBrowser browser{FileBrowser::Type::Normal, directory.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr};
		auto* search = searchField(browser);
		QVERIFY(search != nullptr);
		auto* indicator = searchIndicator(browser);
		QVERIFY(indicator != nullptr);
		QVERIFY(indicatorIsIdle(browser));

		const QString pngPath = qEnvironmentVariable("FILEBROWSER_LIFECYCLE_PROOF_PNG");
		auto transition = NewSearchAtQueuedLifecycle{search, indicator, 2, &browser, 3, pngPath};
		browser.installEventFilter(&transition);

		QVERIFY(QMetaObject::invokeMethod(search, "textEdited", Qt::DirectConnection,
			Q_ARG(QString, QStringLiteral("no-such-probe"))));

		// The newer search's lifecycle calls must arrive (calls 3 and 4). The newer search's own
		// started (call 3) must find the bar busy, and must leave it busy: with the fix the stale
		// finished (call 2) is ignored.
		QTRY_VERIFY(transition.metaCallCount() >= 4);
		QCOMPARE(search->text(), QStringLiteral("second-query"));

		const auto& snaps = transition.snapshots();
		QVERIFY(snaps.size() >= 4);
		QCOMPARE(snaps[0], qMakePair(0, 1));  // before #1: idle
		QCOMPARE(snaps[1], qMakePair(0, 0));  // #1 started(gen1) left it busy
		QCOMPARE(snaps[2], qMakePair(0, 0));  // #2 finished(gen1, stale) ignored; newer search runs
		QCOMPARE(snaps[3], qMakePair(0, 0));  // #3 started(gen2, current) left it busy

		// #4 finished(gen2, current) stops the bar once delivered (the filter saw the call
		// before delivery, so wait on the delivered state, not on the count).
		QTRY_VERIFY(indicatorIsIdle(browser));
	}

	//! BUG new-p20-48, normal path (guard against over-filtering): a single search with no
	//! switch-over still switches the indicator on at started and off at finished. This passes
	//! before and after the fix; the regression itself is the slot above, which fails without it.
	void aSingleSearchStillDrivesTheIndicator()
	{
		QTemporaryDir directory;
		QVERIFY(directory.isValid());
		// No file matches: see staleFinishedDoesNotStopTheIndicatorOfANewerSearch.

		FileBrowser browser{FileBrowser::Type::Normal, directory.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr};
		auto* search = searchField(browser);
		QVERIFY(search != nullptr);
		auto* indicator = searchIndicator(browser);
		QVERIFY(indicator != nullptr);
		QVERIFY(indicatorIsIdle(browser));

		auto recorder = NewSearchAtQueuedLifecycle{search, indicator, -1, &browser};
		browser.installEventFilter(&recorder);

		QVERIFY(QMetaObject::invokeMethod(search, "textEdited", Qt::DirectConnection,
			Q_ARG(QString, QStringLiteral("no-such-probe"))));

		// Calls: 1 = started(gen1, current) -> busy, 2 = finished(gen1, current) -> idle.
		QTRY_VERIFY(recorder.metaCallCount() >= 2);
		const auto& snaps = recorder.snapshots();
		QVERIFY(snaps.size() >= 2);
		QCOMPARE(snaps[0], qMakePair(0, 1));  // before #1: idle
		QCOMPARE(snaps[1], qMakePair(0, 0));  // #1 started(gen1, current) left it busy

		QTRY_VERIFY(indicatorIsIdle(browser));  // #2 finished(gen1, current) stopped the bar
	}

	//! BUG new-p14-110: with both content boxes unchecked there is no directory to search, so a
	//! query cannot match anything. The browser must show an empty result list rather than the
	//! unfiltered file listing, which would look like the query's results.
	void aQueryWithNoIncludedDirectoryShowsAnEmptyResultList()
	{
		QTemporaryDir userContent;
		QTemporaryDir factoryContent;
		QVERIFY(userContent.isValid());
		QVERIFY(factoryContent.isValid());

		FileBrowser browser{FileBrowser::Type::Normal,
			userContent.path() + "*" + factoryContent.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr, false, userContent.path(),
			factoryContent.path()};
		const auto trees = resultTrees(browser);
		QVERIFY(trees.results != nullptr);
		QVERIFY(trees.listing != nullptr);

		auto* search = browser.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
		QVERIFY(search != nullptr);

		// Uncheck every content box: nothing is included any more. No query has run yet, so the
		// listing is what the panel shows.
		for (auto* box : browser.findChildren<QCheckBox*>()) { box->setChecked(false); }
		QVERIFY(trees.results->isHidden());

		QTest::keyClicks(search, QStringLiteral("probe"));
		QCOMPARE(search->text(), QStringLiteral("probe"));

		QVERIFY2(!trees.results->isHidden(), "a query with no included directory must show the result list");
		QVERIFY2(trees.listing->isHidden(), "the unfiltered listing must not stand in for the query's results");
		QCOMPARE(trees.results->topLevelItemCount(), 0);
	}

	//! BUG new-p14-110, the reported order: run a search, uncheck the last included content
	//! directory, then change the query. The rows the search left must not stay on screen as if
	//! they matched the new query.
	void changingTheQueryAfterTheLastDirectoryIsUncheckedClearsTheOldResults()
	{
		QTemporaryDir userContent;
		QTemporaryDir factoryContent;
		QVERIFY(userContent.isValid());
		QVERIFY(factoryContent.isValid());

		FileBrowser browser{FileBrowser::Type::Normal,
			userContent.path() + "*" + factoryContent.path(), FileItem::defaultFilters(),
			QStringLiteral("Search regression"), QPixmap{}, nullptr, false, userContent.path(),
			factoryContent.path()};
		const auto trees = resultTrees(browser);
		QVERIFY(trees.results != nullptr);
		QVERIFY(trees.listing != nullptr);

		auto* search = browser.findChild<QLineEdit*>(QStringLiteral("browserSearch"));
		QVERIFY(search != nullptr);

		// The first search: the result list replaces the listing.
		QTest::keyClicks(search, QStringLiteral("stale"));
		QVERIFY2(!trees.results->isHidden(), "typing a query must show the result list");

		// Uncheck the content boxes one at a time, each time after a query has left a row in the
		// result list. The last content box empties the directory list.
		for (auto* box : browser.findChildren<QCheckBox*>())
		{
			seedPreviousResults(trees.results);
			box->setChecked(false);
		}

		// The row the search with a directory still included leaves, on screen while the field
		// already holds the next query.
		seedPreviousResults(trees.results);
		QCOMPARE(trees.results->topLevelItemCount(), 1);

		// The finding's last step: change the query with no directory included.
		QTest::keyClicks(search, QStringLiteral("r"));
		QCOMPARE(search->text(), QStringLiteral("staler"));

		// The state the finding describes, for the report's picture: query in the field, no
		// included directory, and - without the fix - the row the earlier query left.
		if (qEnvironmentVariableIsSet("FILEBROWSER_SEARCH_PROOF_PNG"))
		{
			const QString path = qEnvironmentVariable("FILEBROWSER_SEARCH_PROOF_PNG");
			browser.resize(380, 560);
			browser.show();
			QCoreApplication::processEvents();
			QVERIFY2(browser.grab().save(path, "PNG"), qPrintable(path));
		}

		QCOMPARE(trees.results->topLevelItemCount(), 0);
		QVERIFY2(!trees.results->isHidden(), "the empty result list is the state to show");
		QVERIFY2(trees.listing->isHidden(), "the unfiltered listing must not stand in for the results");
	}
};

QTEST_MAIN(FileSearchJobTest)
#include "FileSearchJobTest.moc"
