/*
 * ReversibilityRecordBoundsTest.cpp - the transaction RECORD's byte bound (SPEC
 *                                     A16 deliverable 2), held to account where
 *                                     the newest record alone is bigger than the
 *                                     whole cap.
 *
 * The contract (docs/A16-REVERSIBILITY.md, "Bounds, eviction, and what happens at
 * the cap"): the registry retains at most MaxTransactionBytes of serialised
 * before-state plus inverse descriptor plus mechanism, evicting FIFO so the
 * newest record - the one control.undo reads - is never the one dropped. Those
 * two rules meet when ONE record is larger than the whole budget: it cannot be
 * evicted (it is the newest) and it cannot be kept whole (the cap is on what is
 * retained), so it is BOUNDED - its payload is replaced by a marker naming the
 * bytes that were not retained, and the record says so on the wire.
 *
 * The producer is a production command, not a fabricated record: automation.clear
 * puts every point of the clip in `before.points` AND again in
 * `inverse.points_before`, so a clip with enough points is one step whose record is
 * bigger than MaxTransactionBytes. The second test is the other half of the same
 * bound (an inverse that is over the cap on its own), driven through the registry's
 * own append API because no shipped command writes one.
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

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include "AutomationClip.h"
#include "ControlAutomationSupport.h"
#include "ControlDeviceSupport.h"
#include "ControlEdit.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "ReversibilityTestSupport.h"
#include "TimePos.h"
#include "Track.h"
#include "TripleOscillator.h"

using namespace lmms;
using namespace revtest;

class ReversibilityRecordBoundsTest : public QObject
{
	Q_OBJECT
private slots:

	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	/*! Cluster 5020: the record byte cap bounds what the registry RETAINS, and the
	 *  newest record is never evicted (`control.undo` reads it), so a record that is
	 *  larger than the whole budget ON ITS OWN has to be BOUNDED instead of kept
	 *  whole - otherwise `retained_bytes` sits above `cap_bytes` for as long as that
	 *  record is the newest, and the stated total is a lie.
	 */
	void anOversizedRecordIsBoundedAndTheNewestRecordSurvives()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const QString trackId = instrumentTrackWithCompiledInSynth();
		QVERIFY2(!trackId.isEmpty(), "this build put no instrument on the track, so no automation clip can be driven");
		QString parameterId;
		double minValue = 0.0;
		double maxValue = 0.0;
		QVERIFY2(firstParameterOf(registry, trackId, &parameterId, &minValue, &maxValue),
			qPrintable(trackId + " exposes no automatable parameter"));
		QVERIFY2(maxValue > minValue, "the parameter has no range, so no point can be written");
		const QJsonObject where{{QStringLiteral("track"), trackId},
			{QStringLiteral("parameter"), parameterId}};
		ControlTarget target;
		control::AutomationParameter parameter;
		ControlResult error;
		QVERIFY2(control::resolveAutomationParameter(where, &target, &parameter, &error),
			qPrintable(error.errorMessage));

		const double mid = minValue + 0.5 * (maxValue - minValue);
		const ControlResult created = run(QStringLiteral("automation.add_point"),
			QJsonObject{{QStringLiteral("track"), trackId}, {QStringLiteral("parameter"), parameterId},
				{QStringLiteral("ticks"), 0}, {QStringLiteral("value"), mid}});
		QVERIFY2(created.ok, qPrintable(created.errorMessage));
		AutomationClip* clip = control::existingAutomationClip(parameter.model);
		QVERIFY2(clip != nullptr, "the automation clip the command created is not in the song");
		QCOMPARE(static_cast<int>(clip->getTimeMap().size()), 1);

		// Points until TWO copies of the point list are over the cap while ONE copy
		// is still under it: that is the state the finding describes (the record is
		// bigger than the whole budget) while the inverse - the half the fix keeps -
		// fits. No wall clock is involved: the count comes from the measured size.
		const float raw = parameter.model->inverseScaledValue(static_cast<float>(mid));
		int points = 0;
		int twoCopies = 0;
		while (twoCopies <= control::MaxTransactionBytes && points < 4000)
		{
			for (int i = 0; i < 50; ++i) { clip->putValue(TimePos(1 + points + i), raw, false, true); }
			points += 50;
			twoCopies = 2 * QJsonDocument(control::automationPointsJson(clip, parameter.model))
				.toJson(QJsonDocument::Compact).size();
		}
		QVERIFY2(twoCopies > control::MaxTransactionBytes && points < 4000,
			qPrintable(QStringLiteral("a %1-point clip records %2 bytes, which does not exceed the %3-byte cap")
				.arg(points + 1).arg(twoCopies).arg(control::MaxTransactionBytes)));
		QVERIFY2(twoCopies / 2 < control::MaxTransactionBytes,
			qPrintable(QStringLiteral("one copy of the point list is %1 bytes, so this fixture cannot tell the "
				"\"before-state dropped\" case from the \"inverse dropped\" one").arg(twoCopies / 2)));

		const ControlResult cleared = run(QStringLiteral("automation.clear"), where);
		QVERIFY2(cleared.ok, qPrintable(cleared.errorMessage));
		QCOMPARE(static_cast<int>(clip->getTimeMap().size()), 0);

		// THE DEFECT: the registry reported more retained bytes than its own cap.
		const QJsonObject report = run(QStringLiteral("control.transactions")).result;
		QCOMPARE(report.value(QStringLiteral("cap_bytes")).toInt(), control::MaxTransactionBytes);
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt() <= control::MaxTransactionBytes,
			qPrintable(QStringLiteral("one automation.clear over %1 points left the record list at %2 bytes "
				"against its own %3-byte cap").arg(points + 1)
				.arg(report.value(QStringLiteral("retained_bytes")).toInt())
				.arg(control::MaxTransactionBytes)));

		// The newest record is still there, it is inside the cap, it kept the step
		// serial an undo needs, and it says out loud what could not be retained.
		const QJsonObject record = stateOf(QStringLiteral("automation.clear"));
		ControlRegistry::Transaction measured;
		measured.command = record.value(QStringLiteral("command")).toString();
		measured.before = record.value(QStringLiteral("before")).toObject();
		measured.inverse = record.value(QStringLiteral("inverse")).toObject();
		measured.mechanism = record.value(QStringLiteral("mechanism")).toString();
		QCOMPARE(record.value(QStringLiteral("bytes")).toInt(), control::serialisedRecordBytes(measured));
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("automation.clear"));
		const QJsonObject before = record.value(QStringLiteral("before")).toObject();
		QVERIFY2(before.value(QStringLiteral("state_not_retained")).toBool(),
			qPrintable(QStringLiteral("the oversized before-state was kept, or dropped without saying so: %1")
				.arg(QString::fromUtf8(QJsonDocument(record).toJson(QJsonDocument::Compact)).left(400))));
		const int requested = before.value(QStringLiteral("requested_bytes")).toInt();
		QVERIFY2(requested > control::MaxTransactionBytes,
			qPrintable(QStringLiteral("this fixture recorded %1 bytes, which the cap never had to bound").arg(requested)));
		QVERIFY2(record.value(QStringLiteral("bytes")).toInt() <= control::MaxTransactionBytes,
			qPrintable(QStringLiteral("the retained record is %1 bytes, over the %2-byte cap")
				.arg(record.value(QStringLiteral("bytes")).toInt()).arg(control::MaxTransactionBytes)));
		QVERIFY2(record.value(QStringLiteral("step")).toDouble() > 0,
			"the bounded record lost the step serial control.undo identifies its journal step by");

		// The step is still ONE honest undo: its inverse is the journal, and one
		// control.undo puts every point back.
		QCOMPARE(record.value(QStringLiteral("reversible")).toBool(), true);
		REV_UNDO_OR_FAIL();
		QCOMPARE(static_cast<int>(clip->getTimeMap().size()), points + 1);
	}

	void mechanismTextIsIncludedAtTheCap()
	{
		ControlRegistry::Transaction tx;
		tx.command = QStringLiteral("a16.boundary");
		tx.before = QJsonObject{{QStringLiteral("blob"), QString(control::MaxTransactionBytes, QLatin1Char('b'))}};
		tx.inverse = QJsonObject{{QStringLiteral("blob"), QString()}};
		ControlRegistry::Transaction bounded = tx;
		bounded.before = QJsonObject{{QStringLiteral("state_not_retained"), true},
			{QStringLiteral("requested_bytes"), 300000}, {QStringLiteral("cap_bytes"), control::MaxTransactionBytes}};
		const int room = control::MaxTransactionBytes - control::serialisedRecordBytes(bounded);
		tx.inverse = QJsonObject{{QStringLiteral("blob"), QString(room, QLatin1Char('x'))}};
		ControlRegistry::instance()->recordTransaction(tx);
		const QJsonObject record = stateOf(tx.command);
		bounded.before = record.value(QStringLiteral("before")).toObject();
		bounded.inverse = record.value(QStringLiteral("inverse")).toObject();
		bounded.mechanism = record.value(QStringLiteral("mechanism")).toString();
		QVERIFY(control::serialisedRecordBytes(bounded) <= control::MaxTransactionBytes);
		QCOMPARE(record.value(QStringLiteral("bytes")).toInt(), control::serialisedRecordBytes(bounded));
	}

	/*! The other half of the same bound: when even the inverse descriptor is larger
	 *  than the whole cap it cannot be kept either - and a record whose inverse WAS
	 *  the way back (`applies: command`) must stop claiming reversibility, or
	 *  control.undo would report a record it can no longer dispatch. Driven through
	 *  the registry's own append API (public), because no shipped command writes a
	 *  record whose inverse alone is over the whole cap.
	 */
	void aRecordWhoseInverseAloneExceedsTheCapIsNotReportedReversible()
	{
		ControlRegistry::Transaction tx;
		tx.command = QStringLiteral("a16.oversized_inverse");
		tx.cls = QStringLiteral("true_inverse");
		tx.before = QJsonObject{{QStringLiteral("target"), QStringLiteral("a16")}};
		tx.inverse = QJsonObject{
			{QStringLiteral("op"), QStringLiteral("project.restore_revision")},
			{QStringLiteral("applies"), QStringLiteral("command")},
			{QStringLiteral("args"), QJsonObject{{QStringLiteral("blob"),
				QString(2 * control::MaxTransactionBytes, QLatin1Char('x'))}}}};
		tx.reversible = true;
		tx.mechanism = QStringLiteral("snapshot: the recorded revision is restored through the journal");
		ControlRegistry::instance()->recordTransaction(tx);

		const QJsonObject report = run(QStringLiteral("control.transactions")).result;
		QVERIFY2(report.value(QStringLiteral("retained_bytes")).toInt() <= control::MaxTransactionBytes,
			qPrintable(QStringLiteral("an oversized inverse left the record list at %1 bytes against the "
				"%2-byte cap").arg(report.value(QStringLiteral("retained_bytes")).toInt())
				.arg(control::MaxTransactionBytes)));

		const QJsonObject record = stateOf(QStringLiteral("a16.oversized_inverse"));
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("a16.oversized_inverse"));
		QVERIFY2(record.value(QStringLiteral("bytes")).toInt() <= control::MaxTransactionBytes,
			qPrintable(QStringLiteral("the retained record is %1 bytes").arg(record.value(QStringLiteral("bytes")).toInt())));
		QVERIFY2(record.value(QStringLiteral("inverse")).toObject()
				.value(QStringLiteral("state_not_retained")).toBool(),
			qPrintable(QStringLiteral("the oversized inverse was kept, or dropped without saying so: %1")
				.arg(QString::fromUtf8(QJsonDocument(record).toJson(QJsonDocument::Compact)).left(400))));
		QCOMPARE(record.value(QStringLiteral("reversible")).toBool(), false);
	}

private:
	//! An instrument track whose instrument is a TripleOscillator COMPILED INTO this
	//! test (tests/CMakeLists.txt, the MpeSynthExpressionTest shape), not one loaded
	//! from a plug-in module: a test host cannot load those modules on every platform
	//! (on Windows their import descriptor names zene.exe, which a test host is not),
	//! and the fixture needs a real automatable parameter there as much as here.
	//! track.add hands the Track* back through the commands' own resolver, so the id
	//! is the one automation.get_state reports the parameter under.
	static QString instrumentTrackWithCompiledInSynth()
	{
		const QString trackId = addTrack();
		if (trackId.isEmpty()) { return QString(); }
		ControlResult error;
		auto* track = dynamic_cast<InstrumentTrack*>(control::resolveTrack(trackId, &error));
		if (track == nullptr) { return QString(); }
		auto* synth = new TripleOscillator(track);
		track->setInstrumentForTest(synth);
		return track->instrument() == synth ? trackId : QString();
	}

	//! The first automatable device parameter of \a trackId, as automation.get_state
	//! reports it: its wire id and its range. False when the track exposes none (a
	//! DummyInstrument does not).
	static bool firstParameterOf(ControlRegistry* registry, const QString& trackId,
		QString* parameterId, double* minValue, double* maxValue)
	{
		const ControlResult state = registry->invoke(QStringLiteral("automation.get_state"),
			QJsonObject{{QStringLiteral("track"), trackId}});
		if (!state.ok) { return false; }
		for (const QJsonValue& t : state.result.value(QStringLiteral("tracks")).toArray())
		{
			const QJsonObject track = t.toObject();
			for (const QJsonValue& p : track.value(QStringLiteral("parameters")).toArray())
			{
				const QJsonObject parameter = p.toObject();
				const QString id = parameter.value(QStringLiteral("id")).toString();
				if (id.isEmpty()) { continue; }
				*parameterId = id;
				*minValue = parameter.value(QStringLiteral("min")).toDouble();
				*maxValue = parameter.value(QStringLiteral("max")).toDouble();
				return true;
			}
		}
		return false;
	}
};

QTEST_GUILESS_MAIN(ReversibilityRecordBoundsTest)
#include "ReversibilityRecordBoundsTest.moc"
