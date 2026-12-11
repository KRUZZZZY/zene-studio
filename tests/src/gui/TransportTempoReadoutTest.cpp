/*
 * TransportTempoReadoutTest.cpp - the header tempo readout follows the tempo map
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

/*! gui-1211: the header's tempo readout. With an ACTIVE tempo map the readout names the
 *  tempo in force AT THE PLAY HEAD (Song::tempoAtTick at the play position - the same
 *  answer transport.tempo_map_get publishes as tempo_at_position), not the project's
 *  global tempo: a 100 BPM event at bar 2 shows 100 once the play head is past it, and
 *  the global value again before it or once the map is switched off. Without an active
 *  map the readout is exactly what it was: the global tempo model, still editable
 *  (drag/scroll/type) as before - here proved by a wheel step moving the global model
 *  and the readout following it via the model signal. */

#include <QtTest>

#include <QWheelEvent>

#include "ControlRegistry.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "TransportReadouts.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = QJsonObject())
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! Tick 384 is bar 2's first tick in 4/4 (DefaultTicksPerBar = 192 per quarter? no:
//! 4/4 bar = 768 ticks); the bar-2 event the finding added sits at its first tick.
constexpr tick_t kBar2Tick = 768;
constexpr int kGlobalTempo = 128;
constexpr int kMappedTempo = 100;

void addBar2TempoEvent()
{
	const ControlResult added = run(QStringLiteral("transport.tempo_map_add"),
		{{QStringLiteral("tick"), static_cast<qint64>(kBar2Tick)},
			{QStringLiteral("bpm"), kMappedTempo}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
}

//! The play head the readout reads: the current mode's timeline, moved deterministically.
void seekTo(tick_t ticks)
{
	Engine::getSong()->setPlayPos(ticks, Song::PlayMode::Song);
	Engine::getSong()->setPlayPos(ticks, Song::PlayMode::None);
}

} // namespace

class TransportTempoReadoutTest : public QObject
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

	void init()
	{
		Engine::getSong()->clearProject();
		Engine::projectJournal()->clearJournal();
		ControlRegistry::instance()->clearTransactions();
		Engine::getSong()->tempoModel().setValue(kGlobalTempo);
		seekTo(0);
	}

	//! A wheel step over the tempo field still edits the GLOBAL tempo model (the
	//! pre-tempo-map editing contract), and the readout follows the model change.
	void theTempoFieldStillEditsTheGlobalTempo()
	{
		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QVERIFY(field != nullptr);
		QCOMPARE(field->valueText(), QStringLiteral("128"));

		const QPointF where(field->rect().center());
		QWheelEvent up(where, where, QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
			Qt::NoScrollPhase, false);
		QApplication::sendEvent(field, &up);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo + 1);
		QCOMPARE(field->valueText(), QStringLiteral("129"));
	}

	//! The finding: an active 100 BPM event at bar 2, play head past it (3.2.4), and the
	//! header still says the global 128. The readout must name the mapped tempo.
	void theReadoutShowsTheMappedTempoPastTheEvent()
	{
		addBar2TempoEvent();

		TransportReadouts readouts;
		ReadoutField* field = readouts.tempo();
		QVERIFY(field != nullptr);
		// Before the event the global tempo is in force (docs/TEMPO-MAP.md decision 2).
		QCOMPARE(field->valueText(), QStringLiteral("128"));

		seekTo(kBar2Tick + 384);  // inside bar 2's second half, past the event
		readouts.tick();
		QCOMPARE(field->valueText(), QStringLiteral("100"));
		// The list the finding saw: the event is there, and the engine's own answer at
		// the play head agrees with what the header now shows.
		QCOMPARE(Engine::getSong()->tempoAtTick(kBar2Tick + 384), kMappedTempo);
		QCOMPARE(Engine::getSong()->tempoModel().value(), kGlobalTempo);
	}

	//! Switching the map off hands the readout back to the global tempo, even past the
	//! event's tick - the map's own rule (an inactive map answers the global tempo).
	void switchingTheMapOffRestoresTheGlobalTempo()
	{
		addBar2TempoEvent();
		seekTo(kBar2Tick + 384);

		TransportReadouts readouts;
		QCOMPARE(readouts.tempo()->valueText(), QStringLiteral("100"));

		const ControlResult off = run(QStringLiteral("transport.tempo_map_set_active"),
			{{QStringLiteral("active"), false}});
		QVERIFY2(off.ok, qPrintable(off.errorMessage));
		readouts.tick();
		QCOMPARE(readouts.tempo()->valueText(), QStringLiteral("128"));
	}
};

QTEST_MAIN(TransportTempoReadoutTest)
#include "TransportTempoReadoutTest.moc"
