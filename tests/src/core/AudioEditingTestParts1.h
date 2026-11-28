/*
 * AudioEditingTestParts1.h - the beat map's tick-range cases, split out of AudioEditingTest so
 *                            that file stays under the file-length gate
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

// Complete fixture method definitions; included once after the fixture declaration.

//! The engine's own undo depth (control.undo_depth): the number of steps on its undo stack.
static int undoDepth()
{
	return run(QStringLiteral("control.undo_depth")).result.value(QStringLiteral("depth")).toInt();
}

//! The tick a refusal names: the first "tick <n>" in its message, or the smallest qint64 when it
//! names none, so a caller's "> the last tick" assertion fails for a message that carries no tick.
static qint64 refusedTick(const QString& message)
{
	const QRegularExpressionMatch match = QRegularExpression(QStringLiteral("tick (-?\\d+)")).match(message);
	return match.hasMatch() ? match.captured(1).toLongLong() : std::numeric_limits<qint64>::min();
}

/*! Cluster new-p15-33, first half: the FIRST hit's own tick can be past tick_t. A clip's timeline
 *  position is the `pos` a project file carries (SampleClip::loadSettings hands it to
 *  Clip::movePosition, which clamps at zero only: src/core/SampleClip.cpp:1089, src/core/Clip.cpp:286),
 *  so a clip saved at INT32_MAX - 5 puts its first hit past the last tick before any beat offset is
 *  added. The mapping must refuse with the tick it could not place, write nothing, and record no
 *  undo step. */
void AudioEditingTest::aFirstHitPastTheLastTickIsRefused()
{
	SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	const tick_t last = std::numeric_limits<tick_t>::max();
	audio->movePosition(TimePos(last - 5));
	const int depthBefore = undoDepth();
	const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"),
		{{QStringLiteral("clip"), control::clipIdOf(audio)}});
	QVERIFY2(!mapped.ok, "a beat map whose first hit is past the last tick is not written");
	QCOMPARE(mapped.errorKind, ControlErrorKind::Refused);
	// Less than one beat (48 ticks at 4/4) past the last tick, so it is the FIRST hit itself:
	// a later beat offset would be at least a whole beat further out.
	const qint64 named = refusedTick(mapped.errorMessage);
	QVERIFY2(named > last && named <= static_cast<qint64>(last) + 40, qPrintable(mapped.errorMessage));
	QVERIFY(Engine::getSong()->tempoMap().map().empty());
	QVERIFY(!Engine::getSong()->tempoMap().map().active());
	QCOMPARE(undoDepth(), depthBefore);
}

/*! Cluster new-p15-33, second half: a clip far enough back that its first hit fits, but whose later
 *  beat offsets run past the last tick. The mapping is REFUSED by name, with the tick it could not
 *  place, and the map and the undo stack are left alone. */
void AudioEditingTest::aBeatMapPastTheLastTickIsRefused()
{
	SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	const tick_t last = std::numeric_limits<tick_t>::max();
	audio->movePosition(TimePos(last - 50));
	const int depthBefore = undoDepth();
	const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"),
		{{QStringLiteral("clip"), control::clipIdOf(audio)}});
	QVERIFY2(!mapped.ok, "a beat map that runs past the last tick is not written");
	QCOMPARE(mapped.errorKind, ControlErrorKind::Refused);
	QVERIFY2(mapped.errorMessage.contains(QStringLiteral("past the last tick")),
		qPrintable(mapped.errorMessage));
	QVERIFY2(refusedTick(mapped.errorMessage) > last, qPrintable(mapped.errorMessage));
	QVERIFY(Engine::getSong()->tempoMap().map().empty());
	QVERIFY(!Engine::getSong()->tempoMap().map().active());
	QCOMPARE(undoDepth(), depthBefore);
}

/*! The refusals above must not reach a mapping that fits: the same clip far enough back is written,
 *  one beat per hit, the map is switched ON, and one undo takes it back. */
void AudioEditingTest::aBeatMapThatFitsTheTickRangeIsWritten()
{
	SampleClip* audio = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	const int beatTicks = DefaultTicksPerBar
		/ std::max(1, Engine::getSong()->getTimeSigModel().getDenominator());
	audio->movePosition(TimePos(std::numeric_limits<tick_t>::max() - 4 * beatTicks - 1000));
	const ControlResult mapped = run(QStringLiteral("transport.tempo_map_from_clip"),
		{{QStringLiteral("clip"), control::clipIdOf(audio)}});
	QVERIFY2(mapped.ok, qPrintable(mapped.errorMessage));
	const TempoMap& map = Engine::getSong()->tempoMap().map();
	QCOMPARE(map.size(), 3);
	QVERIFY(map.active());
	for (int i = 0; i < map.size(); ++i)
	{
		QCOMPARE(map[i].tick, map[0].tick + i * beatTicks);
	}
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(Engine::getSong()->tempoMap().map().empty());
	QVERIFY(!Engine::getSong()->tempoMap().map().active());
}
