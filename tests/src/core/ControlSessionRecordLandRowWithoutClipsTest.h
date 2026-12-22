/*
 * ControlSessionRecordLandRowWithoutClipsTest.h - cluster 4930: a landing onto a row
 *                                                 that holds no clips is refused before
 *                                                 the recorder ring is consumed.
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

// The two slot definitions this file holds are declared in
// ControlSessionRecordLandTest.cpp and defined here, out of class, to keep that file
// under the fork's 500-code-line ratchet - the split ExportWavDitherInterleavedTest.h
// makes. The cases run in the same binary, off the same init() fixture and helpers.

namespace
{

//! What a landing on a row that holds no clips left behind, for the test to judge.
struct RowWithoutClips
{
	ControlResult refused;
	std::size_t eventsBefore = 0;
	std::size_t eventsAfter = 0;
	std::size_t clipsOnRow = 0;
	ControlResult retried;
	std::size_t clipsAfterRetry = 0;
	tick_t retriedLength = -1;
	QString reason;  //!< what the pass answered per pair, when it answered ok without refusing
};

/*! CLUSTER 4930, the finding's "when": one COMPLETED launch recorded on a row whose song
 *  track holds no clips of its own - a folder or a neutral row, the two tracks whose
 *  Track::createClip() answers null (the same fact clip.add refuses on,
 *  src/core/ControlCommandsClip.cpp:130-134). The pass is run over it, and then run AGAIN
 *  after that row is replaced by an instrument track: retaining the events for a retry is
 *  the other half of what the pass owes them. A QVERIFY in a helper would only leave the
 *  helper, so the facts come back for the test. The ring is filled directly, as the
 *  scheduler does (the file's own idiom, see initTestCase). */
RowWithoutClips landOnARowThatHoldsNoClips(Track::Type rowType)
{
	RowWithoutClips facts;
	Song* song = Engine::getSong();
	song->clearProject();
	Track* const destination = Track::create(rowType, song);
	if (destination == nullptr) { return facts; }
	if (!run(QStringLiteral("session.set_grid"),
		{{QStringLiteral("tracks"), 1}, {QStringLiteral("scenes"), 1}}).ok) { return facts; }
	recorder().setArmed(true);
	if (!recorder().recordStart(0, 0, 0) || !recorder().recordStop(0, 0, 96)) { return facts; }

	facts.eventsBefore = pending();
	facts.refused = run(QStringLiteral("session.arrangement_record_land"));
	facts.eventsAfter = pending();
	facts.clipsOnRow = static_cast<std::size_t>(destination->numOfClips());
	if (facts.refused.ok) { facts.reason = landedEntry(facts.refused, 0).value(QStringLiteral("reason")).toString(); }

	// The retry: row 0 becomes a track that carries clips, and the SAME recorded pair lands.
	if (!run(QStringLiteral("track.remove"),
		{{QStringLiteral("track"), control::trackIdOf(destination)}}).ok) { return facts; }
	if (!run(QStringLiteral("track.add"), {{QStringLiteral("type"), QStringLiteral("instrument")}}).ok)
	{
		return facts;
	}
	facts.retried = run(QStringLiteral("session.arrangement_record_land"));
	const Track::clipVector& clips = song->tracks().front()->getClips();
	facts.clipsAfterRetry = clips.size();
	if (!clips.empty()) { facts.retriedLength = clips.front()->length().getTicks(); }
	return facts;
}

} // namespace

//! CLUSTER 4930: a completed launch recorded on a row that holds no clips. The pass used to
//! consume the ring FIRST and call Track::createClip() in the per-pair loop, so a pair on a
//! folder or neutral row (createClip() answers null there) was reported not landed AFTER its
//! events were gone: the recording could never be retried. The destination is part of the
//! preflight now - refused, consuming nothing - and the SAME pair lands once the row carries
//! clips. Both row types, because both are the same defect.
void ControlSessionRecordLandTest::landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing_data()
{
	QTest::addColumn<int>("rowType");
	QTest::newRow("folder row") << static_cast<int>(Track::Type::Folder);
	QTest::newRow("neutral row") << static_cast<int>(Track::Type::Neutral);
}

void ControlSessionRecordLandTest::landingOntoARowThatHoldsNoClipsRefusesAndKeepsTheRing()
{
	QFETCH(int, rowType);
	const RowWithoutClips facts = landOnARowThatHoldsNoClips(static_cast<Track::Type>(rowType));
	QCOMPARE(facts.eventsBefore, std::size_t{2});
	QVERIFY2(!facts.refused.ok, qPrintable(QStringLiteral("a landing onto a row that holds no clips "
		"must be refused, not reported unlanded after its events were consumed (the pass answered "
		"'%1' with %2 events, then held %3)").arg(facts.reason).arg(facts.eventsBefore).arg(facts.eventsAfter)));
	QVERIFY2(facts.refused.errorMessage.contains(QStringLiteral("nothing was consumed")),
		qPrintable(facts.refused.errorMessage));
	QCOMPARE(facts.eventsAfter, facts.eventsBefore);
	QCOMPARE(facts.clipsOnRow, std::size_t{0});
	QVERIFY2(facts.retried.ok, qPrintable(facts.retried.errorMessage));
	QCOMPARE(facts.clipsAfterRetry, std::size_t{1});
	QCOMPARE(facts.retriedLength, tick_t{96});
}
