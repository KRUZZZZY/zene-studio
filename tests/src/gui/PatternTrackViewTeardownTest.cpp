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
		// Both survivors stay listed: bar 0 (first) and the renumbered bar 1 (third, shifted from 2).
		QCOMPARE(clipBarsOfRow(storeView), (QStringList{QStringLiteral("0"), QStringLiteral("1")}));
	}

	//! Independent live-close path: after a swap, closing the renumbered view strips its CURRENT pattern.
	void liveCloseAfterSwapStripsOnlyCurrentPattern()
	{
		Track* instrument = Track::create(Track::Type::Instrument, Engine::patternStore());
		QVERIFY(instrument != nullptr);
		runEvents();
		PatternTrack* b = makePattern();
		QVERIFY(b != nullptr);
		runEvents();
		PatternTrack* c = makePattern();
		QVERIFY(c != nullptr);
		runEvents();
		const int bIndex = b->patternIndex();
		const int cIndex = c->patternIndex();
		QVERIFY(cIndex == bIndex + 1);
		const int zeroBefore = patternZeroClipViews();
		QVERIFY(zeroBefore >= 1);

		PatternTrack::swapPatternTracks(b, c);
		runEvents();
		QCOMPARE(b->patternIndex(), cIndex);
		QCOMPARE(c->patternIndex(), bIndex);

		PatternTrackView* cView = viewOf(c);
		QVERIFY(cView != nullptr);
		QVERIFY(cView->close());
		runEvents();
		// c was renumbered to bIndex (not 0), so closing c leaves bar-0 listings untouched.
		QCOMPARE(patternZeroClipViews(), zeroBefore);
		QVERIFY(viewOf(c) == nullptr);
		QVERIFY(viewOf(b) != nullptr);
		QCOMPARE(PatternTrack::findPatternTrack(cIndex), b);
		QCOMPARE(PatternTrack::findPatternTrack(bIndex), c);
		QCOMPARE(instrument->numOfClips(), Engine::patternStore()->numOfPatterns());

		TrackView* storeView = nullptr;
		for (TrackView* view : patternEditorView()->trackViews())
		{
			if (view->getTrack() == instrument)
			{
				storeView = view;
			}
		}
		QVERIFY(storeView != nullptr);
		QVERIFY(clipBarsOfRow(storeView).contains(QStringLiteral("0")));
		QVERIFY(!clipBarsOfRow(storeView).contains(QString::number(bIndex)));
	}

	//! Delete the pattern-0 track AFTER a swap renumbered it: every survivor stays listed.
	void deletingAfterSwapRemovesOnlyItsViews()
	{
		Track* instrument = Track::create(Track::Type::Instrument, Engine::patternStore());
		QVERIFY(instrument != nullptr);
		runEvents();
		PatternTrack* t0 = PatternTrack::findPatternTrack(0);
		QVERIFY(t0 != nullptr);
		PatternTrack* u = makePattern();
		QVERIFY(u != nullptr);
		runEvents();
		PatternTrack* v = makePattern();
		QVERIFY(v != nullptr);
		runEvents();
		const int uIndex = u->patternIndex();
		const int vIndex = v->patternIndex();
		QVERIFY(vIndex == uIndex + 1);
		const int patternsBefore = Engine::patternStore()->numOfPatterns();
		const int zeroBefore = patternZeroClipViews();

		// u was constructed at uIndex; the swap puts it at pattern 0.
		PatternTrack::swapPatternTracks(t0, u);
		runEvents();
		QCOMPARE(u->patternIndex(), 0);
		QCOMPARE(t0->patternIndex(), uIndex);

		delete u;
		runEvents();
		QCOMPARE(Engine::patternStore()->numOfPatterns(), patternsBefore - 1);
		// Bar 0 is reoccupied by the shifted survivor on every store row: listings unchanged in count.
		QCOMPARE(patternZeroClipViews(), zeroBefore);
		QCOMPARE(t0->patternIndex(), uIndex - 1);
		QCOMPARE(v->patternIndex(), uIndex);
		QVERIFY(viewOf(t0) != nullptr);
		QVERIFY(viewOf(v) != nullptr);
		QCOMPARE(instrument->numOfClips(), patternsBefore - 1);

		TrackView* storeView = nullptr;
		for (TrackView* view : patternEditorView()->trackViews())
		{
			if (view->getTrack() == instrument)
			{
				storeView = view;
			}
		}
		QVERIFY(storeView != nullptr);
		// The survivor that shifted into bar 0 and v, shifted into u's old bar, both stay listed.
		QVERIFY(clipBarsOfRow(storeView).contains(QStringLiteral("0")));
		QVERIFY(clipBarsOfRow(storeView).contains(QString::number(uIndex)));
	}


	//! Screenshot-verifiable: select pattern 0 via its track label, capture, delete the middle
	//! pattern, re-select pattern 0, capture again. PNG paths via ZENE5210_SHOT_BEFORE/AFTER.
	void patternZeroSurvivesMiddleDeletionInEditor()
	{
		Track* instrument = Track::create(Track::Type::Instrument, Engine::patternStore());
		QVERIFY(instrument != nullptr);
		runEvents();
		PatternTrack* first = PatternTrack::findPatternTrack(0);
		QVERIFY(first != nullptr);
		PatternTrack* second = makePattern();
		QVERIFY(second != nullptr);
		runEvents();
		PatternTrack* third = makePattern();
		QVERIFY(third != nullptr);
		runEvents();

		auto saveShot = [](const char* envName) {
			const QByteArray path = qgetenv(envName);
			if (path.isEmpty())
			{
				return;
			}
			const QPixmap pixmap = getGUI()->mainWindow()->grab();
			QVERIFY(!pixmap.isNull());
			QVERIFY(pixmap.save(QString::fromUtf8(path), "PNG"));
		};

		PatternTrackView* firstView = viewOf(first);
		QVERIFY(firstView != nullptr);
		firstView->clickedTrackLabel();
		runEvents();
		QCOMPARE(Engine::patternStore()->currentPattern(), 0);
		saveShot("ZENE5210_SHOT_BEFORE");

		delete second;
		runEvents();
		QVERIFY(viewOf(first) != nullptr);
		QVERIFY(viewOf(third) != nullptr);
		firstView = viewOf(first);
		QVERIFY(firstView != nullptr);
		firstView->clickedTrackLabel();
		runEvents();
		QCOMPARE(Engine::patternStore()->currentPattern(), 0);
		QCOMPARE(PatternTrack::findPatternTrack(0), first);
		QVERIFY(patternZeroClipViews() >= 1);
		saveShot("ZENE5210_SHOT_AFTER");
	}

private:
	QTemporaryDir m_home;
};

QTEST_MAIN(PatternTrackViewTeardownTest)
#include "PatternTrackViewTeardownTest.moc"
