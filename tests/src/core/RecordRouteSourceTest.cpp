/*
 * RecordRouteSourceTest.cpp - record.route_source: arguments given without
 *                              'source' change the current tap, not nothing.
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

#include <QJsonObject>
#include <QScopeGuard>

#include "ControlRegistry.h"
#include "Engine.h"
#include "Mixer.h"
#include "RecorderTaps.h"

using namespace lmms;

class RecordRouteSourceTest : public QObject
{
	Q_OBJECT

	//! record.route_source on route 0 with exactly @a fields (plus the route).
	static ControlResult run(const QJsonObject& fields)
	{
		QJsonObject args = fields;
		args.insert(QStringLiteral("route"), 0);
		return ControlRegistry::instance()->invoke(QStringLiteral("record.route_source"), args);
	}

	//! mixer.add_channel: the new channel's "ch-<n>" id.
	static QString addChannel()
	{
		const ControlResult added = ControlRegistry::instance()->invoke(QStringLiteral("mixer.add_channel"));
		return added.ok ? added.result.value(QStringLiteral("channel")).toString() : QString();
	}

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

	//! new-p23-19: without 'source' the tap fields change the current tap; they are not dropped.
	void omittedSourceAppliesTheOtherFields()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const auto resetRoute = qScopeGuard([] { run({{QStringLiteral("source"), QStringLiteral("input")}}); });
		const QString a = addChannel();
		const QString b = addChannel();
		QVERIFY(!a.isEmpty() && !b.isEmpty());
		QVERIFY2(run({{QStringLiteral("source"), QStringLiteral("channel")}, {QStringLiteral("channel"), a},
			{QStringLiteral("tap"), QStringLiteral("post_fader")}}).ok, "route_source channel failed");

		const ControlResult retap = run({{QStringLiteral("tap"), QStringLiteral("pre_fx")}});
		QVERIFY2(retap.ok, qPrintable(retap.errorMessage));
		QCOMPARE(retap.result.value(QStringLiteral("tap")).toString(), QStringLiteral("pre_fx"));
		QCOMPARE(recordertaps::get(0).point, static_cast<int>(SidechainTapPoint::PreFx));
		QCOMPARE(QStringLiteral("ch-%1").arg(recordertaps::get(0).channelId), a);

		const ControlResult rechannel = run({{QStringLiteral("channel"), b}});
		QVERIFY2(rechannel.ok, qPrintable(rechannel.errorMessage));
		QCOMPARE(QStringLiteral("ch-%1").arg(recordertaps::get(0).channelId), b);
		QCOMPARE(recordertaps::get(0).point, static_cast<int>(SidechainTapPoint::PreFx));
		QCOMPARE(recordertaps::get(0).side, 0);

		const ControlResult resider = run({{QStringLiteral("side"), QStringLiteral("right")}});
		QVERIFY2(resider.ok, qPrintable(resider.errorMessage));
		QCOMPARE(recordertaps::get(0).side, 1);

		// One undo step per change, each putting back exactly its own field.
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(recordertaps::get(0).side, 0);
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(QStringLiteral("ch-%1").arg(recordertaps::get(0).channelId), a);
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(recordertaps::get(0).point, static_cast<int>(SidechainTapPoint::PostFader));
	}

	//! new-p23-19: a field the current tap cannot take is refused, not dropped; a no-op is no undo step.
	void omittedSourceRefusesAFieldTheTapCannotTake()
	{
		ControlRegistry* registry = ControlRegistry::instance();
		const auto resetRoute = qScopeGuard([] { run({{QStringLiteral("source"), QStringLiteral("input")}}); });
		QVERIFY(run({{QStringLiteral("source"), QStringLiteral("input")}}).ok);
		const QString a = addChannel();
		QVERIFY(!a.isEmpty());

		const ControlResult channelOnInput = run({{QStringLiteral("channel"), a}});
		QVERIFY2(!channelOnInput.ok, "channel without a channel source claimed success");
		QCOMPARE(channelOnInput.errorKind, ControlErrorKind::InvalidArgs);
		const ControlResult tapOnInput = run({{QStringLiteral("tap"), QStringLiteral("pre_fx")}});
		QVERIFY(!tapOnInput.ok);
		QCOMPARE(tapOnInput.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(recordertaps::get(0).source, recordertaps::Source::Input);

		QVERIFY(run({{QStringLiteral("source"), QStringLiteral("master")}}).ok);
		const ControlResult same = run({{QStringLiteral("side"), QStringLiteral("left")}});
		QVERIFY2(same.ok, qPrintable(same.errorMessage));
		// If the no-op had recorded a step, this undo would restore master instead of input.
		QVERIFY(registry->invoke(QStringLiteral("control.undo")).ok);
		QCOMPARE(recordertaps::get(0).source, recordertaps::Source::Input);

		QVERIFY(run({{QStringLiteral("source"), QStringLiteral("channel")}, {QStringLiteral("channel"), a}}).ok);
		const ControlResult unknown = run({{QStringLiteral("channel"), QStringLiteral("ch-999999")}});
		QVERIFY2(!unknown.ok, "an unknown channel was accepted");
		QCOMPARE(QStringLiteral("ch-%1").arg(recordertaps::get(0).channelId), a);
	}
};

QTEST_GUILESS_MAIN(RecordRouteSourceTest)

#include "RecordRouteSourceTest.moc"
