/*
 * PatternTrackPatternIndexTest.cpp - cluster 5212
 *
 * A pattern track's registry entry can be absent: ~PatternTrack erases it before
 * ~Track announces the track (docs/CONTROL-UNDO-CONNECTION-DROP.md measures that
 * window). The registry used to answer 0 for that absent key, and 0 is pattern
 * zero, so every caller that acted on the answer - the destructor's renumbering
 * and clip removal, the pattern store's save gate, the track swap - acted on
 * pattern zero instead of on "no pattern".
 *
 * `PatternTrack::forgetPatternNumberForTest` stands in the destructor's window:
 * it drops a live track's entry, exactly the state the destructor leaves behind,
 * so the assertions below are deterministic and need no timing, thread or
 * signal. Each assertion is about a track the test owns, so nothing else in the
 * shared pattern store can move it.
 */

#include <QtTest>

#include <optional>

#include <QDomDocument>

#include "AutomationTrack.h"
#include "Engine.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! A `<patterntrack>` inside the nesting PatternTrack::saveTrackSpecificSettings walks.
QDomElement patternTrackElement(QDomDocument& doc)
{
	QDomElement project = doc.createElement(QStringLiteral("lmms-project"));
	doc.appendChild(project);
	QDomElement song = doc.createElement(QStringLiteral("song"));
	project.appendChild(song);
	QDomElement track = doc.createElement(QStringLiteral("patterntrack"));
	song.appendChild(track);
	return track;
}

//! Whether saving @a track writes the pattern store into its own element.
//! TrackContainer::saveSettings names the element classNodeName() - "trackcontainer" -
//! and carries the store's type in its `type` attribute.
bool savesThePatternStore(PatternTrack& track)
{
	QDomDocument doc;
	QDomElement element = patternTrackElement(doc);
	track.saveTrackSpecificSettings(doc, element, false);
	const QDomElement stored = element.firstChildElement(QStringLiteral("trackcontainer"));
	return !stored.isNull() && stored.attribute(QStringLiteral("type")) == QStringLiteral("patternstore");
}

} // namespace

class PatternTrackPatternIndexTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase() { Engine::init(true); }
	void cleanupTestCase() { Engine::destroy(); }

	void aRegisteredTrackReportsItsOwnNumber();
	void aTrackWithNoEntryHasNoPatternNumber();
	void theFirstPatternStillCarriesThePatternStore();
	void aTrackWithNoEntryDoesNotSaveThePatternStore();
	void destroyingATrackWithNoEntryLeavesPatternZeroAlone();
	void destroyingARegisteredTrackStillRenumbers();
	void swappingWithATrackThatHasNoEntryChangesNothing();
};

//! Normal path: a registered track reports the number the constructor gave it.
void PatternTrackPatternIndexTest::aRegisteredTrackReportsItsOwnNumber()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	PatternTrack first(song);
	PatternTrack second(song);

	QCOMPARE(first.patternIndex(), 0);
	QCOMPARE(second.patternIndex(), 1);
	QCOMPARE(first.patternNumber().value_or(-1), 0);
	QCOMPARE(second.patternNumber().value_or(-1), 1);
}

//! Failure path: an absent entry answers "no pattern", never pattern zero.
void PatternTrackPatternIndexTest::aTrackWithNoEntryHasNoPatternNumber()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	PatternTrack track(song);
	QCOMPARE(track.patternNumber().value_or(-1), 0);

	PatternTrack::forgetPatternNumberForTest(&track);

	QVERIFY2(!track.patternNumber().has_value(),
		"a track with no registry entry must not report a pattern number, least of all 0");
	// The int accessor keeps its documented 0 for the GUI's range arithmetic; the
	// regression is that nobody ACTS on that 0 - see the tests below.
	QCOMPARE(track.patternIndex(), 0);
}

//! Normal path: pattern zero is the one track that carries the pattern store.
void PatternTrackPatternIndexTest::theFirstPatternStillCarriesThePatternStore()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	PatternTrack first(song);
	QCOMPARE(first.patternNumber().value_or(-1), 0);
	QVERIFY2(savesThePatternStore(first), "pattern zero still saves the pattern store with its track");
}

//! Failure path: a track with no number must not save the store as if it were pattern zero.
void PatternTrackPatternIndexTest::aTrackWithNoEntryDoesNotSaveThePatternStore()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	PatternTrack first(song);
	PatternTrack second(song);
	QCOMPARE(second.patternNumber().value_or(-1), 1);
	QVERIFY2(!savesThePatternStore(second), "only pattern zero writes the pattern store");

	PatternTrack::forgetPatternNumberForTest(&second);

	QVERIFY2(!savesThePatternStore(second),
		"a track with no pattern number must not save the pattern store as pattern zero");
	QVERIFY2(savesThePatternStore(first), "pattern zero keeps saving the pattern store");
}

//! Failure path: destroying a track with no number edits pattern zero's clips.
void PatternTrackPatternIndexTest::destroyingATrackWithNoEntryLeavesPatternZeroAlone()
{
	auto* song = Engine::getSong();
	auto* store = Engine::patternStore();
	QVERIFY(song != nullptr);
	QVERIFY(store != nullptr);

	auto* held = new AutomationTrack(store);
	store->createClipsForPattern(2);
	const int clipsBefore = held->numOfClips();
	QCOMPARE(clipsBefore, 3);

	auto* first = new PatternTrack(song);
	auto* second = new PatternTrack(song);
	QCOMPARE(first->patternNumber().value_or(-1), 0);
	QCOMPARE(second->patternNumber().value_or(-1), 1);

	PatternTrack::forgetPatternNumberForTest(second);
	delete second;

	QCOMPARE(held->numOfClips(), clipsBefore);
	QCOMPARE(first->patternIndex(), 0);

	delete first;
	delete held;
}

//! Normal path: a registered track's destruction still removes its pattern and renumbers.
void PatternTrackPatternIndexTest::destroyingARegisteredTrackStillRenumbers()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	auto* first = new PatternTrack(song);
	auto* second = new PatternTrack(song);
	auto* third = new PatternTrack(song);
	// Relative to whatever the registry holds, so this case answers only for its own tracks.
	const int base = first->patternNumber().value_or(-1);
	QCOMPARE(second->patternNumber().value_or(-1), base + 1);
	QCOMPARE(third->patternNumber().value_or(-1), base + 2);

	delete second;

	QCOMPARE(third->patternIndex(), base + 1);
	QCOMPARE(first->patternIndex(), base);

	delete third;
	delete first;
}

//! Failure path: a swap must not fabricate pattern zero for a track that has no entry.
void PatternTrackPatternIndexTest::swappingWithATrackThatHasNoEntryChangesNothing()
{
	auto* song = Engine::getSong();
	QVERIFY(song != nullptr);

	auto* first = new PatternTrack(song);
	auto* second = new PatternTrack(song);
	const int base = first->patternIndex();
	QCOMPARE(second->patternIndex(), base + 1);

	PatternTrack::forgetPatternNumberForTest(second);
	PatternTrack::swapPatternTracks(first, second);

	QVERIFY2(!second->patternNumber().has_value(),
		"a swap must not fabricate a pattern number - 0 - for a track that has none");
	QCOMPARE(first->patternIndex(), base);

	delete second;
	delete first;
}

QTEST_GUILESS_MAIN(PatternTrackPatternIndexTest)
#include "PatternTrackPatternIndexTest.moc"
