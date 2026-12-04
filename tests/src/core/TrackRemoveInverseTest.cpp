/*
 * TrackRemoveInverseTest.cpp - the inverse track.remove reports can be replayed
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

/*! cluster 980: the transaction track.remove records said its inverse was the
 *  "operation" `recreate the track from its captured XML`, which is no command, so
 *  a client reading control.transactions could not replay it. The recreation is
 *  done by the undo step the call left on the ProjectJournal, so the record's
 *  inverse must name the command that runs that step (`control.undo`), with
 *  arguments that command accepts, and replaying it must bring the track back. */

#include <QtTest>

#include <QJsonArray>
#include <QJsonObject>

#include "ControlRegistry.h"
#include "ControlVocabulary.h"
#include "Engine.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

ControlResult run(const QString& id, const QJsonObject& args = {})
{
	return ControlRegistry::instance()->invoke(id, args);
}

//! The registry's newest recorded transaction for \a command.
QJsonObject newestTransaction(const QString& command)
{
	const QJsonArray records = ControlRegistry::instance()->transactions();
	for (int i = records.size() - 1; i >= 0; --i)
	{
		const QJsonObject record = records.at(i).toObject();
		if (record.value(QStringLiteral("command")).toString() == command) { return record; }
	}
	return {};
}

int trackCount() { return static_cast<int>(Engine::getSong()->tracks().size()); }

} // namespace

class TrackRemoveInverseTest : public QObject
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
		m_track = Track::create(Track::Type::Instrument, Engine::getSong());
		m_track->createClip(TimePos(0));
	}

	//! The recorded inverse is a registered command whose recorded arguments run it.
	void theReportedInverseIsACommandThatRestoresTheTrack()
	{
		const QString id = control::trackIdOf(m_track);
		QCOMPARE(trackCount(), 1);
		QVERIFY(run(QStringLiteral("track.remove"), {{QStringLiteral("track"), id}}).ok);
		QCOMPARE(trackCount(), 0);

		const QJsonObject tx = newestTransaction(QStringLiteral("track.remove"));
		QVERIFY(tx.value(QStringLiteral("reversible")).toBool());
		QVERIFY2(tx.value(QStringLiteral("step")).toDouble() > 0, "no undo step is referenced");
		const QJsonObject inverse = tx.value(QStringLiteral("inverse")).toObject();
		const QString op = inverse.value(QStringLiteral("op")).toString();
		QVERIFY2(ControlRegistry::instance()->hasCommand(op), qPrintable(QStringLiteral("inverse op is no command: ") + op));

		const ControlResult replayed = run(op, inverse.value(QStringLiteral("args")).toObject());
		QVERIFY2(replayed.ok, qPrintable(replayed.errorMessage));
		QCOMPARE(trackCount(), 1);
		QCOMPARE(static_cast<int>(Engine::getSong()->tracks().front()->getClips().size()), 1);
	}

private:
	Track* m_track = nullptr;
};

QTEST_MAIN(TrackRemoveInverseTest)
#include "TrackRemoveInverseTest.moc"
