/*
 * CompSlipNonFiniteScaleTest.cpp - the frame scale the comp-slip spans are converted with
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

/*! Cluster new-p16-342. CompSlipReaders::create() (src/core/CompSlip.cpp) refused only a scale <= 0, which a NaN
 *  is not, so addSpan() sent NaN (or infinity) through std::llround and stored the unspecified result as span
 *  bounds. The same conversion in CompSpanWindow::segmentFrames() did likewise for the gate's runs. A scale that
 *  is not a finite positive number must give no slipped spans and no gate runs; a sane scale is unchanged.
 */

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QTemporaryDir>
#include <QVector>

#include <limits>

#include "CompSlip.h"
#include "Engine.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TakeLane.h"
#include "TakeLaneTestSupport.h"
#include "Track.h"

using namespace lmms;

class CompSlipNonFiniteScaleTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	//! A slipped comp over the clip's whole span, built through the model's own API.
	void init()
	{
		QVERIFY(m_dir.isValid());
		m_clips.clear();
		m_track = taketest::makeTakeTrack(m_dir.path(), 1, &m_clips);
		QVERIFY(m_track != nullptr);
		m_clip = m_clips.front();
		TakeLaneModel& comp = m_track->takeLanes();
		const int lane = comp.addLane(QStringLiteral("Slipped"));
		QVERIFY(lane >= 0);
		m_clip->setLaneIndex(lane);
		QVERIFY(comp.selectSegment(m_clip->startPosition().getTicks(), m_clip->endPosition().getTicks(), lane, 2));
	}

	void aFiniteScaleStillBuildsTheSlippedSpan()
	{
		const auto readers = CompSlipReaders::create(m_track->takeLanes(), *m_clip, 0, 100.0);
		QVERIFY(readers != nullptr);
		QCOMPARE(readers->spanCount(), 1);
		QCOMPARE(readers->readerCount(), 1);
	}

	void aNonFiniteScaleBuildsNoReaders_data()
	{
		QTest::addColumn<double>("scale");
		QTest::newRow("nan") << std::numeric_limits<double>::quiet_NaN();
		QTest::newRow("+inf") << std::numeric_limits<double>::infinity();
		QTest::newRow("-inf") << -std::numeric_limits<double>::infinity();
	}

	void aNonFiniteScaleBuildsNoReaders()
	{
		QFETCH(double, scale);
		QVERIFY(CompSlipReaders::create(m_track->takeLanes(), *m_clip, 0, scale) == nullptr);
	}

	//! A finite scale whose product leaves the frame range stores no garbled bounds either.
	void anOutOfRangeProductBuildsNoReaders()
	{
		QVERIFY(CompSlipReaders::create(m_track->takeLanes(), *m_clip, 0, 1e300) == nullptr);
	}

	//! Cluster new-p8-297-port: a loaded composite the loader keeps unchanged (alternating slipped
	//! and unslipped one-tick parts, more slipped spans than the old 32 cap and than the 256 authoring
	//! budget) must keep every slipped span, not only the first 32.
	void everySlippedSpanOfALoadedCompositeIsKept()
	{
		TakeLaneModel& comp = m_track->takeLanes();
		const int start = m_clip->startPosition().getTicks();
		m_clip->setAutoResize(false);
		m_clip->changeLength(TimePos(600));
		QVERIFY(m_clip->endPosition().getTicks() >= start + 600);
		const int parts = 600;
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("takelanes"));
		doc.appendChild(element);
		QDomElement lane = doc.createElement(QStringLiteral("z:lane"));
		lane.setAttribute(QStringLiteral("index"), m_clip->laneIndex());
		element.appendChild(lane);
		for (int i = 0; i < parts; ++i)
		{
			QDomElement segment = doc.createElement(QStringLiteral("z:segment"));
			segment.setAttribute(QStringLiteral("begin"), start + i);
			segment.setAttribute(QStringLiteral("end"), start + i + 1);
			segment.setAttribute(QStringLiteral("lane"), m_clip->laneIndex());
			if (i % 2 == 0) { segment.setAttribute(QStringLiteral("slip"), 2); }
			element.appendChild(segment);
		}
		comp.loadSettings(element);
		QCOMPARE(static_cast<int>(comp.segments().size()), parts);
		const auto readers = CompSlipReaders::create(comp, *m_clip, 0, 100.0);
		QVERIFY(readers != nullptr);
		QCOMPARE(readers->readerCount(), 1);
		QCOMPARE(readers->spanCount(), (parts + 1) / 2);
	}

	void theGateWindowHoldsNoRunForANonFiniteScale()
	{
		const int start = m_clip->startPosition().getTicks();
		const int end = m_clip->endPosition().getTicks();
		CompSpanWindow window;
		window.configure(m_clip->laneIndex(), start, end, 100.0);
		window.fill(m_track->takeLanes().segments(), 0);
		QCOMPARE(window.count(), 1);  // control: the same fixture with a sane scale
		window.configure(m_clip->laneIndex(), start, end, std::numeric_limits<double>::quiet_NaN());
		window.fill(m_track->takeLanes().segments(), 0);
		QCOMPARE(window.count(), 0);
	}

private:
	QTemporaryDir m_dir;
	QVector<SampleClip*> m_clips;
	SampleTrack* m_track = nullptr;
	SampleClip* m_clip = nullptr;
};

QTEST_GUILESS_MAIN(CompSlipNonFiniteScaleTest)
#include "CompSlipNonFiniteScaleTest.moc"
