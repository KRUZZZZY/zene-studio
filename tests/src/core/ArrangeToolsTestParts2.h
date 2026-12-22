/*
 * ArrangeToolsTestParts2.h - included by ArrangeToolsTest.cpp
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

void ArrangeToolsTest::sectionsAreSpansWithUndo() {
	QVERIFY(!ArrangementSections::instance().shouldPersist());
	const ControlResult added = run(QStringLiteral("section.add"), {{QStringLiteral("start"), 0}, {QStringLiteral("end"), 768},
		{QStringLiteral("name"), QStringLiteral("Verse")}});
	QVERIFY2(added.ok, qPrintable(added.errorMessage));
	const QString id = added.result.value(QStringLiteral("section")).toString();
	QVERIFY(run(QStringLiteral("section.set"), {{QStringLiteral("section"), id}, {QStringLiteral("name"), QStringLiteral("Verse 1")}}).ok);
	QCOMPARE(ArrangementSections::instance().at(100)->name, QStringLiteral("Verse 1"));
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("song"));
	ArrangementSections::instance().save(doc, root);
	QCOMPARE(root.firstChildElement().firstChildElement().attribute(QStringLiteral("name")), QStringLiteral("Verse 1"));
	QVERIFY(run(QStringLiteral("section.select"), {{QStringLiteral("section"), id}}).ok);
	const ControlResult removed = run(QStringLiteral("section.remove"), {{QStringLiteral("section"), id}});
	QVERIFY2(removed.ok, qPrintable(removed.errorMessage));
	QCOMPARE(removed.result.value(QStringLiteral("removed")).toString(), id);
	QVERIFY(ArrangementSections::instance().sections().isEmpty());
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the remove
	QCOMPARE(ArrangementSections::instance().at(100)->name, QStringLiteral("Verse 1"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the rename
	QCOMPARE(ArrangementSections::instance().at(100)->name, QStringLiteral("Verse"));
	QVERIFY(run(QStringLiteral("control.undo")).ok);  // the add
	QVERIFY(ArrangementSections::instance().sections().isEmpty());
	QCOMPARE(run(QStringLiteral("section.add"), {{QStringLiteral("start"), 100}, {QStringLiteral("end"), 50}}).errorKind, ControlErrorKind::InvalidArgs);
}
void ArrangeToolsTest::aSectionReplacementRefusesAnInvalidSpan() {
	ArrangementSections& sections = ArrangementSections::instance();
	const int id = sections.add(0, 768, QStringLiteral("Verse"), QString());
	QVERIFY(id > 0);
	ArrangementSection reversed{id, 100, 50, QStringLiteral("Reversed"), QString()};
	QVERIFY(!sections.replace(id, reversed));   // end before start
	QCOMPARE(sections.find(id)->end, tick_t{768});
	ArrangementSection empty{id, 300, 300, QStringLiteral("Empty"), QString()};
	QVERIFY(!sections.replace(id, empty));     // no span at all
	QCOMPARE(sections.find(id)->end, tick_t{768});
	ArrangementSection negative{id, -100, 200, QStringLiteral("Negative"), QString()};
	QVERIFY(!sections.replace(id, negative));   // starting before the song
	QCOMPARE(sections.find(id)->start, tick_t{0});
	ArrangementSection good{id, 192, 960, QStringLiteral("Chorus"), QString()};
	QVERIFY(sections.replace(id, good));       // a real span still replaces
	QCOMPARE(sections.find(id)->name, QStringLiteral("Chorus"));
	QCOMPARE(sections.find(id)->id, id);       // and keeps the id it was found by
	sections.clear();
}
void ArrangeToolsTest::aNegativeSectionSpanIsRefusedOverTheCommands() {
	ArrangementSections& sections = ArrangementSections::instance();
	QCOMPARE(run(QStringLiteral("section.add"), {{QStringLiteral("start"), -5}, {QStringLiteral("end"), -1}}).errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY(sections.sections().isEmpty());
	const int id = sections.add(0, 768, QStringLiteral("Verse"), QString());
	QVERIFY(id > 0);
	const QString wireId = QStringLiteral("sec-%1").arg(id);
	QCOMPARE(run(QStringLiteral("section.set"), {{QStringLiteral("section"), wireId}, {QStringLiteral("start"), -5}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(run(QStringLiteral("section.set"), {{QStringLiteral("section"), wireId}, {QStringLiteral("end"), -1}}).errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(sections.find(id)->start, tick_t{0});
	QCOMPARE(sections.find(id)->end, tick_t{768});
	sections.clear();
}
void ArrangeToolsTest::aMalformedSectionSpanIsNotReadAsTickZero() {
	ArrangementSections& sections = ArrangementSections::instance();
	QDomDocument doc;
	QDomElement list = doc.createElement(QStringLiteral("sections"));
	QDomElement bad = doc.createElement(QStringLiteral("section"));
	bad.setAttribute(QStringLiteral("id"), 1);
	bad.setAttribute(QStringLiteral("start"), QStringLiteral("oops"));
	bad.setAttribute(QStringLiteral("end"), 192);
	list.appendChild(bad);
	QDomElement noStart = doc.createElement(QStringLiteral("section"));
	noStart.setAttribute(QStringLiteral("id"), 2);
	noStart.setAttribute(QStringLiteral("end"), 192);
	list.appendChild(noStart);
	QDomElement noEnd = doc.createElement(QStringLiteral("section"));
	noEnd.setAttribute(QStringLiteral("id"), 3);
	noEnd.setAttribute(QStringLiteral("start"), 0);
	list.appendChild(noEnd);
	QDomElement good = doc.createElement(QStringLiteral("section"));
	good.setAttribute(QStringLiteral("id"), 4);
	good.setAttribute(QStringLiteral("start"), 96);
	good.setAttribute(QStringLiteral("end"), 288);
	good.setAttribute(QStringLiteral("name"), QStringLiteral("Chorus"));
	list.appendChild(good);
	sections.load(list);
	QCOMPARE(sections.sections().size(), 1);        // only the one that reads as a real span
	QVERIFY(sections.at(96) != nullptr);
	QCOMPARE(sections.at(96)->name, QStringLiteral("Chorus"));
	QCOMPARE(sections.at(96)->start, tick_t{96});    // and it keeps the start it was written with
	sections.clear();
}
void ArrangeToolsTest::aQuietStretchIsCutOut() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	SampleClip* clip = loudQuietLoud(track);
	const ControlResult cut = run(QStringLiteral("clip.remove_silence"), {{QStringLiteral("clip"), control::clipIdOf(clip)}});
	QVERIFY2(cut.ok, qPrintable(cut.errorMessage));
	QCOMPARE(cut.result.value(QStringLiteral("removed")).toInt(), 1);
	QCOMPARE(track->getClips().size(), std::size_t{2});  // the loud parts either side
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(track->getClips().size(), std::size_t{1});
}
void ArrangeToolsTest::aQuietStretchIsMeasuredInTheClipsOwnRate() {
	const int engineRate = static_cast<int>(Engine::audioEngine()->outputSampleRate());
	const auto engineFramesPerTick = static_cast<int>(Engine::framesPerTick());
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	// 72 engine-frames-per-tick of silence is 36 ticks at the sample's own rate: under the default
	// min_length of 48 ticks, so nothing qualifies. The engine scalar (48 ticks) would have cut it.
	SampleClip* clip = loudQuietLoudAtRate(track, engineRate * 2, engineFramesPerTick * 96, engineFramesPerTick * 72);
	QCOMPARE(run(QStringLiteral("clip.remove_silence"), {{QStringLiteral("clip"), control::clipIdOf(clip)}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(track->getClips().size(), std::size_t{1});  // untouched
}
void ArrangeToolsTest::aQuietStretchShorterThanOneTickIsNotRemoved() {
	auto* track = dynamic_cast<SampleTrack*>(Track::create(Track::Type::Sample, Engine::getSong()));
	constexpr int sampleRate = 44101;
	const float framesPerTick = Engine::framesPerTick(sampleRate);
	const int quietFrames = static_cast<int>(framesPerTick);
	QVERIFY(framesPerTick > static_cast<float>(quietFrames));  // this sample rate makes one tick fractional
	SampleClip* clip = loudQuietLoudAtRate(track, sampleRate, 8, quietFrames);
	const ControlResult result = run(QStringLiteral("clip.remove_silence"),
		{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("min_length"), 1}});
	QCOMPARE(result.errorKind, ControlErrorKind::NotFound);
	QCOMPARE(track->getClips().size(), std::size_t{1});  // the clip was not cut
}
void ArrangeToolsTest::aClipListRefusesATrackThatIsNotThere() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	track->createClip(TimePos(0));
	QCOMPARE(run(QStringLiteral("clip.list"), {{QStringLiteral("track"), QStringLiteral("trk-999999")}}).errorKind,
		ControlErrorKind::NotFound);
	QCOMPARE(run(QStringLiteral("clip.list"), {{QStringLiteral("track"), control::trackIdOf(track)}}).result.value(QStringLiteral("count")).toInt(), 1);
}
void ArrangeToolsTest::noTransientWithoutAudio() {
	Engine::getSong()->setPlayPos(5000);  // the current mode's play head, the one the command reads
	QCOMPARE(run(QStringLiteral("arrangement.next_transient")).errorKind, ControlErrorKind::NotFound);
}
void ArrangeToolsTest::tabMovesToTheNextTransient() {
	test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));  // a new song: one clip of four bursts
	Engine::getSong()->setPlayPos(30);
	const ControlResult next = run(QStringLiteral("arrangement.next_transient"));
	QVERIFY2(next.ok, qPrintable(next.errorMessage));
	const int at = next.result.value(QStringLiteral("position_ticks")).toInt();
	QVERIFY2(std::abs(at - 58) <= 6, qPrintable(QStringLiteral("next transient at %1, burst at 58").arg(at)));  // the detector's window
	QCOMPARE(static_cast<int>(Engine::getSong()->getPlayPos().getTicks()), at);
	const ControlResult back = run(QStringLiteral("arrangement.next_transient"), {{QStringLiteral("direction"), QStringLiteral("previous")}});
	QVERIFY2(back.ok, qPrintable(back.errorMessage));
	const int before = back.result.value(QStringLiteral("position_ticks")).toInt();
	QVERIFY2(std::abs(before - 10) <= 6, qPrintable(QStringLiteral("previous transient at %1, burst at 10").arg(before)));
	QCOMPARE(static_cast<int>(Engine::getSong()->getPlayPos().getTicks()), before);
}
void ArrangeToolsTest::nextTransientDoesNotLeaveTheVisibleClip() {
	SampleClip* clip = test::sampleClipOf(test::burstAudio(200, {10, 58, 106, 154}));
	clip->setStartTimeOffset(TimePos(100));  // its later source bursts now map past the 200-tick clip end
	Engine::getSong()->setPlayPos(170);      // still inside the visible clip
	const ControlResult next = run(QStringLiteral("arrangement.next_transient"));
	QCOMPARE(next.errorKind, ControlErrorKind::NotFound);
	QCOMPARE(Engine::getSong()->getPlayPos().getTicks(), tick_t{170});  // no seek outside the clip
}
void ArrangeToolsTest::aClipBecomesAScore() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(48), TimePos(0), 60), false);    // C4, a quarter
	clip->addNote(Note(TimePos(48), TimePos(0), 64), false);    // E4 with it: a chord
	clip->addNote(Note(TimePos(240), TimePos(96), 69), false);  // A4 from beat 3, across the bar line
	const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Test"));
	QVERIFY(xml.contains(QStringLiteral("<step>C</step>")));
	QVERIFY(xml.contains(QStringLiteral("<octave>4</octave>")));
	QVERIFY(xml.contains(QStringLiteral("<chord/>")));
	QVERIFY(xml.contains(QStringLiteral("<tie type=\"start\"/>")));  // the A is tied into bar 2
	QCOMPARE(xml.count(QStringLiteral("<measure ")), 2);
	QVERIFY(!xml.contains(QStringLiteral("<backup>")));  // one length per start: one voice, as before W6
	QCOMPARE(run(QStringLiteral("clip.export_musicxml"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("path"), QStringLiteral("/tmp/x.mid")}}).errorKind,
		ControlErrorKind::InvalidArgs);
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("score.musicxml"));
	const ControlResult written = run(QStringLiteral("clip.export_musicxml"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("path"), path}});
	QVERIFY2(written.ok, qPrintable(written.errorMessage));
	QCOMPARE(written.result.value(QStringLiteral("notes")).toInt(), 3);
	QCOMPARE(written.result.value(QStringLiteral("path")).toString(), path);
	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QString onDisk = QString::fromUtf8(file.readAll());
	QVERIFY(onDisk.contains(QStringLiteral("<chord/>")));
	QCOMPARE(onDisk.count(QStringLiteral("<measure ")), 2);  // the same score the function above builds, in 4/4
}
void ArrangeToolsTest::theScoreSuffixIsCaseInsensitive() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(48), TimePos(0), 60), false);
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	for (const QString& name : {QStringLiteral("score.MUSICXML"), QStringLiteral("score.XML"),
			QStringLiteral("score.MusicXml")})
	{
		const QString path = dir.filePath(name);
		const ControlResult written = run(QStringLiteral("clip.export_musicxml"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("path"), path}});
		QVERIFY2(written.ok, qPrintable(QStringLiteral("%1: %2").arg(name, written.errorMessage)));
		QCOMPARE(written.result.value(QStringLiteral("path")).toString(), path);
		QVERIFY2(QFileInfo::exists(path), qPrintable(name));
	}
	// And a suffix that is not an XML one at all is still refused.
	QCOMPARE(run(QStringLiteral("clip.export_musicxml"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("path"), dir.filePath(QStringLiteral("score.mid"))}}).errorKind,
		ControlErrorKind::InvalidArgs);
}
void ArrangeToolsTest::aChordOfMixedLengthsBecomesVoices() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(48), TimePos(0), 64), false);   // E4, a quarter
	clip->addNote(Note(TimePos(192), TimePos(0), 48), false);  // C3 under it, held for the whole bar
	clip->addNote(Note(TimePos(48), TimePos(48), 67), false);  // G4 on beat 2, while the C3 still sounds
	const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Voices"));
	QCOMPARE(xml.count(QStringLiteral("<measure ")), 1);
	QCOMPARE(xml.count(QStringLiteral("<backup>")), 1);
	QVERIFY(!xml.contains(QStringLiteral("<chord/>")));  // two lengths are two voices, not one chord
	// The held note keeps its whole bar, untied, in voice 2.
	static const QRegularExpression held(QStringLiteral("<step>C</step>\\s*<octave>3</octave>\\s*</pitch>\\s*"
		"<duration>192</duration>\\s*<voice>2</voice>"));
	QVERIFY2(held.match(xml).hasMatch(), qPrintable(xml));
	QVERIFY(!xml.contains(QStringLiteral("<tie ")));
	// Voice 1 carries the melody: E4 and G4, a quarter each, then a half rest.
	static const QRegularExpression melody(QStringLiteral("<step>G</step>\\s*<octave>4</octave>\\s*</pitch>\\s*"
		"<duration>48</duration>\\s*<voice>1</voice>"));
	QVERIFY(melody.match(xml).hasMatch());
	QVERIFY(xml.contains(QStringLiteral("<duration>96</duration>")));
}
void ArrangeToolsTest::aHeldNoteKeepsItsLengthWhenTheChordUnderItChanges() {
	// 5311: voices were picked by length rank at each start, so a note held from tick 0 landed in a voice that the
	// next start's chord reused, and laidOut() cut it short at tick 12.
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	const std::vector<std::array<int, 3>> notes = {{24, 0, 60}, {48, 0, 62}, {12, 12, 64}, {24, 12, 65}, {36, 12, 67}};  // length, start, key
	for (const auto& [length, start, key] : notes)
	{
		clip->addNote(Note(TimePos(length), TimePos(start), key), false);
	}
	const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Held"));
	QVERIFY(!xml.isEmpty());
	QVERIFY(!xml.contains(QStringLiteral("<tie ")));  // nothing was cut, so nothing is tied
	const std::vector<std::tuple<const char*, int, int>> expected = {{"C", 4, 24}, {"D", 4, 48}, {"E", 4, 12}, {"F", 4, 24}, {"G", 4, 36}};
	for (const auto& [step, octave, duration] : expected)
	{
		const QRegularExpression pattern(QStringLiteral("<step>%1</step>\\s*<octave>%2</octave>\\s*</pitch>\\s*<duration>%3</duration>")
			.arg(QLatin1String(step)).arg(octave).arg(duration));
		QVERIFY2(pattern.match(xml).hasMatch(), qPrintable(QStringLiteral("%1%2 should last %3 ticks").arg(QLatin1String(step)).arg(octave).arg(duration)));
	}
}
void ArrangeToolsTest::aScoreRefusesTicksTooLargeToSnap() {
	// 3471: snapping did `ticks + Grid / 2` in int, so a note at the top of the tick range wrapped negative and
	// the score silently dropped it. A tick no score can hold is refused: an empty score, and no file.
	constexpr tick_t top = std::numeric_limits<tick_t>::max();
	for (const auto& [pos, length] : {std::pair{top - 1, tick_t{1}}, std::pair{top - 10, tick_t{20}}, std::pair{top, tick_t{0}}})
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(48), TimePos(0), 60), false);
		clip->addNote(Note(TimePos(length), TimePos(pos), 62), false);
		const QString what = QStringLiteral("note at %1 for %2").arg(pos).arg(length);
		QVERIFY2(musicXmlOf(*clip, 4, 4, QStringLiteral("Big")).isEmpty(), qPrintable(what));
		QTemporaryDir dir;
		QVERIFY(dir.isValid());
		const QString path = dir.filePath(QStringLiteral("big.musicxml"));
		const ControlResult refused = run(QStringLiteral("clip.export_musicxml"),
			{{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("path"), path}});
		QVERIFY2(!refused.ok, qPrintable(what));
		QCOMPARE(refused.errorKind, ControlErrorKind::Refused);
		QVERIFY2(!QFileInfo::exists(path), qPrintable(what));
	}
}
void ArrangeToolsTest::aScoreRefusesATimeSignatureTooLargeForTheBarLength() {
	// 3472: `DefaultTicksPerBar * numerator` was an int product, so a huge numerator wrapped (undefined behaviour)
	// into a bogus bar length. A bar no score can hold is refused (empty score); a large but sound one is kept.
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(48), TimePos(0), 60), false);
	constexpr int top = std::numeric_limits<int>::max();
	for (const int numerator : {top, top / 2, top / 192 + 1, 12000000})
	{
		const QString what = QStringLiteral("numerator %1").arg(numerator);
		QVERIFY2(musicXmlOf(*clip, numerator, 4, QStringLiteral("Big")).isEmpty(), qPrintable(what));
		QVERIFY2(musicXmlOf(*clip, numerator, 1, QStringLiteral("Big")).isEmpty(), qPrintable(what));
	}
	// A huge numerator over an equally huge denominator is a bar of one beat: well inside the range, so kept.
	const QString equal = musicXmlOf(*clip, top, top, QStringLiteral("Equal"));
	QVERIFY(equal.contains(QStringLiteral("<beats>%1</beats>").arg(top)));
	// An ordinary signature is unchanged.
	QVERIFY(!musicXmlOf(*clip, 7, 8, QStringLiteral("Seven")).isEmpty());
}
void ArrangeToolsTest::aNegativeNoteKeepsItsOwnGridLine() {
	// The score's grid is a 64th (3 ticks). `(ticks + Grid / 2) / Grid` adds the half step BEFORE a division that
	// truncates TOWARD ZERO, so it rounded a negative tick UP: -3, already on a grid line, came out as 0 and -5 as
	// -3. A note lying before the clip's tick 0 was then drawn inside the score's first bar, a whole 64th or more
	// off the line it sits on. The rounding is symmetric now, so the note stays where it is - before the score -
	// and leaves that bar as rests.
	for (const tick_t at : {tick_t{-3}, tick_t{-2}})  // on the line, and one tick off it: both round to 0 before the fix
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(3), TimePos(at), 60), false);  // C4, one 64th, ending at or before tick 0
		const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Negative"));
		QVERIFY2(!xml.contains(QStringLiteral("<step>")),
			qPrintable(QStringLiteral("a note at %1 was drawn inside the score: %2").arg(at).arg(xml)));
		QCOMPARE(xml.count(QStringLiteral("<measure ")), 1);  // one bar of rest
	}
	// A note that starts before the score but reaches into it is still drawn from the bar line: the fix must not
	// drop what the clip can hear.
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(8), TimePos(-5), 64), false);  // E4 from tick -5, so three of its ticks sound
	const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Crossing"));
	QVERIFY2(xml.count(QStringLiteral("<step>")) == 1, qPrintable(xml));
	QVERIFY2(xml.contains(QStringLiteral("<step>E</step>")), qPrintable(xml));
	QVERIFY2(xml.contains(QStringLiteral("<duration>3</duration>")), qPrintable(xml));  // from tick 0 to its snapped end
}
void ArrangeToolsTest::aCrossingNoteHasNoDanglingTie() {
	// A note starting before tick 0 reaches into the first measure as a 64th: the score cannot write the part
	// before tick 0, so that fragment has nothing tied into it and must not carry a dangling tie stop.
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(8), TimePos(-5), 64), false);  // E4 from -5 to tick 3
		const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("Crossing"));
		QCOMPARE(xml.count(QStringLiteral("<step>E</step>")), 1);
		QVERIFY2(xml.contains(QStringLiteral("<duration>3</duration>")), qPrintable(xml));  // the sounding part is kept
		QVERIFY2(!xml.contains(QStringLiteral("<tie type=\"stop\"/>")),
			qPrintable(QStringLiteral("a dangling tie stop has no tie start to match: %1").arg(xml)));
		QVERIFY2(!xml.contains(QStringLiteral("<tie ")), qPrintable(xml));  // nothing was cut inside the score
	}
	// A longer crossing note: its ties inside the score are legitimate and must stay, balanced, first a start.
	{
		auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
		auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
		clip->addNote(Note(TimePos(336), TimePos(-48), 60), false);  // C4 from -48 to tick 288: a bar and a half inside
		const QString xml = musicXmlOf(*clip, 4, 4, QStringLiteral("CrossingLong"));
		QVERIFY2(xml.count(QStringLiteral("<step>C</step>")) == 2, qPrintable(xml));  // one fragment in each bar
		QVERIFY2(xml.count(QStringLiteral("<tie type=\"start\"/>")) == 1, qPrintable(xml));  // tied onward inside the score
		QVERIFY2(xml.count(QStringLiteral("<tie type=\"stop\"/>")) == 1, qPrintable(xml));  // the second value tied in from the first
		QVERIFY2(xml.indexOf(QStringLiteral("<tie type=\"start\"/>")) >= 0
				&& xml.indexOf(QStringLiteral("<tie type=\"start\"/>")) < xml.indexOf(QStringLiteral("<tie type=\"stop\"/>")),
			qPrintable(QStringLiteral("a stop before any start is a dangling tie: %1").arg(xml)));
	}
}
void ArrangeToolsTest::notesRotateInsideTheClip() {
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	clip->addNote(Note(TimePos(24), TimePos(0), 60), false);
	clip->addNote(Note(TimePos(24), TimePos(144), 64), false);
	clip->changeLength(TimePos(192));
	QVERIFY(run(QStringLiteral("note.rotate"), {{QStringLiteral("clip"), control::clipIdOf(clip)}, {QStringLiteral("amount"), 96}}).ok);
	QCOMPARE(clip->notes()[0]->pos().getTicks(), tick_t{48});   // 144 + 96 wrapped
	QCOMPARE(clip->notes()[0]->key(), 64);
	QCOMPARE(clip->notes()[1]->pos().getTicks(), tick_t{96});
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(clip->notes()[0]->key(), 60);
}
