/*
 * PatternTrackViewTeardownTest.cpp - deleting a pattern track removes exactly its own pattern views from the Pattern Editor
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

#include <QtTest>

#include "ClipView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "GuiTestApplication.h"
#include "SongEditor.h"
#include "MainWindow.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PatternTrackView.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackContentWidget.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

void runEvents()
{
	QCoreApplication::sendPostedEvents();
	QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
	QCoreApplication::processEvents();
}

TrackContainerView* songView()
{
	return getGUI()->songEditor()->m_editor;
}

PatternEditor* patternEditorView()
{
	return getGUI()->patternEditor()->m_editor;
}

// Listed clip views only: removeClipView unlists a view without deleting the
// widget, so findChildren would still count the stripped (dead) row.
int patternZeroClipViews()
{
	int count = 0;
	for (TrackView* view : patternEditorView()->trackViews())
	{
		for (ClipView* clipView : view->getTrackContentWidget()->clipViews())
		{
			if (clipView->getClip()->startPosition().getBar() == 0)
			{
				++count;
			}
		}
	}
	return count;
}

QStringList clipBarsOfRow(TrackView* view)
{
	QStringList bars;
	for (ClipView* clipView : view->getTrackContentWidget()->clipViews())
	{
		bars.append(QString::number(clipView->getClip()->startPosition().getBar()));
	}
	bars.sort();
	return bars;
}

PatternTrack* makePattern()
{
	Engine::getSong()->addPatternTrack();
	return dynamic_cast<PatternTrack*>(Engine::getSong()->tracks().back());
}

PatternTrackView* viewOf(Track* track)
{
	for (TrackView* view : songView()->trackViews())
	{
		if (view->getTrack() == track)
		{
			return dynamic_cast<PatternTrackView*>(view);
		}
	}
	return nullptr;
}

} // namespace

class PatternTrackViewTeardownTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		QVERIFY(m_home.isValid());
		guitest::startGui(m_home);
		QVERIFY(getGUI() != nullptr);
		getGUI()->mainWindow()->show();
		getGUI()->songEditor()->parentWidget()->show();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! Deleting the middle pattern track strips that pattern's views, never pattern 0's.
	void deletingMiddlePatternRemovesOnlyItsViews()
	{
		Track* instrument = Track::create(Track::Type::Instrument, Engine::patternStore());
		QVERIFY(instrument != nullptr);
		runEvents();

		// The store's first track already created pattern 0 (PatternStore::updateAfterTrackAdd).
		QCOMPARE(Engine::patternStore()->numOfPatterns(), 1);
		PatternTrack* first = PatternTrack::findPatternTrack(0);
		QVERIFY(first != nullptr);
		QCOMPARE(first->patternIndex(), 0);
		runEvents();
		PatternTrack* second = makePattern();
		QVERIFY(second != nullptr);
		QCOMPARE(second->patternIndex(), 1);
		runEvents();
		PatternTrack* third = makePattern();
		QVERIFY(third != nullptr);
		QCOMPARE(third->patternIndex(), 2);
		runEvents();

		QCOMPARE(Engine::patternStore()->numOfPatterns(), 3);
		QCOMPARE(patternZeroClipViews(), 1);
		QCOMPARE(viewOf(first) != nullptr, true);
		QCOMPARE(viewOf(second) != nullptr, true);
		QCOMPARE(viewOf(third) != nullptr, true);

		delete second;
		runEvents();

		QCOMPARE(Engine::patternStore()->numOfPatterns(), 2);
		QCOMPARE(patternZeroClipViews(), 1);
		QCOMPARE(first->patternIndex(), 0);
		QCOMPARE(third->patternIndex(), 1);
		QCOMPARE(PatternTrack::findPatternTrack(0), first);
		QCOMPARE(PatternTrack::findPatternTrack(1), third);
		QVERIFY(viewOf(first) != nullptr);
		QVERIFY(viewOf(third) != nullptr);

		TrackView* storeView = nullptr;
		for (TrackView* view : patternEditorView()->trackViews())
		{
			if (view->getTrack() == instrument)
			{
				storeView = view;
			}
		}
		QVERIFY(storeView != nullptr);
		QCOMPARE(clipBarsOfRow(storeView), (QStringList{QStringLiteral("0")}));
	}

	//! After a swap the view still targets the pattern it now represents, never the pre-swap number.
	void viewsFollowPatternSwapAndClose()
	{
		// Two patterns survive the first test (0 and the renumbered 1); add one more so the swap has a pair.
		QCOMPARE(Engine::patternStore()->numOfPatterns(), 2);
		QCOMPARE(patternZeroClipViews(), 1);
		Engine::getSong()->addPatternTrack();
		runEvents();
		QCOMPARE(Engine::patternStore()->numOfPatterns(), 3);
		QCOMPARE(patternZeroClipViews(), 1);

		TrackView* storeView0 = nullptr;
		for (TrackView* view : patternEditorView()->trackViews())
		{
			if (view->getTrack()->type() == Track::Type::Instrument)
			{
				storeView0 = view;
			}
		}
		QVERIFY(storeView0 != nullptr);
		Track* instrument = storeView0->getTrack();

		PatternTrack* first = PatternTrack::findPatternTrack(0);
		PatternTrack* second = PatternTrack::findPatternTrack(2);
		QVERIFY(first != nullptr);
		QVERIFY(second != nullptr);
		PatternTrack::swapPatternTracks(first, second);
		runEvents();
		QCOMPARE(first->patternIndex(), 2);
		QCOMPARE(second->patternIndex(), 0);
		QCOMPARE(patternZeroClipViews(), 1);

		PatternTrackView* secondView = viewOf(second);
		QVERIFY(secondView != nullptr);
		QVERIFY(secondView->close());
		runEvents();
		QCOMPARE(PatternTrack::findPatternTrack(2), first);
		QCOMPARE(PatternTrack::findPatternTrack(0), second);
		QVERIFY(viewOf(second) == nullptr);
		QVERIFY(viewOf(first) != nullptr);

		TrackView* storeView = nullptr;
		for (TrackView* view : patternEditorView()->trackViews())
		{
			if (view->getTrack() == instrument)
			{
				storeView = view;
			}
		}
		QVERIFY(storeView != nullptr);
		// close() unlists the view for pattern 0; the model clips themselves stay (only a track delete removes them).
		QCOMPARE(instrument->numOfClips(), 3);
		QCOMPARE(clipBarsOfRow(storeView), (QStringList{QStringLiteral("2")}));
		QCOMPARE(patternZeroClipViews(), 0);
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(PatternTrackViewTeardownTest)
#include "PatternTrackViewTeardownTest.moc"
