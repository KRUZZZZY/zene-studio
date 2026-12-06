/*
 * SessionTransportBarTest.cpp - the clip launcher's Follow Actions / arrangement-record row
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

/*! Each control runs its command and the row reads the engine back: Follow Actions sets the
 *  session-wide switch (session.follow_get_state follows), Record to arrangement arms the recorder
 *  (session.arrangement_record_status follows), a change made over the socket shows on refresh, and
 *  Land is disabled while nothing is recorded. */

#include <QtTest>

#include <QJsonObject>
#include <QLabel>
#include <QToolButton>

#include "ControlRegistry.h"
#include "Engine.h"
#include "SessionArrangementRecorder.h"
#include "SessionTransportBar.h"
#include "Song.h"

using namespace lmms;
using namespace lmms::gui;

namespace
{

QToolButton* controlFor(SessionTransportBar& bar, const char* command)
{
	for (QToolButton* b : bar.findChildren<QToolButton*>())
	{
		if (b->property("controlCommand").toString() == QLatin1String(command)) { return b; }
	}
	return nullptr;
}

QJsonObject state(const char* command)
{
	return ControlRegistry::instance()->invoke(QString::fromLatin1(command), QJsonObject{}).result;
}

//! The refusal line this row shows a person, verbatim (`say()`): the label it is announced
//! under, found by that role so the recorded count beside it is not read as part of it.
QString refusalLine(SessionTransportBar& bar)
{
	for (QLabel* label : bar.findChildren<QLabel*>())
	{
		if (label->accessibleName() == QLatin1String("Last refused command")) { return label->text(); }
	}
	return QString();
}

//! True when @a text names @a control and carries neither a command id nor a snake_case key:
//! the shape T04 asks of a refusal a person reads in this row.
bool saysControlNotKey(const QString& text, const char* control)
{
	return text.contains(QLatin1String(control)) && !text.contains(QStringLiteral("session."))
		&& !text.contains(QStringLiteral("_"));
}

} // namespace

class SessionTransportBarTest : public QObject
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
		ControlRegistry::instance()->invoke(QStringLiteral("session.arrangement_record_arm"), {{QStringLiteral("armed"), false}});
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void theRowRunsItsCommandsAndFollowsTheEngine()
	{
		SessionTransportBar bar;
		QToolButton* follow = controlFor(bar, "session.set_follow_actions");
		QToolButton* record = controlFor(bar, "session.arrangement_record_arm");
		QToolButton* land = controlFor(bar, "session.arrangement_record_land");
		QVERIFY(follow && record && land && controlFor(bar, "session.back_to_arrangement"));

		const bool followBefore = state("session.follow_get_state").value(QStringLiteral("follow_actions_enabled")).toBool();
		QCOMPARE(follow->isChecked(), followBefore);
		follow->click();
		QCOMPARE(state("session.follow_get_state").value(QStringLiteral("follow_actions_enabled")).toBool(), !followBefore);

		QVERIFY(!record->isChecked());
		record->click();
		QVERIFY(state("session.arrangement_record_status").value(QStringLiteral("armed")).toBool());
		QVERIFY(!land->isEnabled());  // nothing recorded yet

		// Disarmed over the socket: the row shows it on its next refresh.
		ControlRegistry::instance()->invoke(QStringLiteral("session.arrangement_record_arm"), {{QStringLiteral("armed"), false}});
		bar.refresh();
		QVERIFY(!record->isChecked());
		follow->click();  // back to where it was
		QCOMPARE(state("session.follow_get_state").value(QStringLiteral("follow_actions_enabled")).toBool(), followBefore);
	}

	//! Land refuses while a recorded launch has not stopped, and says why. The row threw that
	//! message away, so the button that did nothing at all was the whole of what the user saw.
	void aRefusedButtonSaysWhy()
	{
		SessionTransportBar bar;
		QToolButton* record = controlFor(bar, "session.arrangement_record_arm");
		QToolButton* land = controlFor(bar, "session.arrangement_record_land");
		QVERIFY(record && land);
		record->click();  // arm, so the recorder takes what is pushed below
		QVERIFY(state("session.arrangement_record_status").value(QStringLiteral("armed")).toBool());
		// A launch with no stop yet: the audio thread would push this while performing.
		QVERIFY(Engine::getSong()->sessionScheduler().arrangementRecorder().recordStart(0, 0, 0));
		bar.refresh();
		QVERIFY(land->isEnabled());  // something is recorded now
		land->click();

		QStringList shown;
		for (QLabel* label : bar.findChildren<QLabel*>())
		{
			if (!label->text().isEmpty()) { shown << label->text(); }
		}
		QVERIFY2(shown.join(QStringLiteral(" | ")).contains(QStringLiteral("have not stopped yet")),
			qPrintable(shown.join(QStringLiteral(" | "))));
	}

	//! T04: the row shows a refusal verbatim, so every refusal has to speak the names of the
	//! controls a person presses, not the command keys a script calls. Both refusals Land can
	//! answer with are driven here: an open launch, and an empty ring - the two the sweep saw.
	void aRefusalSaysWhichControlToPressNotTheCommandKey()
	{
		SessionTransportBar bar;
		QToolButton* record = controlFor(bar, "session.arrangement_record_arm");
		QToolButton* land = controlFor(bar, "session.arrangement_record_land");
		QVERIFY(record && land);
		SessionArrangementRecorder& recorder = Engine::getSong()->sessionScheduler().arrangementRecorder();
		SessionArrangementRecorder::Event ignored;
		while (recorder.pop(ignored)) {}  // whatever a neighbour test left in the ring
		if (!record->isChecked()) { record->click(); }  // arm through the row's own toggle
		QVERIFY(state("session.arrangement_record_status").value(QStringLiteral("armed")).toBool());
		// A launch with no stop yet: the audio thread would push this while performing.
		QVERIFY(recorder.recordStart(0, 0, 0));
		bar.refresh();
		QVERIFY(land->isEnabled());  // something is recorded now
		land->click();

		const QString openLaunch = refusalLine(bar);
		QVERIFY2(saysControlNotKey(openLaunch, "Stop all"), qPrintable(openLaunch));
		QVERIFY2(saysControlNotKey(openLaunch, "Back to arrangement"), qPrintable(openLaunch));

		// The launch ends and the same click lands it, so the ring is drained and the refusal
		// clears - and the next press, with nothing left to land, shows the empty-ring hint.
		QVERIFY(recorder.recordStop(0, 0, 96));
		land->click();
		QVERIFY2(refusalLine(bar).isEmpty(), qPrintable(refusalLine(bar)));
		land->click();
		const QString emptyRing = refusalLine(bar);
		QVERIFY2(saysControlNotKey(emptyRing, "Record to arrangement"), qPrintable(emptyRing));

		// The row is left as this test found it, for its neighbours.
		while (recorder.pop(ignored)) {}
		if (record->isChecked()) { record->click(); }
		QVERIFY(!state("session.arrangement_record_status").value(QStringLiteral("armed")).toBool());
	}
};

QTEST_MAIN(SessionTransportBarTest)
#include "SessionTransportBarTest.moc"
