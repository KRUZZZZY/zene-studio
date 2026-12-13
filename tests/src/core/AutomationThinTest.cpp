/*
 * AutomationThinTest.cpp - regression tests for automation point thinning
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 */

#include <QtTest>

#include <atomic>
#include <functional>
#include <type_traits>

#include <QDomDocument>

#include "AudioEngine.h"
#include "AutomationClip.h"
#include "AutomationNode.h"
#include "AutomationTrack.h"
#include "Engine.h"
#include "Song.h"
#include "TimePos.h"

using namespace lmms;

struct AutomationClipRampSettingsTestAccess
{
	static bool usesLockFreeAtomicStorage()
	{
		using Clip = lmms::AutomationClip;
		using ProgressionType = Clip::ProgressionType;
		using RampSetting = Clip::RampSetting;
		return std::is_same_v<decltype(Clip::m_progressionType), std::atomic<ProgressionType>>
			&& std::is_same_v<decltype(Clip::m_rampSetting), std::atomic<RampSetting>>
			&& std::atomic<ProgressionType>::is_always_lock_free
			&& std::atomic<RampSetting>::is_always_lock_free;
	}
};

//! Runs one job on a thread whose stack size the test chose.
class ThinWorker : public QThread
{
public:
	explicit ThinWorker(std::function<void()> job) : m_job(std::move(job)) {}

protected:
	void run() override { m_job(); }

private:
	std::function<void()> m_job;
};

class AutomationThinTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	void thinningKeepsTheEndpointOfACustomSegment()
	{
		auto* track = new AutomationTrack(Engine::getSong());
		auto* clip = static_cast<AutomationClip*>(track->createClip(TimePos(0)));
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		for (const int tick : {0, 25, 50, 75, 100})
		{
			clip->putValue(TimePos(tick), static_cast<float>(tick), false, true);
		}
		clip->getTimeMap()[25].setCurve(AutomationNode::Curve::Hold);
		QCOMPARE(clip->valueAt(TimePos(75)), 75.f);

		const int removed = clip->thin(0.f);
		QCOMPARE(clip->valueAt(TimePos(75)), 75.f);
		QCOMPARE(removed, 1);
		QVERIFY(clip->getTimeMap().contains(50));
		QVERIFY(!clip->getTimeMap().contains(75));
	}

	/*! An out-of-range curve value in saved data must fall back to Clip (the clip's own
	 *  progression, the default every legacy node has), not clamp onto the last enumerator:
	 *  curve="999" used to load as Bend, silently reshaping the segment exponentially.
	 *  The same guard in setCurve covers the command path, where an unknown curve name
	 *  reaches it as indexOf's -1. Valid values (including the Bend boundary) load as before. */
	void anInvalidCurveEnumLoadsAsClipNotBend()
	{
		QDomDocument doc;
		QDomElement element = doc.createElement(QStringLiteral("time"));
		AutomationNode node;

		element.setAttribute(QStringLiteral("curve"), QStringLiteral("4"));
		element.setAttribute(QStringLiteral("bend"), QStringLiteral("0.5"));
		node.loadCurve(element);
		QCOMPARE(node.curve(), AutomationNode::Curve::Bend);
		QCOMPARE(node.bend(), 0.5f);

		element.setAttribute(QStringLiteral("curve"), QStringLiteral("5"));
		node.loadCurve(element);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);
		QCOMPARE(node.bend(), 0.f);

		element.setAttribute(QStringLiteral("curve"), QStringLiteral("999"));
		node.loadCurve(element);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);

		element.setAttribute(QStringLiteral("curve"), QStringLiteral("-1"));
		node.loadCurve(element);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);

		const QDomElement bare = doc.createElement(QStringLiteral("time"));
		node.loadCurve(bare);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);

		node.setCurve(static_cast<AutomationNode::Curve>(-1), 0.5f);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);
		node.setCurve(static_cast<AutomationNode::Curve>(999), 0.5f);
		QCOMPARE(node.curve(), AutomationNode::Curve::Clip);
		QCOMPARE(node.bend(), 0.f);

		node.setCurve(AutomationNode::Curve::Hold);
		QCOMPARE(node.curve(), AutomationNode::Curve::Hold);
		node.setCurve(AutomationNode::Curve::Bend, 2.f);
		QCOMPARE(node.curve(), AutomationNode::Curve::Bend);
		QCOMPARE(node.bend(), 1.f);

		auto* track = new AutomationTrack(Engine::getSong());
		auto* clip = static_cast<AutomationClip*>(track->createClip(TimePos(0)));
		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		clip->putValue(TimePos(0), 0.f, false, true);
		clip->putValue(TimePos(100), 100.f, false, true);
		clip->getTimeMap()[0].setCurve(AutomationNode::Curve::Bend, 0.5f);
		QDomDocument savedDoc;
		QDomElement root = savedDoc.createElement(QStringLiteral("root"));
		const QDomElement saved = clip->saveState(savedDoc, root);
		QDomElement timeElement = saved.firstChildElement(QStringLiteral("time"));
		QVERIFY(!timeElement.isNull());
		timeElement.setAttribute(QStringLiteral("curve"), QStringLiteral("999"));
		auto* loadedTrack = new AutomationTrack(Engine::getSong());
		auto* loaded = static_cast<AutomationClip*>(loadedTrack->createClip(TimePos(0)));
		loaded->restoreState(saved);
		QCOMPARE(loaded->getTimeMap().value(0).curve(), AutomationNode::Curve::Clip);
		QCOMPARE(loaded->valueAt(TimePos(50)), 50.f);
	}

	//! A zigzag of growing amplitude, value (-1)^i * i at tick i: against the chord of any range [0, m] the
	//! farthest point is always m - 1 (the opposite sign, 2(m-1) away), so every split peels one point off
	//! the END of the range and the left half - the part the old code recursed into without a tail call, so
	//! even an optimised build kept a frame per point - is nearly the whole range again. thin() runs on a
	//! thread with a small stack: the recursive split overflows it (the test process dies), a work stack on
	//! the heap does not. Every point is a vertex of the zigzag, so nothing may be removed.
	void thinningAZigzagDoesNotNestOnTheCallStack()
	{
		constexpr int points = 30000;
		auto* track = new AutomationTrack(Engine::getSong());
		auto* clip = static_cast<AutomationClip*>(track->createClip(TimePos(0)));
		for (int tick = 0; tick < points; ++tick)
		{
			clip->getTimeMap()[tick] = AutomationNode(clip, tick % 2 == 0 ? static_cast<float>(tick) : -static_cast<float>(tick), tick);
		}

		int removed = -1;
		ThinWorker worker([&] { removed = clip->thin(0.f); });
		worker.setStackSize(1024 * 1024);
		worker.start();
		QVERIFY(worker.wait());

		QCOMPARE(removed, 0);
		QCOMPARE(clip->getTimeMap().size(), points);
	}

	void thinningStillRemovesRedundantPointsOfAFlatRun()
	{
		auto* track = new AutomationTrack(Engine::getSong());
		auto* clip = static_cast<AutomationClip*>(track->createClip(TimePos(0)));
		for (int tick = 0; tick < 50; ++tick) { clip->getTimeMap()[tick] = AutomationNode(clip, 0.f, tick); }
		QCOMPARE(clip->thin(0.f), 48);
		QCOMPARE(clip->getTimeMap().size(), 2);
	}

	void rampSettingsUseLockFreeAtomicStorage()
	{
		QVERIFY(AutomationClipRampSettingsTestAccess::usesLockFreeAtomicStorage());

		auto* track = new AutomationTrack(Engine::getSong());
		auto* clip = static_cast<AutomationClip*>(track->createClip(TimePos(0)));
		QVERIFY(!clip->sampleAccurate());

		clip->setProgressionType(AutomationClip::ProgressionType::Linear);
		QVERIFY(clip->sampleAccurate());
		clip->setRampSetting(AutomationClip::RampSetting::Off);
		QVERIFY(!clip->sampleAccurate());
		clip->setRampSetting(AutomationClip::RampSetting::On);
		QVERIFY(clip->sampleAccurate());
		clip->setRampSetting(AutomationClip::RampSetting::Default);
		clip->setProgressionType(AutomationClip::ProgressionType::Discrete);
		QVERIFY(!clip->sampleAccurate());
	}
};

QTEST_MAIN(AutomationThinTest)

#include "AutomationThinTest.moc"
