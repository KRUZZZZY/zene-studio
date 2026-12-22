/*
 * MixerCrossfaderPositionTest.cpp - a crossfader position that is not a number is refused, not stored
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

//! Luna cluster new-p22-34. std::clamp(NaN, -1, 1) returns NaN - both of its comparisons are false - so
//! mixer.crossfader's 'position' was stored as a NaN before this fix; an infinity was clamped into an end
//! of travel as if the caller had asked for that end. A position that is not a number is now refused with
//! invalid_args: it leaves the fader where it found it, applies no 'side' that came with it and records no
//! undo step. A finite position beyond the travel still clamps to its end, which is what the fader did
//! before the fix and what the args schema (a bare number, no minimum/maximum) admits.
//!
//! The command is the remaining way into the store: MixerOptions::setCrossfader clamps with the same
//! std::clamp, and project loading already refuses a stored non-finite value (loadingNanCrossfaderUsesCentre
//! in MixerToolsTest.cpp keeps that covered), so a NaN could only enter by this command.

#include <QtTest>

#include <cmath>
#include <limits>

#include <QJsonArray>

#include "AudioDevice.h"
#include "AudioEngine.h"
#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Mixer.h"
#include "MixerOptions.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

MixerChannel* channel(int index) { return Engine::mixer()->mixerChannel(index); }

QString ch(int index) { return control::channelIdOf(channel(index)); }

QJsonObject crossfaderPosition(double position)
{
	return {{QStringLiteral("position"), position}};
}

int transactionCount()
{
	return run(QStringLiteral("control.transactions")).result.value(QStringLiteral("count")).toInt();
}

//! The newest recorded transaction (the stream a client reads), or empty.
QJsonObject lastTransaction()
{
	const QJsonArray records = run(QStringLiteral("control.transactions")).result.value(QStringLiteral("transactions")).toArray();
	return records.isEmpty() ? QJsonObject() : records.last().toObject();
}

} // namespace

class MixerCrossfaderPositionTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::audioEngine()->audioDev()->stopProcessing();  // nothing here renders: the fader value is read directly
		while (Engine::mixer()->numChannels() <= 2) { Engine::mixer()->createChannel(); }
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	//! A NaN is not a place on the fader: it is refused, the position it found stays, and a refused call is
	//! no undo step (before the fix the NaN was stored and the call succeeded).
	void aNanCrossfaderPositionIsRefused()
	{
		MixerOptions& options = MixerOptions::instance();
		options.setCrossfader(0.25f);
		const int stepsBefore = transactionCount();
		const ControlResult refused = run(QStringLiteral("mixer.crossfader"),
			crossfaderPosition(std::numeric_limits<double>::quiet_NaN()));
		const float kept = options.crossfader();
		QVERIFY(!refused.ok);
		QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		QVERIFY(std::isfinite(kept));
		QCOMPARE(kept, 0.25f);
		QCOMPARE(transactionCount(), stepsBefore);
	}

	//! The same clamp turns an infinity into an end of travel as if it had been a request. A non-finite
	//! position is refused instead, and a channel that came with it keeps the side it had.
	void anInfiniteCrossfaderPositionIsRefused()
	{
		MixerOptions& options = MixerOptions::instance();
		options.setCrossfader(-0.5f);
		channel(2)->m_crossfadeSideModel.setValue(0);
		for (const double position : {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()})
		{
			const ControlResult refused = run(QStringLiteral("mixer.crossfader"),
				{{QStringLiteral("position"), position}, {QStringLiteral("channel"), ch(2)},
					{QStringLiteral("side"), QStringLiteral("A")}});
			QVERIFY(!refused.ok);
			QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
		}
		QCOMPARE(options.crossfader(), -0.5f);
		QCOMPARE(channel(2)->m_crossfadeSideModel.value(), 0);
	}

	//! The check must not narrow what the fader already accepted: a finite position beyond the travel still
	//! clamps to its end, and a call without 'position' still only reports.
	void aFiniteCrossfaderPositionBeyondTheTravelStillClamps()
	{
		MixerOptions& options = MixerOptions::instance();
		const ControlResult high = run(QStringLiteral("mixer.crossfader"), crossfaderPosition(3.5));
		const float atTheHighEnd = options.crossfader();
		const ControlResult low = run(QStringLiteral("mixer.crossfader"), crossfaderPosition(-3.5));
		const float atTheLowEnd = options.crossfader();
		const ControlResult report = run(QStringLiteral("mixer.crossfader"));
		options.setCrossfader(0.f);
		QVERIFY2(high.ok, qPrintable(high.errorMessage));
		QCOMPARE(atTheHighEnd, 1.f);
		QVERIFY2(low.ok, qPrintable(low.errorMessage));
		QCOMPARE(atTheLowEnd, -1.f);
		QVERIFY2(report.ok, qPrintable(report.errorMessage));
		QCOMPARE(report.result.value(QStringLiteral("position")).toDouble(), -1.0);
	}

	//! Cluster 5715: a mutating crossfader call must return transaction metadata, so a caller can
	//! read its before-state and reversibility from the response (via control.transactions)
	//! instead of only the handler's empty fallback record. A report-only call records nothing.
	void aMutatingCrossfaderCallRecordsItsTransaction()
	{
		MixerOptions& options = MixerOptions::instance();
		options.setCrossfader(0.f);
		const ControlResult moved = run(QStringLiteral("mixer.crossfader"), crossfaderPosition(0.5));
		const float atHalf = options.crossfader();
		const QJsonObject record = lastTransaction();
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));
		QCOMPARE(atHalf, 0.5f);
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("mixer.crossfader"));
		QVERIFY2(!record.value(QStringLiteral("before")).toObject().isEmpty(),
			"a mutating mixer.crossfader must record its before-state (cluster 5715)");
		QCOMPARE(record.value(QStringLiteral("before")).toObject().value(QStringLiteral("position")).toDouble(), 0.0);
		QCOMPARE(record.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(),
			QStringLiteral("control.undo"));
		QVERIFY(record.value(QStringLiteral("reversible")).toBool());
		QCOMPARE(record.value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("action checkpoint: the recorded undo step puts the previous crossfader position back"));

		// A report-only call changes nothing and must leave no new record.
		const int stepsBefore = transactionCount();
		QVERIFY(run(QStringLiteral("mixer.crossfader")).ok);
		QCOMPARE(transactionCount(), stepsBefore);
		options.setCrossfader(0.f);
	}

	//! The 'side' half of the same command: naming a channel's side is the same one undo step's
	//! other branch, and its before-state must say which side the channel was on.
	void aCrossfaderSideCallRecordsItsTransaction()
	{
		channel(2)->m_crossfadeSideModel.setValue(0);
		const ControlResult sided = run(QStringLiteral("mixer.crossfader"),
			{{QStringLiteral("channel"), ch(2)}, {QStringLiteral("side"), QStringLiteral("A")}});
		const int sideAfter = channel(2)->m_crossfadeSideModel.value();
		const QJsonObject record = lastTransaction();
		QVERIFY2(sided.ok, qPrintable(sided.errorMessage));
		QCOMPARE(sideAfter, 1);
		QCOMPARE(record.value(QStringLiteral("command")).toString(), QStringLiteral("mixer.crossfader"));
		QCOMPARE(record.value(QStringLiteral("before")).toObject().value(QStringLiteral("channel")).toString(), ch(2));
		QCOMPARE(record.value(QStringLiteral("before")).toObject().value(QStringLiteral("side")).toString(),
			QStringLiteral("none"));
		QCOMPARE(record.value(QStringLiteral("inverse")).toObject().value(QStringLiteral("op")).toString(),
			QStringLiteral("control.undo"));
		QVERIFY(record.value(QStringLiteral("reversible")).toBool());
		QCOMPARE(record.value(QStringLiteral("mechanism")).toString(),
			QStringLiteral("action checkpoint: the recorded undo step puts the previous crossfader position and side back"));
		channel(2)->m_crossfadeSideModel.setValue(0);
	}
};

QTEST_MAIN(MixerCrossfaderPositionTest)
#include "MixerCrossfaderPositionTest.moc"
