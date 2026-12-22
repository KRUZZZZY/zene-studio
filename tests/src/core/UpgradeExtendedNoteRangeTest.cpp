/*
 * UpgradeExtendedNoteRangeTest.cpp - malformed note keys survive the range upgrade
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
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#include <QtTest>

#include <QDomDocument>
#include <QStringList>

#include "Track.h"
#include "../../../src/core/UpgradeExtendedNoteRange.h"

using namespace lmms;

namespace
{

QString upgradeKey(QString const& key)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);
	QDomElement track = document.createElement("track");
	track.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(track);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	instrumentTrack.setAttribute("basenote", 57);
	track.appendChild(instrumentTrack);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);
	QDomElement pattern = document.createElement("pattern");
	track.appendChild(pattern);
	QDomElement note = document.createElement("note");
	note.setAttribute("key", key);
	pattern.appendChild(note);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	return note.attribute("key");
}

struct UpgradedInstrumentTrack
{
	QString key;
	QStringList baseNotes;
};

// Builds a song with one pattern note and one instrument element per name in
// @p instrumentNames. With @p separateInstrumentTracks each instrument gets
// its own instrumenttrack parent (basenote 57); otherwise all instruments
// share one parent. Returns the note key and every parent's basenote after
// the upgrade (a shared parent is listed once).
UpgradedInstrumentTrack upgradeTrackWithInstruments(QStringList const & instrumentNames, QString const & key, bool separateInstrumentTracks)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);
	QDomElement track = document.createElement("track");
	track.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(track);
	QDomElement sharedInstrumentTrack = document.createElement("instrumenttrack");
	sharedInstrumentTrack.setAttribute("basenote", 57);
	track.appendChild(sharedInstrumentTrack);
	QVector<QDomElement> instrumentTracks;
	if (!separateInstrumentTracks)
	{
		instrumentTracks.append(sharedInstrumentTrack);
	}
	for (QString const & name : instrumentNames)
	{
		QDomElement instrumentTrack = sharedInstrumentTrack;
		if (separateInstrumentTracks)
		{
			instrumentTrack = document.createElement("instrumenttrack");
			instrumentTrack.setAttribute("basenote", 57);
			track.appendChild(instrumentTrack);
			instrumentTracks.append(instrumentTrack);
		}
		QDomElement instrument = document.createElement("instrument");
		instrument.setAttribute("name", name);
		instrumentTrack.appendChild(instrument);
	}
	QDomElement pattern = document.createElement("pattern");
	track.appendChild(pattern);
	QDomElement note = document.createElement("note");
	note.setAttribute("key", key);
	pattern.appendChild(note);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();

	UpgradedInstrumentTrack upgraded;
	upgraded.key = note.attribute("key");
	for (QDomElement const & instrumentTrack : instrumentTracks)
	{
		upgraded.baseNotes.append(instrumentTrack.attribute("basenote"));
	}
	return upgraded;
}

// Builds a song with an instrument track that has an automated (element-based)
// base note with id 7, plus an automation track that holds one pattern
// targeting that base note and one pattern without any target. Returns the
// upgraded time values of both patterns and the upgraded stored value of the
// base note element itself.
void upgradeAutomationPatterns(int baseNoteValue, int targetlessValue,
	int& upgradedBaseNoteValue, int& upgradedTargetlessValue, int& upgradedBaseNoteElementValue)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);

	QDomElement instrumentTrackElement = document.createElement("track");
	instrumentTrackElement.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(instrumentTrackElement);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	instrumentTrackElement.appendChild(instrumentTrack);
	QDomElement baseNote = document.createElement("basenote");
	baseNote.setAttribute("id", 7);
	baseNote.setAttribute("value", 57);
	instrumentTrack.appendChild(baseNote);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);

	QDomElement automationTrack = document.createElement("track");
	automationTrack.setAttribute("type", static_cast<int>(Track::Type::Automation));
	container.appendChild(automationTrack);

	QDomElement baseNotePattern = document.createElement("automationpattern");
	automationTrack.appendChild(baseNotePattern);
	QDomElement baseNoteObject = document.createElement("object");
	baseNoteObject.setAttribute("id", 7);
	baseNotePattern.appendChild(baseNoteObject);
	QDomElement baseNoteTime = document.createElement("time");
	baseNoteTime.setAttribute("value", baseNoteValue);
	baseNoteTime.setAttribute("outValue", baseNoteValue);
	baseNotePattern.appendChild(baseNoteTime);

	QDomElement targetlessPattern = document.createElement("automationpattern");
	automationTrack.appendChild(targetlessPattern);
	QDomElement targetlessTime = document.createElement("time");
	targetlessTime.setAttribute("value", targetlessValue);
	targetlessTime.setAttribute("outValue", targetlessValue);
	targetlessPattern.appendChild(targetlessTime);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	upgradedBaseNoteValue = baseNoteTime.attribute("value").toInt();
	upgradedTargetlessValue = targetlessTime.attribute("value").toInt();
	upgradedBaseNoteElementValue = baseNote.attribute("value").toInt();
}

// Builds a song with one instrument track whose base note is saved as the
// "basenote" attribute with the given text and returns the attribute after the upgrade.
QString upgradeBaseNoteAttribute(QString const& baseNote)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);
	QDomElement track = document.createElement("track");
	track.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(track);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	instrumentTrack.setAttribute("basenote", baseNote);
	track.appendChild(instrumentTrack);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	return instrumentTrack.attribute("basenote");
}

// Builds a song with one instrument track whose base note is automated: it is
// saved as an element with id 7 and the given value. Returns the value after the upgrade.
QString upgradeBaseNoteElement(QString const& value)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);
	QDomElement track = document.createElement("track");
	track.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(track);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	track.appendChild(instrumentTrack);
	QDomElement baseNote = document.createElement("basenote");
	baseNote.setAttribute("id", 7);
	baseNote.setAttribute("value", value);
	instrumentTrack.appendChild(baseNote);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	return baseNote.attribute("value");
}

struct UpgradedTime
{
	QString value;
	QString outValue;
};

// Builds a song with an automated base note (id 7, value 57) and an automation
// track whose pattern targets it with one time node. A null outValue leaves the
// attribute out of the saved node. Returns the node's attributes after the upgrade.
UpgradedTime upgradeAutomationTime(QString const& value, QString const& outValue)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);

	QDomElement instrumentTrackElement = document.createElement("track");
	instrumentTrackElement.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(instrumentTrackElement);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	instrumentTrackElement.appendChild(instrumentTrack);
	QDomElement baseNote = document.createElement("basenote");
	baseNote.setAttribute("id", 7);
	baseNote.setAttribute("value", 57);
	instrumentTrack.appendChild(baseNote);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);

	QDomElement automationTrack = document.createElement("track");
	automationTrack.setAttribute("type", static_cast<int>(Track::Type::Automation));
	container.appendChild(automationTrack);
	QDomElement pattern = document.createElement("automationpattern");
	automationTrack.appendChild(pattern);
	QDomElement object = document.createElement("object");
	object.setAttribute("id", 7);
	pattern.appendChild(object);
	QDomElement time = document.createElement("time");
	time.setAttribute("value", value);
	if (!outValue.isNull())
	{
		time.setAttribute("outValue", outValue);
	}
	pattern.appendChild(time);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	return UpgradedTime{time.attribute("value"), time.attribute("outValue")};
}

// One automation pattern after the upgrade: the ids of the objects it still targets and
// the value of its first time node.
struct UpgradedPattern
{
	QStringList objectIds;
	int firstValue;
};

// Builds a song whose instrument track has an automated base note saved with
// @p baseNoteId (value 57) and whose automation track holds one pattern per entry of
// @p objectIdsPerPattern, each carrying those object ids and one time node of value 10.
// Returns every automation track's patterns after the upgrade in document order, so a
// track that was split into two leaves two entries.
QList<QList<UpgradedPattern>> upgradeAutomationSong(QString const& baseNoteId,
	QList<QStringList> const& objectIdsPerPattern)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement song = document.createElement("song");
	root.appendChild(song);
	QDomElement container = document.createElement("trackcontainer");
	song.appendChild(container);

	QDomElement instrumentTrackElement = document.createElement("track");
	instrumentTrackElement.setAttribute("type", static_cast<int>(Track::Type::Instrument));
	container.appendChild(instrumentTrackElement);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	instrumentTrackElement.appendChild(instrumentTrack);
	QDomElement baseNote = document.createElement("basenote");
	baseNote.setAttribute("id", baseNoteId);
	baseNote.setAttribute("value", 57);
	instrumentTrack.appendChild(baseNote);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", "test-instrument");
	instrumentTrack.appendChild(instrument);

	QDomElement automationTrack = document.createElement("track");
	automationTrack.setAttribute("type", static_cast<int>(Track::Type::Automation));
	container.appendChild(automationTrack);
	for (QStringList const& objectIds : objectIdsPerPattern)
	{
		QDomElement pattern = document.createElement("automationpattern");
		automationTrack.appendChild(pattern);
		for (QString const& objectId : objectIds)
		{
			QDomElement object = document.createElement("object");
			object.setAttribute("id", objectId);
			pattern.appendChild(object);
		}
		QDomElement time = document.createElement("time");
		time.setAttribute("value", 10);
		pattern.appendChild(time);
	}

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();

	QList<QList<UpgradedPattern>> tracks;
	for (QDomElement track = container.firstChildElement("track"); !track.isNull();
		track = track.nextSiblingElement("track"))
	{
		if (static_cast<Track::Type>(track.attribute("type").toInt()) != Track::Type::Automation)
		{
			continue;
		}
		QList<UpgradedPattern> patterns;
		for (QDomElement pattern = track.firstChildElement("automationpattern"); !pattern.isNull();
			pattern = pattern.nextSiblingElement("automationpattern"))
		{
			UpgradedPattern upgraded{};
			for (QDomElement object = pattern.firstChildElement("object"); !object.isNull();
				object = object.nextSiblingElement("object"))
			{
				upgraded.objectIds.append(object.attribute("id"));
			}
			upgraded.firstValue = pattern.firstChildElement("time").attribute("value").toInt();
			patterns.append(upgraded);
		}
		tracks.append(patterns);
	}
	return tracks;
}

// Builds a preset, i.e. a document without a song, whose instrument track has the
// given "basenote" attribute (a null string leaves it out). Returns the attribute
// after the upgrade.
QString upgradePresetBaseNote(QString const& baseNote, QString const& instrumentName)
{
	QDomDocument document;
	QDomElement root = document.createElement("lmms");
	document.appendChild(root);
	QDomElement instrumentTrack = document.createElement("instrumenttrack");
	if (!baseNote.isNull())
	{
		instrumentTrack.setAttribute("basenote", baseNote);
	}
	root.appendChild(instrumentTrack);
	QDomElement instrument = document.createElement("instrument");
	instrument.setAttribute("name", instrumentName);
	instrumentTrack.appendChild(instrument);

	UpgradeExtendedNoteRange upgrade(root);
	upgrade.upgrade();
	return instrumentTrack.attribute("basenote");
}

} // namespace

class UpgradeExtendedNoteRangeTest : public QObject
{
	Q_OBJECT

private slots:
	void validKeyStillShifts()
	{
		QCOMPARE(upgradeKey(QStringLiteral("60")), QStringLiteral("72"));
	}

	void multipleUnaffectedInstrumentsShiftNotesOnce()
	{
		UpgradedInstrumentTrack const upgraded = upgradeTrackWithInstruments(
			{QStringLiteral("test-instrument"), QStringLiteral("other-instrument")}, QStringLiteral("60"), false);
		QCOMPARE(upgraded.key, QStringLiteral("72"));
	}

	void multipleUnaffectedInstrumentsShiftSharedBaseNoteOnce()
	{
		UpgradedInstrumentTrack const upgraded = upgradeTrackWithInstruments(
			{QStringLiteral("test-instrument"), QStringLiteral("other-instrument")}, QStringLiteral("60"), false);
		QCOMPARE(upgraded.baseNotes.size(), 1);
		QCOMPARE(upgraded.baseNotes.first(), QStringLiteral("69"));
	}

	void separateInstrumentTracksEachShiftBaseNoteOnce()
	{
		UpgradedInstrumentTrack const upgraded = upgradeTrackWithInstruments(
			{QStringLiteral("test-instrument"), QStringLiteral("other-instrument")}, QStringLiteral("60"), true);
		QCOMPARE(upgraded.key, QStringLiteral("72"));
		QCOMPARE(upgraded.baseNotes.size(), 2);
		QCOMPARE(upgraded.baseNotes.at(0), QStringLiteral("69"));
		QCOMPARE(upgraded.baseNotes.at(1), QStringLiteral("69"));
	}

	void mixedAffectedAndUnaffectedInstrumentsShiftNotesOnce()
	{
		UpgradedInstrumentTrack const upgraded = upgradeTrackWithInstruments(
			{QStringLiteral("zynaddsubfx"), QStringLiteral("test-instrument")}, QStringLiteral("60"), false);
		QCOMPARE(upgraded.key, QStringLiteral("72"));
	}

	void allAffectedInstrumentsDoNotShiftNotes()
	{
		UpgradedInstrumentTrack const upgraded = upgradeTrackWithInstruments(
			{QStringLiteral("zynaddsubfx"), QStringLiteral("vestige")}, QStringLiteral("60"), false);
		QCOMPARE(upgraded.key, QStringLiteral("60"));
	}

	void malformedKeyIsPreserved()
	{
		QCOMPARE(upgradeKey(QStringLiteral("garbage")), QStringLiteral("garbage"));
	}

	void maximalKeyIsPreserved()
	{
		QCOMPARE(upgradeKey(QStringLiteral("2147483647")), QStringLiteral("2147483647"));
	}

	void highestShiftableKeyStillShifts()
	{
		QCOMPARE(upgradeKey(QStringLiteral("2147483635")), QStringLiteral("2147483647"));
	}

	void baseNoteAutomationIsStillShifted()
	{
		int upgradedBaseNoteValue = 0;
		int upgradedTargetlessValue = 0;
		int upgradedBaseNoteElementValue = 0;
		upgradeAutomationPatterns(10, 3, upgradedBaseNoteValue, upgradedTargetlessValue, upgradedBaseNoteElementValue);
		QCOMPARE(upgradedBaseNoteValue, 22);
	}

	void targetlessAutomationValueIsPreserved()
	{
		int upgradedBaseNoteValue = 0;
		int upgradedTargetlessValue = 0;
		int upgradedBaseNoteElementValue = 0;
		upgradeAutomationPatterns(10, 3, upgradedBaseNoteValue, upgradedTargetlessValue, upgradedBaseNoteElementValue);
		QCOMPARE(upgradedTargetlessValue, 3);
	}

	void plainBaseNoteAttributeStillShifts()
	{
		QCOMPARE(upgradeBaseNoteAttribute(QStringLiteral("57")), QStringLiteral("69"));
	}

	void malformedBaseNoteAttributeIsPreserved()
	{
		QCOMPARE(upgradeBaseNoteAttribute(QStringLiteral("bad")), QStringLiteral("bad"));
	}

	void fractionalBaseNoteAttributeKeepsFraction()
	{
		QCOMPARE(upgradeBaseNoteAttribute(QStringLiteral("57.5")), QStringLiteral("69.5"));
	}

	void highestShiftableBaseNoteAttributeStillShifts()
	{
		QCOMPARE(upgradeBaseNoteAttribute(QStringLiteral("2147483635")), QStringLiteral("2147483647"));
	}

	void overflowingBaseNoteAttributeIsPreserved()
	{
		QCOMPARE(upgradeBaseNoteAttribute(QStringLiteral("2147483636")), QStringLiteral("2147483636"));
	}

	void malformedAutomatedBaseNoteIsPreserved()
	{
		QCOMPARE(upgradeBaseNoteElement(QStringLiteral("bad")), QStringLiteral("bad"));
	}

	void automationTimeStillShiftsBothValues()
	{
		UpgradedTime const upgraded = upgradeAutomationTime(QStringLiteral("10"), QStringLiteral("10"));
		QCOMPARE(upgraded.value, QStringLiteral("22"));
		QCOMPARE(upgraded.outValue, QStringLiteral("22"));
	}

	void malformedAutomationTimeIsPreserved()
	{
		UpgradedTime const upgraded = upgradeAutomationTime(QStringLiteral("bad"), QStringLiteral("0"));
		QCOMPARE(upgraded.value, QStringLiteral("bad"));
		QCOMPARE(upgraded.outValue, QStringLiteral("0"));
	}

	void missingAutomationOutValueIsNotInvented()
	{
		UpgradedTime const upgraded = upgradeAutomationTime(QStringLiteral("10"), QString());
		QCOMPARE(upgraded.value, QStringLiteral("22"));
		QVERIFY(upgraded.outValue.isNull());
	}

	void absentPresetBaseNoteDefaultsTo57()
	{
		QCOMPARE(upgradePresetBaseNote(QString(), QStringLiteral("test-instrument")), QStringLiteral("69"));
	}

	void malformedPresetBaseNoteIsPreserved()
	{
		QCOMPARE(upgradePresetBaseNote(QStringLiteral("bad"), QStringLiteral("test-instrument")), QStringLiteral("bad"));
	}

	void fractionalPresetBaseNoteKeepsFraction()
	{
		QCOMPARE(upgradePresetBaseNote(QStringLiteral("57.5"), QStringLiteral("test-instrument")), QStringLiteral("69.5"));
	}

	void overflowingPresetBaseNoteIsPreserved()
	{
		QCOMPARE(upgradePresetBaseNote(QStringLiteral("2147483636"), QStringLiteral("test-instrument")), QStringLiteral("2147483636"));
	}

	void affectedPresetBaseNoteShiftsTwice()
	{
		QCOMPARE(upgradePresetBaseNote(QStringLiteral("57"), QStringLiteral("zynaddsubfx")), QStringLiteral("81"));
	}

	void automatedBaseNoteStoredValueIsShifted()
	{
		// The stored value of an automated base note (57) must move with its
		// automation points, otherwise playback before the first point uses the old octave.
		int upgradedBaseNoteValue = 0;
		int upgradedTargetlessValue = 0;
		int upgradedBaseNoteElementValue = 0;
		upgradeAutomationPatterns(10, 3, upgradedBaseNoteValue, upgradedTargetlessValue, upgradedBaseNoteElementValue);
		QCOMPARE(upgradedBaseNoteElementValue, 69);
	}

	void malformedBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero()
	{
		// A base note whose saved id is not a number names no object. 0 is a valid saved
		// id (ProjectJournal::idToSave clears the top bit), so reading the failed
		// conversion as 0 must not make an unrelated automation object saved with id 0
		// look like this base note's target: its value would be shifted from 10 to 22.
		QList<QList<UpgradedPattern>> const tracks = upgradeAutomationSong(
			QStringLiteral("bad"), {QStringList{QStringLiteral("0")}});
		QCOMPARE(tracks.size(), 1);
		QCOMPARE(tracks.at(0).size(), 1);
		QCOMPARE(tracks.at(0).at(0).objectIds, QStringList{QStringLiteral("0")});
		QCOMPARE(tracks.at(0).at(0).firstValue, 10);
	}

	void overflowingBaseNoteIdDoesNotClaimAnAutomationObjectWithIdZero()
	{
		// The same for an id above uint's range: toUInt() fails on it as well, and the
		// failed conversion must not be recorded as the valid id 0.
		QList<QList<UpgradedPattern>> const tracks = upgradeAutomationSong(
			QStringLiteral("4294967296"), {QStringList{QStringLiteral("0")}});
		QCOMPARE(tracks.size(), 1);
		QCOMPARE(tracks.at(0).size(), 1);
		QCOMPARE(tracks.at(0).at(0).firstValue, 10);
	}

	void malformedAutomationObjectIdDoesNotTargetABaseNoteWithIdZero()
	{
		// The base note really is saved with id 0. An automation object whose id is not a
		// number names no object, so it must not be read as 0 and match that base note.
		// The pattern is mixed (one real base note target, one malformed object), so the
		// track splits: the original keeps only the malformed object and its value is not
		// shifted, the copy keeps only the base note target and its value is shifted.
		QList<QList<UpgradedPattern>> const tracks = upgradeAutomationSong(QStringLiteral("0"),
			{QStringList{QStringLiteral("0"), QStringLiteral("bad")}});
		QCOMPARE(tracks.size(), 2);
		QCOMPARE(tracks.at(0).size(), 1);
		QCOMPARE(tracks.at(0).at(0).objectIds, QStringList{QStringLiteral("bad")});
		QCOMPARE(tracks.at(0).at(0).firstValue, 10);
		QCOMPARE(tracks.at(1).size(), 1);
		QCOMPARE(tracks.at(1).at(0).objectIds, QStringList{QStringLiteral("0")});
		QCOMPARE(tracks.at(1).at(0).firstValue, 22);
	}

	void baseNoteIdZeroStillMatchesItsAutomationObject()
	{
		// The check must not reject the valid id 0: a base note saved with id 0 and an
		// object saved with id 0 are the same object, so its value is still shifted.
		QList<QList<UpgradedPattern>> const tracks = upgradeAutomationSong(
			QStringLiteral("0"), {QStringList{QStringLiteral("0")}});
		QCOMPARE(tracks.size(), 1);
		QCOMPARE(tracks.at(0).size(), 1);
		QCOMPARE(tracks.at(0).at(0).objectIds, QStringList{QStringLiteral("0")});
		QCOMPARE(tracks.at(0).at(0).firstValue, 22);
	}
};

QTEST_GUILESS_MAIN(UpgradeExtendedNoteRangeTest)

#include "UpgradeExtendedNoteRangeTest.moc"
