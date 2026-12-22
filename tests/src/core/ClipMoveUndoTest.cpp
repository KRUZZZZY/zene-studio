/*
 * ClipMoveUndoTest.cpp - Q050-520 Part A: control.undo after clip moves that trim, delete or ripple
 *                        their neighbours restores exactly the state before the step it reports, and a
 *                        step a registered command made is never called an "unrecorded edit".
 *
 * Test coverage in this file:
 *
 *   1. aCoalescedMoveOverANeighbourUndoesToThePreDragState
 *        the reproduction: three moves onto empty time, then one onto a neighbour (trim deletes it),
 *        then two more, inside one coalescing run. One undo must put BOTH clips back where they were
 *        before the run - it used to leave the moved clip at its third position, because the step held
 *        the clip's capture and a LATER capture of the track that contains it, restored in that order.
 *   2. consecutiveUndosNameTheirOwnCommands
 *        the next undos take back the two clip.add steps and say so: they used to answer "unrecorded
 *        edit", because the newest record (the undone move) no longer matched the journal's top step.
 *   3. redoRoundTripsAndTheRedoneStepKeepsItsName
 *        redo replays each step in order, and an undo after the redo still names clip.move (a redo
 *        gives the step a fresh serial; the record is matched by the step's first serial).
 *   4. withCoalescingOffEachUndoRestoresEachEarlierPosition
 *        window 0: one step per move, and undo walks back through every position, the neighbour coming
 *        back at the step that deleted it.
 *   5. rippleAndTheOtherOverlapModesUndoExactly
 *        ripple (track) and crossfade/free overlap: one undo restores every clip's position and length.
 *   6. theChangeReportNamesEachClipOnce / anOversizedEventFallsBackInOrder
 *        Part B's two pure rules (include/ControlChangeReport.h): the difference of two photographs, and
 *        the 16 KiB event bound's fallback - args, then states, then counts.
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
#include <QMap>

#include "ControlChangeReport.h"
#include "ControlRegistry.h"
#include "ControlReversibility.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "ReversibilityTestSupport.h"

using namespace lmms;
using namespace revtest;

namespace
{

//! A track's clips as id -> "position/length", the comparison every check makes.
using Layout = QMap<QString, QString>;

Layout layoutOf(const QString& track)
{
	Layout out;
	const ControlResult listed = run(QStringLiteral("clip.list"), QJsonObject{{QStringLiteral("track"), track}});
	for (const QJsonValue& value : listed.result.value(QStringLiteral("clips")).toArray())
	{
		const QJsonObject clip = value.toObject();
		out.insert(clip.value(QStringLiteral("clip")).toString(), QStringLiteral("%1/%2")
			.arg(clip.value(QStringLiteral("start")).toInt()).arg(clip.value(QStringLiteral("length")).toInt()));
	}
	return out;
}

QString text(const Layout& layout)
{
	QStringList parts;
	for (auto it = layout.cbegin(); it != layout.cend(); ++it) { parts << it.key() + QLatin1Char('@') + it.value(); }
	return parts.join(QLatin1Char(' '));
}

QString text(const QJsonObject& object) { return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact)); }

void setModes(const QString& overlap, const QString& ripple)
{
	const ControlResult set = run(QStringLiteral("arrangement.modes"),
		QJsonObject{{QStringLiteral("overlap"), overlap}, {QStringLiteral("ripple"), ripple}});
	QVERIFY2(set.ok, qPrintable(set.errorMessage));
}

void setWindow(int ms)
{
	const ControlResult set = run(QStringLiteral("control.set_undo_coalescing"), QJsonObject{{QStringLiteral("window_ms"), ms}});
	QVERIFY2(set.ok, qPrintable(set.errorMessage));
}

QString addClip(const QString& track, int position)
{
	const ControlResult added = run(QStringLiteral("clip.add"), QJsonObject{{QStringLiteral("track"), track},
		{QStringLiteral("position"), position}, {QStringLiteral("length"), 192}});
	return added.ok ? added.result.value(QStringLiteral("clip")).toString() : QString();
}

QJsonObject undo()
{
	const ControlResult undone = run(QStringLiteral("control.undo"));
	return undone.ok ? undone.result : QJsonObject{{QStringLiteral("error"), undone.errorMessage}};
}

bool redo() { return run(QStringLiteral("control.redo")).result.value(QStringLiteral("redone")).toBool(); }

bool moveTo(const QString& clip, int position)
{
	return run(QStringLiteral("clip.move"), QJsonObject{{QStringLiteral("clip"), clip}, {QStringLiteral("position"), position}}).ok;
}

} // namespace

//! A layout comparison that prints both sides when it fails.
#define LAYOUT_IS(track, expected) \
	do { \
		const Layout _now = layoutOf(track); \
		QVERIFY2(_now == (expected), qPrintable(QStringLiteral("layout %1, expected %2").arg(text(_now), text(expected)))); \
	} while (0)

//! The undo reply names \a command for \a count commands and is not an "unrecorded edit".
#define UNDO_NAMES(command, count) \
	do { \
		const QJsonObject _reply = undo(); \
		QVERIFY2(_reply.value(QStringLiteral("undone_command")).toString() == QStringLiteral(command) \
			&& _reply.value(QStringLiteral("undone_commands")).toInt() == (count) \
			&& !_reply.contains(QStringLiteral("unrecorded_edit")), qPrintable(text(_reply))); \
	} while (0)

class ClipMoveUndoTest : public QObject
{
	Q_OBJECT

private:
	QString m_track;
	QString m_a;
	QString m_b;
	Layout m_start;

	//! clip A at 0 and clip B at 768 (both 192 long) on a fresh track, on a fresh journal and record list.
	void freshPair()
	{
		run(QStringLiteral("project.new"));
		m_track = addTrack();
		QVERIFY(!m_track.isEmpty());
		m_a = addClip(m_track, 0);
		m_b = addClip(m_track, 768);
		QVERIFY(!m_a.isEmpty() && !m_b.isEmpty());
		m_start = Layout{{m_a, QStringLiteral("0/192")}, {m_b, QStringLiteral("768/192")}};
		LAYOUT_IS(m_track, m_start);
	}

	//! The reproduction's run: 96, 192, 480 onto empty time, 768 onto B (trim deletes it), 800, 1200.
	void dragOverB()
	{
		for (const int position : {96, 192, 480, 768, 800, 1200}) { QVERIFY(moveTo(m_a, position)); }
		LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("1200/192")}}));
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		ControlRegistry::setReady(true);
	}

	void cleanupTestCase()
	{
		setModes(QStringLiteral("trim"), QStringLiteral("off"));
		setWindow(control::UndoCoalesceWindowMs);
		ControlRegistry::setReady(false);
		Engine::destroy();
	}

	void init()
	{
		setModes(QStringLiteral("trim"), QStringLiteral("off"));
		setWindow(control::UndoCoalesceWindowMs);
	}

	void aCoalescedMoveOverANeighbourUndoesToThePreDragState()
	{
		freshPair();
		dragOverB();
		UNDO_NAMES("clip.move", 6);
		LAYOUT_IS(m_track, m_start);
	}

	void consecutiveUndosNameTheirOwnCommands()
	{
		freshPair();
		dragOverB();
		UNDO_NAMES("clip.move", 6);
		UNDO_NAMES("clip.add", 1);
		LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("0/192")}}));
		UNDO_NAMES("clip.add", 1);
		LAYOUT_IS(m_track, Layout());
	}

	void redoRoundTripsAndTheRedoneStepKeepsItsName()
	{
		freshPair();
		dragOverB();
		for (int i = 0; i < 3; ++i) { undo(); }
		LAYOUT_IS(m_track, Layout());
		QVERIFY(redo());
		LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("0/192")}}));
		QVERIFY(redo());
		LAYOUT_IS(m_track, m_start);
		QVERIFY(redo());
		LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("1200/192")}}));
		UNDO_NAMES("clip.move", 6);
		LAYOUT_IS(m_track, m_start);
		QVERIFY(redo());
		LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("1200/192")}}));
	}

	void withCoalescingOffEachUndoRestoresEachEarlierPosition()
	{
		setWindow(0);
		freshPair();
		dragOverB();
		const QString bAt = QStringLiteral("768/192");
		for (const int position : {800, 768})
		{
			UNDO_NAMES("clip.move", 1);
			LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("%1/192").arg(position)}}));
		}
		for (const int position : {480, 192, 96, 0})
		{
			UNDO_NAMES("clip.move", 1);
			LAYOUT_IS(m_track, (Layout{{m_a, QStringLiteral("%1/192").arg(position)}, {m_b, bAt}}));
		}
		UNDO_NAMES("clip.add", 1);
	}

	void rippleAndTheOtherOverlapModesUndoExactly_data()
	{
		QTest::addColumn<QString>("overlap");
		QTest::addColumn<QString>("ripple");
		QTest::newRow("trim+ripple") << QStringLiteral("trim") << QStringLiteral("track");
		QTest::newRow("free+ripple") << QStringLiteral("free") << QStringLiteral("track");
		QTest::newRow("crossfade") << QStringLiteral("crossfade") << QStringLiteral("off");
		QTest::newRow("free") << QStringLiteral("free") << QStringLiteral("off");
	}

	void rippleAndTheOtherOverlapModesUndoExactly()
	{
		QFETCH(QString, overlap);
		QFETCH(QString, ripple);
		freshPair();
		const QString c = addClip(m_track, 1536);
		QVERIFY(!c.isEmpty());
		Layout start = m_start;
		start.insert(c, QStringLiteral("1536/192"));
		setModes(overlap, ripple);
		for (const int position : {96, 192, 480, 700, 800}) { QVERIFY(moveTo(m_a, position)); }
		QVERIFY2(layoutOf(m_track) != start, "the run changed nothing, so its undo proves nothing");
		UNDO_NAMES("clip.move", 5);
		LAYOUT_IS(m_track, start);
		QVERIFY(redo());
		QVERIFY2(layoutOf(m_track) != start, "redo replayed nothing");
		UNDO_NAMES("clip.move", 5);
		LAYOUT_IS(m_track, start);
	}

	void theChangeReportNamesEachClipOnce()
	{
		using namespace control::changes;
		Photo before;
		before.tracks = {QStringLiteral("trk-1")};
		before.clips.insert(1, ClipFacts{QStringLiteral("trk-1"), 0, 192, 0});
		before.clips.insert(2, ClipFacts{QStringLiteral("trk-1"), 768, 192, 0});
		before.clips.insert(3, ClipFacts{QStringLiteral("trk-1"), 1536, 192, 0});
		Photo after = before;
		after.clips[1].position = 768;  // moved onto clip 2
		after.clips.remove(2);          // which the overlap rule deleted
		after.clips[3].startOffset = 48; // re-windowed
		after.clips.insert(4, ClipFacts{QStringLiteral("trk-2"), 0, 96, 0});
		after.tracks.insert(QStringLiteral("trk-2"));
		const QJsonObject changes = difference(before, after);
		QCOMPARE(changes.value(QStringLiteral("created")).toArray(), QJsonArray{QStringLiteral("clip-4")});
		QCOMPARE(changes.value(QStringLiteral("removed")).toArray(), QJsonArray{QStringLiteral("clip-2")});
		QCOMPARE(changes.value(QStringLiteral("modified")).toArray(), (QJsonArray{QStringLiteral("clip-1"), QStringLiteral("clip-3")}));
		const QJsonObject states = changes.value(QStringLiteral("states")).toObject();
		QCOMPARE(states.keys(), (QStringList{QStringLiteral("clip-1"), QStringLiteral("clip-3"), QStringLiteral("clip-4")}));
		QCOMPARE(states.value(QStringLiteral("clip-3")).toArray(), (QJsonArray{QStringLiteral("trk-1"), 1536, 192, 48}));
		QCOMPARE(changes.value(QStringLiteral("tracks")).toObject().value(QStringLiteral("created")).toArray(),
			QJsonArray{QStringLiteral("trk-2")});
		QVERIFY2(!difference(before, before).contains(QStringLiteral("tracks")), "an unchanged track set adds no tracks field");
		QCOMPARE(difference(before, before).value(QStringLiteral("modified")).toArray().size(), 0);
	}

	void anOversizedEventFallsBackInOrder()
	{
		using namespace control::changes;
		Photo before;
		Photo after;
		for (int i = 0; i < 1000; ++i)
		{
			before.clips.insert(i, ClipFacts{QStringLiteral("trk-1"), i * 10, 5, 0});
			after.clips.insert(i, ClipFacts{QStringLiteral("trk-1"), i * 10 + 1, 5, 0});
		}
		const QJsonObject changes = difference(before, after);
		const QJsonObject event{{QStringLiteral("event"), QStringLiteral("project_changed")}};
		const QJsonObject args{{QStringLiteral("clip"), QStringLiteral("clip-0")}};
		const auto parse = [](const QByteArray& line) { return QJsonDocument::fromJson(line).object(); };
		// Fits whole: everything travels.
		QJsonObject whole = parse(fitEvent(event, args, true, changes, 1 << 20));
		QVERIFY(whole.contains(QStringLiteral("args")) && whole.value(QStringLiteral("changes")).toObject().contains(QStringLiteral("states")));
		// Ids fit, states do not: states go, with the flag, and the args went first.
		const QByteArray idsLine = fitEvent(event, args, true, changes, 16 * 1024);
		QVERIFY(idsLine.size() <= 16 * 1024);
		const QJsonObject ids = parse(idsLine);
		QVERIFY(ids.value(QStringLiteral("args_omitted")).toBool() && !ids.contains(QStringLiteral("args")));
		QVERIFY(ids.value(QStringLiteral("changes")).toObject().value(QStringLiteral("states_omitted")).toBool());
		QCOMPARE(ids.value(QStringLiteral("changes")).toObject().value(QStringLiteral("modified")).toArray().size(), 1000);
		// Not even the ids fit: counts only.
		const QJsonObject counts = parse(fitEvent(event, args, true, changes, 2048));
		QVERIFY(counts.value(QStringLiteral("changes_omitted")).toBool());
		QCOMPARE(counts.value(QStringLiteral("changes")).toObject().value(QStringLiteral("counts")).toObject()
			.value(QStringLiteral("modified")).toInt(), 1000);
	}
};

QTEST_GUILESS_MAIN(ClipMoveUndoTest)
#include "ClipMoveUndoTest.moc"
