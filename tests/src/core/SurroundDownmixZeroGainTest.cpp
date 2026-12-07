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
};

QTEST_MAIN(SurroundDownmixZeroGainTest)
#include "SurroundDownmixZeroGainTest.moc"
