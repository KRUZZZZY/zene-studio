/*
 * NotePlaybackTestArticulations.h - articulation playback and map validation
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

void NotePlaybackTest::anArticulationPlaysItsKeyswitchFirst() {
	Note* note = oneNote();
	const QString track = control::trackIdOf(m_track);
	QCOMPARE(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), QJsonArray{QJsonObject{{QStringLiteral("keyswitch"), 200}}}}}).errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track}, {QStringLiteral("articulations"),
		QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("legato")}}, QJsonObject{{QStringLiteral("name"), QStringLiteral("staccato")},
			{QStringLiteral("keyswitch"), 25}}}}}).ok);
	QCOMPARE(m_track->articulations().indexOf(QStringLiteral("Staccato")), 2);
	const ControlResult listed = run(QStringLiteral("track.articulations"), {{QStringLiteral("track"), track}});
	QVERIFY2(listed.ok, qPrintable(listed.errorMessage));
	const QJsonArray map = listed.result.value(QStringLiteral("articulations")).toArray();
	QCOMPARE(map.size(), 2);  // in order: a note's 'articulation' is the 1-based index into it
	QCOMPARE(map.at(1).toObject().value(QStringLiteral("keyswitch")).toInt(), 25);
	QVERIFY(run(QStringLiteral("note.edit"), edit(note, {{QStringLiteral("articulation"), 2}})).ok);
	// Q050-015: the keyswitch is a MIDI key sent to the instrument ahead of the note, no play handle of its own
	// (ArticulationPlaybackTest reads what the instrument is handed); the note's handle is the only one.
	QCOMPARE(playFrom(0, 1), (QList<int>{60}));
	// Saved with the track, and one undo takes the map away.
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("track"));
	m_track->articulations().save(element);
	QVERIFY(element.attribute(QStringLiteral("articulations")).contains(QStringLiteral("staccato")));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the note's articulation
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the map
	QVERIFY(m_track->articulations().empty());
}
void NotePlaybackTest::aMalformedArticulationJsonWarnsAndLoadsWithNone() {
	oneNote();
	QVERIFY(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), control::trackIdOf(m_track)},
		{QStringLiteral("articulations"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("legato")}}}}}).ok);
	QCOMPARE(m_track->articulations().indexOf(QStringLiteral("Legato")), 1);
	QDomDocument doc;
	QDomElement truncated = doc.createElement(QStringLiteral("track"));
	truncated.setAttribute(QStringLiteral("articulations"), QStringLiteral("[{\"name\":\"legato\","));
	QDomElement notAnArray = doc.createElement(QStringLiteral("track"));
	notAnArray.setAttribute(QStringLiteral("articulations"), QStringLiteral("{\"name\":\"legato\"}"));
	WarningCapture warnings;
	m_track->articulations().load(truncated);
	QVERIFY(m_track->articulations().empty());
	QVERIFY2(warnings.texts().join(QLatin1Char('\n')).contains(QStringLiteral("could not be read")),
		qPrintable(warnings.texts().join(QLatin1Char('\n'))));
	m_track->articulations().load(notAnArray);
	QVERIFY(m_track->articulations().empty());
	QVERIFY2(warnings.texts().join(QLatin1Char('\n')).contains(QStringLiteral("could not be read")),
		qPrintable(warnings.texts().join(QLatin1Char('\n'))));
}
void NotePlaybackTest::duplicateArticulationNamesAreRefusedCaseInsensitively() {
	oneNote();
	const QString track = control::trackIdOf(m_track);
	QVERIFY(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("legato")}}}}}).ok);
	const QJsonArray before = m_track->articulations().toJson();
	// The same name again, in another case, and the exact same name: both refused, map unchanged.
	for (const QString& name : {QStringLiteral("LEGATO"), QStringLiteral("legato")})
	{
		const ControlResult result = run(QStringLiteral("track.articulations_set"),
			{{QStringLiteral("track"), track}, {QStringLiteral("articulations"), QJsonArray{
				QJsonObject{{QStringLiteral("name"), QStringLiteral("Legato")}},
				QJsonObject{{QStringLiteral("name"), name}}}}});
		QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
		QCOMPARE(m_track->articulations().toJson(), before);
	}
	// A legacy project file carrying the duplicate is preserved whole (round-2 review): every
	// entry, its order and its MIDI settings survive load, a note's 1-based reference still lands
	// on the same entry, and a save writes the map back unchanged instead of erasing it.
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("track"));
	element.setAttribute(QStringLiteral("articulations"),
		QStringLiteral("[{\"name\":\"Legato\",\"keyswitch\":20},{\"name\":\"Pizzicato\",\"program\":5},"
			"{\"name\":\"LEGATO\",\"controller\":11,\"value\":90}]"));
	WarningCapture warnings;
	ArticulationMap legacy;
	legacy.load(element);
	QCOMPARE(legacy.entries().size(), std::size_t{3});
	QCOMPARE(legacy.entries().at(0).name, QStringLiteral("Legato"));
	QCOMPARE(legacy.entries().at(0).keyswitch, 20);
	QCOMPARE(legacy.entries().at(1).name, QStringLiteral("Pizzicato"));
	QCOMPARE(legacy.entries().at(1).program, 5);
	QCOMPARE(legacy.entries().at(2).name, QStringLiteral("LEGATO"));
	QCOMPARE(legacy.entries().at(2).controller, 11);
	QCOMPARE(legacy.entries().at(2).value, 90);
	QVERIFY2(warnings.texts().join(QLatin1Char('\n')).contains(QStringLiteral("duplicate")),
		qPrintable(warnings.texts().join(QLatin1Char('\n'))));
	QVERIFY(legacy.at(3) != nullptr);
	QCOMPARE(legacy.at(3)->controller, 11);  // a note asking for entry 3 still gets its CC
	QCOMPARE(legacy.indexOf(QStringLiteral("LEGATO")), 3);  // exact spelling finds its own entry
	QCOMPARE(legacy.indexOf(QStringLiteral("legato")), 1);  // no exact match: first ignoring case
	QCOMPARE(legacy.indexOf(QStringLiteral("Pizzicato")), 2);
	QDomElement saved = doc.createElement(QStringLiteral("track"));
	legacy.save(saved);
	// Resaved unchanged as data (QJsonObject key order is the writer's, not the map's).
	QCOMPARE(QJsonDocument::fromJson(saved.attribute(QStringLiteral("articulations")).toUtf8()).array(), legacy.toJson());
	QCOMPARE(legacy.toJson(), QJsonDocument::fromJson(element.attribute(QStringLiteral("articulations")).toUtf8()).array());
	// Still: a NEW map (this track holds only "legato") with the duplicate is refused by the
	// command, and the legacy map stays put.
	QCOMPARE(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), QJsonArray{
			QJsonObject{{QStringLiteral("name"), QStringLiteral("Legato")}},
			QJsonObject{{QStringLiteral("name"), QStringLiteral("LEGATO")}}}}}).errorKind,
		ControlErrorKind::InvalidArgs);
	// Round 3 (provenance): on a track whose CURRENT map already holds the pair, an edit that
	// keeps the same case-folded count grandfathers through (unrelated edits stay possible),
	// while raising the count is refused with the map and the undo stack unchanged.
	m_track->articulations().load(element);
	const QJsonArray legacyMap = m_track->articulations().toJson();
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const int depthBefore = journal->undoDepth();
	QJsonArray three = legacyMap;
	QJsonObject moved = three.at(2).toObject();
	moved.insert(QStringLiteral("value"), 91);  // same names, same count: an unrelated change
	three.replace(2, moved);
	const ControlResult grandfathered = run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), three}});
	QVERIFY2(grandfathered.ok, qPrintable(grandfathered.errorMessage));
	QCOMPARE(m_track->articulations().entries().size(), std::size_t{3});
	QCOMPARE(m_track->articulations().entries().at(2).value, 91);
	QCOMPARE(journal->undoDepth(), depthBefore + 1);  // one honest undo step
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(m_track->articulations().entries().at(2).value, 90);
	const int depthAfterUndo = journal->undoDepth();
	QJsonArray four = m_track->articulations().toJson();
	four.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("leGato")}});
	const ControlResult refused = run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), four}});
	QCOMPARE(refused.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(m_track->articulations().toJson(), legacyMap);
	QCOMPARE(journal->undoDepth(), depthAfterUndo);
	// Genuinely different names still load, and indexOf stays case-insensitive for the one it finds.
	QVERIFY(run(QStringLiteral("track.articulations_set"), {{QStringLiteral("track"), track},
		{QStringLiteral("articulations"), QJsonArray{
			QJsonObject{{QStringLiteral("name"), QStringLiteral("Legato")}},
			QJsonObject{{QStringLiteral("name"), QStringLiteral("Staccato")}}}}}).ok);
	QCOMPARE(m_track->articulations().indexOf(QStringLiteral("LEGATO")), 1);
	QCOMPARE(m_track->articulations().indexOf(QStringLiteral("staccato")), 2);
	QCOMPARE(m_track->articulations().indexOf(QStringLiteral("Missing")), 0);
}
void NotePlaybackTest::anInvalidArticulationLeavesNoPrefixLoaded() {
	oneNote();
	QDomDocument doc;
	QDomElement element = doc.createElement(QStringLiteral("track"));
	element.setAttribute(QStringLiteral("articulations"),
		QStringLiteral("[{\"name\":\"legato\"},{\"keyswitch\":25}]"));  // the second entry has no name
	WarningCapture warnings;
	m_track->articulations().load(element);
	QVERIFY(m_track->articulations().empty());  // not the valid prefix alone, which would save back as the whole map
	QVERIFY2(warnings.texts().join(QLatin1Char('\n')).contains(QStringLiteral("could not be read")),
		qPrintable(warnings.texts().join(QLatin1Char('\n'))));
}
