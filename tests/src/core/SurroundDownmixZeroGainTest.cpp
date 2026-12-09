/*
 * SurroundDownmixZeroGainTest.cpp - a stored zero downmix gain replays through its inverse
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

/*! cluster new-p11-31: a project may store a zero downmix gain
 *  (surround::loadMixer clamps saved linear gains to 0..), but toDb(0) is the
 *  -144 dB silence floor. The generated mixer.downmix_options transaction
 *  inverse (downmixArgs) must therefore be accepted and must restore exact
 *  zero, not be refused below an accepted -60 dB floor. */

#include <QtTest>

#include <QDomDocument>

#include "ControlRegistry.h"
#include "Engine.h"
#include "MixerSurround.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

bool ok(const QString& id, const QJsonObject& args)
{
	const ControlResult result = run(id, args);
	if (!result.ok) { qWarning("%s: %s", qPrintable(id), qPrintable(result.errorMessage)); }
	return result.ok;
}

//! Load exactly the stored state a saved project carries, via loadMixer.
surround::DownmixOptions loadStored(const QString& centre, const QString& surround, const QString& lfe, const QString& lfeOn)
{
	QDomDocument doc;
	QDomElement mixerElement = doc.createElement(QStringLiteral("mixer"));
	doc.appendChild(mixerElement);
	QDomElement downmix = doc.createElement(QStringLiteral("surrounddownmix"));
	downmix.setAttribute(QStringLiteral("centre"), centre);
	downmix.setAttribute(QStringLiteral("surround"), surround);
	downmix.setAttribute(QStringLiteral("lfe"), lfe);
	downmix.setAttribute(QStringLiteral("lfeon"), lfeOn);
	mixerElement.appendChild(downmix);
	surround::loadMixer(mixerElement);
	return surround::downmixOptions();
}

//! Move away from @a stored, replay the recorded transaction inverse, and
//! require it to be accepted and to restore @a stored exactly.
QJsonObject replayInverse(const surround::DownmixOptions& stored)
{
	const ControlResult moved = run(QStringLiteral("mixer.downmix_options"),
		{{QStringLiteral("center_db"), 0.0}, {QStringLiteral("surround_db"), 0.0}, {QStringLiteral("lfe"), !stored.lfeOn},
			{QStringLiteral("lfe_db"), 0.0}});
	if (!moved.ok) { QTest::qFail(qPrintable(moved.errorMessage), __FILE__, __LINE__); return {}; }
	const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
	if (tx == nullptr) { QTest::qFail("no transaction recorded", __FILE__, __LINE__); return {}; }
	const QJsonObject inverseArgs = tx->inverse.value(QStringLiteral("args")).toObject();
	const ControlResult replay = run(QStringLiteral("mixer.downmix_options"), inverseArgs);
	if (!replay.ok) { QTest::qFail(qPrintable(replay.errorMessage), __FILE__, __LINE__); return {}; }
	if (!(surround::downmixOptions() == stored)) { QTest::qFail("replayed inverse did not restore the stored gains", __FILE__, __LINE__); return {}; }
	return inverseArgs;
}

} // namespace

class SurroundDownmixZeroGainTest : public QObject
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

	void aZeroDownmixGainReplaysThroughItsInverse()
	{
		// Load exactly the stored state a zero-gain project carries.
		QDomDocument doc;
		QDomElement mixerElement = doc.createElement(QStringLiteral("mixer"));
		doc.appendChild(mixerElement);
		QDomElement downmix = doc.createElement(QStringLiteral("surrounddownmix"));
		downmix.setAttribute(QStringLiteral("centre"), QStringLiteral("0"));
		downmix.setAttribute(QStringLiteral("surround"), QStringLiteral("0"));
		downmix.setAttribute(QStringLiteral("lfe"), QStringLiteral("0"));
		downmix.setAttribute(QStringLiteral("lfeon"), QStringLiteral("1"));
		mixerElement.appendChild(downmix);
		surround::loadMixer(mixerElement);
		const surround::DownmixOptions zero = surround::downmixOptions();
		QVERIFY(zero.centre == 0.f && zero.surround == 0.f && zero.lfe == 0.f && zero.lfeOn);

		// Move away from zero. The recorded transaction inverse is
		// downmixArgs(zero): toDb(0) is the -144 dB silence floor, which the
		// command must accept. (__transaction is stripped from the result by
		// finishResult; the registry keeps the recorded inverse.)
		const ControlResult moved = run(QStringLiteral("mixer.downmix_options"),
			{{QStringLiteral("center_db"), 0.0}, {QStringLiteral("surround_db"), 0.0}, {QStringLiteral("lfe_db"), 0.0}});
		QVERIFY2(moved.ok, qPrintable(moved.errorMessage));
		const ControlRegistry::Transaction* tx = ControlRegistry::instance()->lastTransaction();
		QVERIFY(tx != nullptr);
		QCOMPARE(tx->command, QStringLiteral("mixer.downmix_options"));
		const QJsonObject inverse = tx->inverse;
		QCOMPARE(inverse.value(QStringLiteral("op")).toString(), QStringLiteral("mixer.downmix_options"));
		const QJsonObject inverseArgs = inverse.value(QStringLiteral("args")).toObject();
		QCOMPARE(inverseArgs.value(QStringLiteral("center_db")).toDouble(), -144.0);
		const ControlResult replay = run(QStringLiteral("mixer.downmix_options"), inverseArgs);
		QVERIFY2(replay.ok, qPrintable(replay.errorMessage));
		QVERIFY(surround::downmixOptions() == zero);

		// -144 dB directly is exact silence, still zero; below the floor is refused.
		QVERIFY(ok(QStringLiteral("mixer.downmix_options"), {{QStringLiteral("center_db"), -144.0}}));
		QVERIFY(surround::downmixOptions() == zero);
		QCOMPARE(run(QStringLiteral("mixer.downmix_options"), {{QStringLiteral("center_db"), -200.0}}).errorKind,
			ControlErrorKind::InvalidArgs);
		surround::resetMixer();
	}

	void theLoaderUpperBoundsReplayThroughTheirInverse()
	{
		// A zero gain alongside the loader's allowed maximums (centre and
		// surround 2, lfe 4): their dB values (~6.0206 / ~12.0412 dB) must not
		// be rejected by the command schema, and replay must be exact.
		const surround::DownmixOptions stored = loadStored(QStringLiteral("0"), QStringLiteral("2"), QStringLiteral("4"),
			QStringLiteral("1"));
		QVERIFY(stored.centre == 0.f && stored.surround == 2.f && stored.lfe == 4.f && stored.lfeOn);
		const QJsonObject inverseArgs = replayInverse(stored);
		QCOMPARE(inverseArgs.value(QStringLiteral("center_gain")).toDouble(), 0.0);
		QCOMPARE(inverseArgs.value(QStringLiteral("surround_gain")).toDouble(), 2.0);
		QCOMPARE(inverseArgs.value(QStringLiteral("lfe_gain")).toDouble(), 4.0);
		surround::resetMixer();
	}

	void verySmallPositiveGainsReplayExactly()
	{
		// Stored gains far below the -144 dB silence floor (1e-8 is -160 dB,
		// 1e-12 is -240 dB): replay must restore them exactly, not silence.
		const surround::DownmixOptions stored = loadStored(QStringLiteral("1e-8"), QStringLiteral("1e-12"),
			QStringLiteral("1e-8"), QStringLiteral("1"));
		QVERIFY(stored.centre == 1e-8f && stored.surround == 1e-12f && stored.lfe == 1e-8f && stored.lfeOn);
		QVERIFY(stored.centre > 0.f && stored.surround > 0.f && stored.lfe > 0.f);
		const QJsonObject inverseArgs = replayInverse(stored);
		QCOMPARE(inverseArgs.value(QStringLiteral("center_gain")).toDouble(), static_cast<double>(1e-8f));
		QCOMPARE(inverseArgs.value(QStringLiteral("surround_gain")).toDouble(), static_cast<double>(1e-12f));
		QCOMPARE(inverseArgs.value(QStringLiteral("lfe_gain")).toDouble(), static_cast<double>(1e-8f));
		surround::resetMixer();
	}
};

QTEST_MAIN(SurroundDownmixZeroGainTest)
#include "SurroundDownmixZeroGainTest.moc"
