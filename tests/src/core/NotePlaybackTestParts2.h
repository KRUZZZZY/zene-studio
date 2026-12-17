/*
 * NotePlaybackTest.cpp - repeats, recurrence, articulations, chase, swing, lyrics and groups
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

void NotePlaybackTest::aLoopWrapCountPassesTheThirtyTwoBitLimit() {
	oneNote();
	Song* song = Engine::getSong();
	Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
	// A failed QCOMPARE returns from this function before its last lines, and a loop left on or a count left at
	// the 32-bit limit would fail the tests that run after it: the guard puts both back on every return path.
	struct RestoreLoop
	{
		Song* song;
		Timeline& timeline;
		std::uint64_t wraps;
		~RestoreLoop()
		{
			song->stop();
			timeline.setLoopEnabled(false);
			song->setLoopWrapsForTest(wraps);
		}
	} restore{song, timeline, song->loopWraps()};
	timeline.setLoopPoints(TimePos(0), TimePos(48));
	timeline.setLoopEnabled(true);
	song->setPlayPos(0, Song::PlayMode::Song);
	MidiPlayback::instance().stopped();
	const std::uint64_t limit = 0xFFFFFFFFull;
	song->setLoopWrapsForTest(limit);
	song->playSong();
	QCOMPARE(static_cast<std::uint64_t>(song->loopWraps()), limit);
	for (int period = 0; period < 2000 && song->loopWraps() == limit; ++period) { Engine::audioEngine()->renderNextPeriod(); }
	QCOMPARE(static_cast<std::uint64_t>(song->loopWraps()), limit + 1);
	QCOMPARE(MidiPlayback::instance().pass(), 1);
}
void NotePlaybackTest::aWrapJumpLargerThanIntMaxDoesNotOverflowThePassCount() {
	MidiPlayback& playback = MidiPlayback::instance();
	// A failed QCOMPARE returns before the last lines: the guard puts the pass back to a fresh
	// start on every return path, so later tests do not inherit a huge/negative pass.
	struct ResetPass
	{
		MidiPlayback& playback;
		~ResetPass()
		{
			playback.stopped();
			playback.tickPlayed(0, 0);
		}
	} reset{playback};
	playback.stopped();
	playback.tickPlayed(10, 5);
	QCOMPARE(static_cast<std::uint64_t>(playback.pass()), std::uint64_t{0});  // wraps before the start are no pass
	// INT_MAX + 1 wraps between two ticks: static_cast<int>(that) is INT_MIN, so a pass counter
	// narrowed to int reads negative here instead of the true wide count.
	const std::uint64_t jump = static_cast<std::uint64_t>(std::numeric_limits<int>::max()) + 1;
	playback.tickPlayed(11, 5 + jump);
	QCOMPARE(static_cast<std::uint64_t>(playback.pass()), jump);
	// The recurrence reads pass % length: the even pass above is the first of every two.
	NoteConditions firstOfTwo;
	firstOfTwo.recurLength = 2;
	firstOfTwo.recurMask = 1;
	QVERIFY(firstOfTwo.recursOnPass(playback.pass()));
	// One more wrap: the pass keeps counting in the wide type, now odd.
	playback.tickPlayed(12, 5 + jump + 1);
	QCOMPARE(static_cast<std::uint64_t>(playback.pass()), jump + 1);
	QVERIFY(!firstOfTwo.recursOnPass(playback.pass()));
}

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
void NotePlaybackTest::aLoopedClipPlaysItsStartAgain() {
	Note* note = oneNote(60, 24);
	m_clip->changeLength(TimePos(384));
	QVERIFY(playFrom(96).isEmpty());  // no loop: nothing starts at 96
	QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}, {QStringLiteral("length"), 96}}).ok);
	QCOMPARE(playFrom(96), (QList<int>{60}));  // 96 folds to 0, where the note is
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(m_clip->clipEdits().loopTicks, 0);
	(void) note;
}
void NotePlaybackTest::recurrenceSelectsThePassesOfALocallyLoopedClip() {
	// A note shorter than the 24-tick local loop leaves an observable gap after each start.
	Note* note = oneNote(60, 18);
	m_clip->changeLength(TimePos(96));
	QVERIFY(run(QStringLiteral("clip.set_loop"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)},
		{QStringLiteral("length"), 24}}).ok);
	QCOMPARE(playFrom(0).size(), 1);  // pass 0, tick 0: it plays before any recurrence is set
	QVERIFY(run(QStringLiteral("note.edit"), edit(note, {{QStringLiteral("recur_length"), 2},
		{QStringLiteral("recur_mask"), 1}})).ok);
	QCOMPARE(m_clip->notes().front()->conditions().recurLength, 2);
	// The same pair through the agent's reading of the clip (Q050-242): what the properties box
	// and the socket driven by a user both see, not only the model.
	const ControlResult read = run(QStringLiteral("roll.get_state"), {{QStringLiteral("clip"), control::clipIdOf(m_clip)}});
	QVERIFY(read.ok);
	const QJsonObject row = read.result.value(QStringLiteral("notes")).toArray().at(0).toObject();
	QCOMPARE(row.value(QStringLiteral("recur_length")).toInt(), 2);
	QCOMPARE(row.value(QStringLiteral("recur_mask")).toInt(), 1);

	Song* song = Engine::getSong();
	Timeline& timeline = song->getTimeline(Song::PlayMode::Song);
	const bpm_t tempo = song->getTempo();
	struct Restore
	{
		Song* song;
		Timeline& timeline;
		bpm_t tempo;
		~Restore()
		{
			song->stop();
			timeline.setLoopEnabled(false);
			song->setTempo(tempo);
		}
	} restore{song, timeline, tempo};
	// The song pass is four times the clip loop: each selected pass must produce four starts,
	// while the clip's three internal loop wraps must leave MidiPlayback::pass() unchanged.
	song->setTempo(180);
	timeline.setLoopPoints(TimePos(0), TimePos(96));
	timeline.setLoopEnabled(true);

	// Which song pass sounds the note: render a good many periods and record the pass at each
	// trigger. The note ends six ticks before its local loop restarts, so count distinct STARTS.
	const auto soundsOnPasses = [&](int periods) {
		QList<int> passes;
		song->setPlayPos(0, Song::PlayMode::Song);
		MidiPlayback::instance().stopped();
		song->playSong();
		int live = 0;
		for (int period = 0; period < periods; ++period)
		{
			Engine::audioEngine()->renderNextPeriod();
			const QList<int> keys = handleKeys(m_track);
			// A handle appearing is a start; the count of handles is 0 or 1 with one note.
			if (keys.size() > live) { passes << MidiPlayback::instance().pass(); }
			live = keys.size();
		}
		song->stop();
		for (int period = 0; period < 64 && !handleKeys(m_track).isEmpty(); ++period) { Engine::audioEngine()->renderNextPeriod(); }
		return passes;
	};

	// The first-of-two mask sounds only on even song passes. Each selected pass has four starts
	// (the clip's local repeats); an odd song pass has none. This distinguishes the song-pass
	// mask from incorrectly advancing it at each local clip-loop wrap.
	const QList<int> passes = soundsOnPasses(6000);
	QVERIFY2(passes.size() >= 12, qPrintable(QStringLiteral("only %1 local starts across passes 0, 2 and 4").arg(passes.size())));
	for (int pass : passes) { QCOMPARE(pass % 2, 0); }
	QCOMPARE(passes.count(0), 4);
	QCOMPARE(passes.count(2), 4);
	QCOMPARE(passes.count(4), 4);

	// Mask 0 with a positive length means NO pass, opposite of length 0 (every pass).
	QVERIFY(run(QStringLiteral("note.edit"), edit(m_clip->notes().front(), {{QStringLiteral("recur_length"), 2},
		{QStringLiteral("recur_mask"), 0}})).ok);
	QVERIFY2(soundsOnPasses(2000).isEmpty(), "a positive length with mask 0 plays on no pass");
	QVERIFY(run(QStringLiteral("note.edit"), edit(m_clip->notes().front(), {{QStringLiteral("recur_length"), 0},
		{QStringLiteral("recur_mask"), 0}})).ok);
	QVERIFY2(!soundsOnPasses(600).isEmpty(), "length 0 plays on every pass, the neutral pair");
}
void NotePlaybackTest::aRecurrencePairRoundTripsThroughTheProjectFile() {
	Note* note = oneNote(60, 24);
	m_clip->addNote(Note(TimePos(24), TimePos(48), 64), false);
	QVERIFY(run(QStringLiteral("note.edit"), edit(note, {{QStringLiteral("recur_length"), 4},
		{QStringLiteral("recur_mask"), 5}})).ok);

	// The clip's own element carries the optional pair; a note with none writes neither attribute.
	QDomDocument document;
	QDomElement element = document.createElement(QStringLiteral("midiclip"));
	m_clip->saveState(document, element);
	document.appendChild(element);  // a detached element has no serialization of its own
	const QString saved = document.toString();
	QVERIFY2(saved.contains(QStringLiteral("recl=\"4\"")), qPrintable(saved.left(4000)));
	QVERIFY2(saved.contains(QStringLiteral("recm=\"5\"")), qPrintable(saved.left(4000)));
	QCOMPARE(saved.count(QStringLiteral("recl=")), 1);

	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString project = QDir(dir.path()).filePath(QStringLiteral("recurrence.mmp"));
	QVERIFY(Engine::getSong()->saveProjectFile(project));
	QVERIFY(run(QStringLiteral("project.new")).ok);
	Engine::getSong()->loadProject(project);
	MidiClip* reloaded = nullptr;
	for (Track* track : Engine::getSong()->tracks())
	{
		if (auto* instrument = dynamic_cast<InstrumentTrack*>(track))
		{
			if (instrument->numOfClips() > 0) { reloaded = dynamic_cast<MidiClip*>(instrument->getClip(0)); }
		}
	}
	QVERIFY(reloaded != nullptr);
	QCOMPARE(static_cast<int>(reloaded->notes().size()), 2);
	const Note* a = reloaded->notes().front();
	QCOMPARE(a->conditions().recurLength, 4);
	QCOMPARE(a->conditions().recurMask, 5);
	QVERIFY(a->conditions().recursOnPass(0) && !a->conditions().recursOnPass(1)
		&& a->conditions().recursOnPass(2) && !a->conditions().recursOnPass(3));
	// The neutral note wrote no recurrence at all: an old project still saves byte-identically.
	const Note* b = reloaded->notes().at(1);
	QCOMPARE(b->conditions().recurLength, 0);
	QCOMPARE(b->conditions().recurMask, 0);
	QDomDocument reread;
	QDomElement again = reread.createElement(QStringLiteral("midiclip"));
	reloaded->saveState(reread, again);
	reread.appendChild(again);
	QCOMPARE(reread.toString().count(QStringLiteral("recl=")), 1);
	// ...and the reloaded pair is what the agent surface reads back (Q050-242: the readback the
	// properties box and a socket client both use, not a private model path).
	const ControlResult state = run(QStringLiteral("roll.get_state"),
		{{QStringLiteral("clip"), control::clipIdOf(reloaded)}});
	QVERIFY(state.ok);
	const QJsonArray rows = state.result.value(QStringLiteral("notes")).toArray();
	QCOMPARE(rows.size(), 2);
	QCOMPARE(rows.at(0).toObject().value(QStringLiteral("recur_length")).toInt(), 4);
	QCOMPARE(rows.at(0).toObject().value(QStringLiteral("recur_mask")).toInt(), 5);
	QCOMPARE(rows.at(1).toObject().value(QStringLiteral("recur_length")).toInt(), 0);
	QCOMPARE(rows.at(1).toObject().value(QStringLiteral("recur_mask")).toInt(), 0);
}
void NotePlaybackTest::chaseSoundsANotePlaybackStartsInside() {
	oneNote();
	QVERIFY(playFrom(96).isEmpty());  // off by default: playback as it always was
	QVERIFY(run(QStringLiteral("transport.midi_options"), {{QStringLiteral("chase"), true}}).ok);
	QCOMPARE(playFrom(96), (QList<int>{60}));
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(!MidiPlayback::instance().chase());
}
void NotePlaybackTest::chasedNoteFollowsTheChordAtThePlayhead() {
	// Key 61 (C#) snaps to 60 under C major (sounding at the note's onset, tick 0) and to 62
	// under G major (sounding at tick 240, where playback seeks into the sustained note).
	oneNote(61, 384);
	Song* song = Engine::getSong();
	QVERIFY(song != nullptr);
	ChordEvent cMajor;
	cMajor.pos = 0;
	cMajor.length = 192;
	cMajor.root = 0;
	QVERIFY(song->chordTrack().set(cMajor));
	ChordEvent gMajor;
	gMajor.pos = 192;
	gMajor.length = 192;
	gMajor.root = 7;
	QVERIFY(song->chordTrack().set(gMajor));
	QVERIFY(song->chordTrack().setFollow(m_track->id(), ChordFollowMode::Chord));
	QVERIFY(run(QStringLiteral("transport.midi_options"), {{QStringLiteral("chase"), true}}).ok);
	const QList<int> atStart = playFrom(0);
	const QList<int> chased = playFrom(240);
	song->chordTrack().clear();
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QVERIFY(!MidiPlayback::instance().chase());
	QCOMPARE(atStart, (QList<int>{60}));
	QCOMPARE(chased, (QList<int>{62}));
}
void NotePlaybackTest::swingDelaysTheOffBeatsOnly() {
	MidiPlayback& playback = MidiPlayback::instance();
	QCOMPARE(playback.delayFrames(12, 100.f, 48000), f_cnt_t{0});
	QVERIFY(run(QStringLiteral("transport.groove"), {{QStringLiteral("swing"), 0.5}}).ok);
	QCOMPARE(playback.delayFrames(0, 100.f, 48000), f_cnt_t{0});
	QCOMPARE(playback.delayFrames(12, 100.f, 48000), f_cnt_t{600});  // half of a 12-tick step
	QCOMPARE(playback.delayFrames(24, 100.f, 48000), f_cnt_t{0});
	QVERIFY(playback.shouldPersist());
	QVERIFY(run(QStringLiteral("transport.groove"), {{QStringLiteral("grid"), QStringLiteral("8th")}}).ok);
	QCOMPARE(playback.delayFrames(12, 100.f, 48000), f_cnt_t{0});
	QCOMPARE(playback.delayFrames(24, 100.f, 48000), f_cnt_t{1200});
	QVERIFY(run(QStringLiteral("transport.midi_options"), {{QStringLiteral("offset_ms"), 10}}).ok);
	QCOMPARE(playback.delayFrames(0, 100.f, 48000), f_cnt_t{480});
	for (int i = 0; i < 3; ++i) { QVERIFY(run(QStringLiteral("control.undo")).ok); }
	QCOMPARE(playback.swing(), 0.f);
	QCOMPARE(playback.offsetMs(), 0);
	QVERIFY(!playback.shouldPersist());
	QCOMPARE(run(QStringLiteral("transport.groove"), {{QStringLiteral("swing"), 0.9}}).errorKind, ControlErrorKind::InvalidArgs);
}
void NotePlaybackTest::perNoteLyricsRequireText() {
	Note* note = oneNote();
	const QString clip = control::clipIdOf(m_clip);
	QVERIFY(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}, {QStringLiteral("text"), QStringLiteral("original")}}).ok);
	const ControlResult result = run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip},
		{QStringLiteral("lyrics"), QJsonArray{QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)}}}}});
	QCOMPARE(lyricText(note->conditions().lyric), QStringLiteral("original"));
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
}
void NotePlaybackTest::perNoteLyricsRequireStringText() {
	Note* note = oneNote();
	const QString clip = control::clipIdOf(m_clip);
	QVERIFY(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}, {QStringLiteral("text"), QStringLiteral("original")}}).ok);
	const ControlResult result = run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip},
		{QStringLiteral("lyrics"), QJsonArray{QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)}, {QStringLiteral("text"), 42}}}}});
	QCOMPARE(lyricText(note->conditions().lyric), QStringLiteral("original"));
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
}
void NotePlaybackTest::lyricsRejectBothInputFormsTogether() {
	Note* note = oneNote();
	const QString clip = control::clipIdOf(m_clip);
	QVERIFY(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}, {QStringLiteral("text"), QStringLiteral("original")}}).ok);
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const int depthBefore = journal->undoDepth();
	const ControlResult result = run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip},
		{QStringLiteral("text"), QStringLiteral("ignored")},
		{QStringLiteral("lyrics"), QJsonArray{QJsonObject{{QStringLiteral("note"), control::noteIdOf(note)},
			{QStringLiteral("text"), QStringLiteral("per note")}}}}});
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(lyricText(note->conditions().lyric), QStringLiteral("original"));
	QCOMPARE(journal->undoDepth(), depthBefore);
}
void NotePlaybackTest::lyricsReportEveryNoteTheyWrite() {
	oneNote();
	for (int i = 1; i < 3; ++i) { m_clip->addNote(Note(TimePos(24), TimePos(i * 48), 60 + i), false); }
	const QString clip = control::clipIdOf(m_clip);
	QVERIFY(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}, {QStringLiteral("text"), QStringLiteral("a b c")}}).ok);
	const ControlResult result = run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip},
		{QStringLiteral("text"), QStringLiteral("solo")}});
	QVERIFY2(result.ok, qPrintable(result.errorMessage));
	QCOMPARE(result.result.value(QStringLiteral("set")).toInt(), 3);
	QCOMPARE(result.result.value(QStringLiteral("syllables")).toInt(), 1);
	QStringList sung;
	for (const Note* note : m_clip->notes()) { sung << lyricText(note->conditions().lyric); }
	QCOMPARE(sung, (QStringList{QStringLiteral("solo"), QString(), QString()}));
}
void NotePlaybackTest::nonFiniteSwingLoadsBounded() {
	MidiPlayback& playback = MidiPlayback::instance();
	const float nan = std::numeric_limits<float>::quiet_NaN();
	playback.setSwing(nan, 2 * MidiPlayback::DefaultSwingGrid);
	QVERIFY(std::isfinite(playback.swing()));
	QVERIFY(playback.swing() >= 0.f);
	QVERIFY(playback.swing() <= MidiPlayback::MaxSwing);
	playback.setSwing(std::numeric_limits<float>::infinity(), MidiPlayback::DefaultSwingGrid);
	QVERIFY(std::isfinite(playback.swing()));
	QVERIFY(playback.swing() <= MidiPlayback::MaxSwing);
	playback.setSwing(std::numeric_limits<float>::lowest(), MidiPlayback::DefaultSwingGrid);
	QVERIFY(std::isfinite(playback.swing()));
	QVERIFY(playback.swing() >= 0.f);
	// The delayFrames() result must stay a real frame count throughout.
	QVERIFY(playback.delayFrames(12, 100.f, 48000) >= 0);
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
	QCOMPARE(playback.swing(), 0.f);
}
void NotePlaybackTest::nonDefaultSwingGridPersistsAtZeroSwing() {
	MidiPlayback& playback = MidiPlayback::instance();
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
	QVERIFY(!playback.shouldPersist());
	playback.setSwing(0.f, 2 * MidiPlayback::DefaultSwingGrid);
	QVERIFY2(playback.shouldPersist(), "8th-note grid at zero swing must persist");
	QCOMPARE(playback.swingGrid(), 2 * MidiPlayback::DefaultSwingGrid);
	// Round-trip through save()/load() keeps the grid.
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("song"));
	doc.appendChild(root);
	playback.save(doc, root);
	QCOMPARE(root.firstChildElement(QStringLiteral("midi-playback")).attribute(QStringLiteral("grid")),
		QString::number(2 * MidiPlayback::DefaultSwingGrid));
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
	playback.load(root.firstChildElement(QStringLiteral("midi-playback")));
	QCOMPARE(playback.swingGrid(), 2 * MidiPlayback::DefaultSwingGrid);
	QCOMPARE(playback.swing(), 0.f);
	// Positive swing on the default grid still persists; clearing does not.
	playback.setSwing(0.25f, MidiPlayback::DefaultSwingGrid);
	QVERIFY(playback.shouldPersist());
	playback.clear();
	QVERIFY(!playback.shouldPersist());
	QCOMPARE(playback.swingGrid(), MidiPlayback::DefaultSwingGrid);
}
void NotePlaybackTest::delayFramesStaysAFrameCount() {
	MidiPlayback& playback = MidiPlayback::instance();
	playback.setSwing(0.75f, MidiPlayback::DefaultSwingGrid);
	const float badTicks[] = {-1.f, -100.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()};
	for (const float framesPerTick : badTicks)
	{
		QCOMPARE(playback.delayFrames(12, framesPerTick, 44100), f_cnt_t{0});  // an off-beat, no swing
	}
	QCOMPARE(playback.delayFrames(12, 100.f, 44100), f_cnt_t{900});  // 0.75 of a 12-tick step at 100 frames a tick
	// The MIDI offset is not swing: it still delays a note when the tick length is unusable.
	QVERIFY(run(QStringLiteral("transport.midi_options"), {{QStringLiteral("offset_ms"), 10}}).ok);
	QCOMPARE(playback.delayFrames(12, -1.f, 44100), f_cnt_t{441});
	QCOMPARE(playback.delayFrames(0, -1.f, 44100), f_cnt_t{441});
	QVERIFY(run(QStringLiteral("control.undo")).ok);
	QCOMPARE(playback.offsetMs(), 0);
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
}
void NotePlaybackTest::swingRejectsValuesJustAboveMaximum() {
	MidiPlayback& playback = MidiPlayback::instance();
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
	const ControlResult result = run(QStringLiteral("transport.groove"), {{QStringLiteral("swing"), 0.75000001}});
	if (result.ok) { QVERIFY(run(QStringLiteral("control.undo")).ok); }
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(playback.swing(), 0.f);
	QCOMPARE(playback.swingGrid(), MidiPlayback::DefaultSwingGrid);
}
void NotePlaybackTest::swingRejectsTinyNegativeValues() {
	MidiPlayback& playback = MidiPlayback::instance();
	playback.setSwing(0.f, MidiPlayback::DefaultSwingGrid);
	const ControlResult result = run(QStringLiteral("transport.groove"), {{QStringLiteral("swing"), -1e-50}});
	QCOMPARE(result.errorKind, ControlErrorKind::InvalidArgs);
	QCOMPARE(playback.swing(), 0.f);
	QCOMPARE(playback.swingGrid(), MidiPlayback::DefaultSwingGrid);
}
void NotePlaybackTest::clipControllerUsesTheTrackOutputChannel() {
	oneNote();
	m_clip->setControllerPoints(ControllerKind::ControlChange, 7, {{0, 64}});
	MidiPort* port = m_track->midiPort();
	port->setOutputChannel(6);
	port->setMode(MidiPort::Mode::Output);
	const quint64 written = port->outputEventsWritten();

	m_track->playClipControllers(m_clip, 0, 0);

	QCOMPARE(port->outputEventsWritten(), written + 1);
}
void NotePlaybackTest::lyricsAndGroups() {
	oneNote();
	for (int i = 1; i < 5; ++i) { m_clip->addNote(Note(TimePos(24), TimePos(i * 48), 60 + i), false); }
	const QString clip = control::clipIdOf(m_clip);
	QCOMPARE(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}}).errorKind, ControlErrorKind::InvalidArgs);
	QVERIFY(run(QStringLiteral("note.lyrics"), {{QStringLiteral("clip"), clip}, {QStringLiteral("text"), QStringLiteral("Hal-le-lu-jah sing")}}).ok);
	QStringList sung;
	for (const Note* note : m_clip->notes()) { sung << lyricText(note->conditions().lyric); }
	QCOMPARE(sung, (QStringList{QStringLiteral("Hal-"), QStringLiteral("le-"), QStringLiteral("lu-"), QStringLiteral("jah"), QStringLiteral("sing")}));
	for (Note* note : m_clip->notes()) { note->setSelected(note->key() >= 62); }
	const ControlResult grouped = run(QStringLiteral("note.group"), {{QStringLiteral("clip"), clip}});
	QVERIFY2(grouped.ok, qPrintable(grouped.errorMessage));
	QCOMPARE(grouped.result.value(QStringLiteral("notes")).toInt(), 3);
	Note* last = m_clip->notes().back();
	QCOMPARE(last->conditions().group, 1);
	// Saved only when set, and read back whole.
	QDomDocument doc;
	QDomElement root = doc.createElement(QStringLiteral("root"));
	const QDomElement saved = last->saveState(doc, root);
	QCOMPARE(saved.attribute(QStringLiteral("lyr")), QStringLiteral("sing"));
	Note restored;
	restored.restoreState(saved);
	QVERIFY(restored.conditions() == last->conditions());
	QVERIFY(!m_clip->notes().front()->saveState(doc, root).hasAttribute(QStringLiteral("grp")));
	QVERIFY(run(QStringLiteral("note.ungroup"), {{QStringLiteral("clip"), clip}}).ok);
	QCOMPARE(m_clip->notes().back()->conditions().group, 0);
	QCOMPARE(run(QStringLiteral("note.group"), {{QStringLiteral("clip"), clip}, {QStringLiteral("scope"), QStringLiteral("clip")}}).result
		.value(QStringLiteral("group")).toInt(), 1);
}
void NotePlaybackTest::upDownArpeggioOfThreeToneChordKeepsTheMiddleTone() {
	oneNote();
	for (const auto direction : {InstrumentFunctionArpeggio::ArpDirection::UpAndDown, InstrumentFunctionArpeggio::ArpDirection::DownAndUp})
	{
		QDomDocument doc;
		QDomElement trackSettings = doc.createElement(QStringLiteral("instrumenttrack"));
		QDomElement arpeggio = doc.createElement(QStringLiteral("arpeggiator"));
		arpeggio.setAttribute(QStringLiteral("arp-enabled"), 1);
		arpeggio.setAttribute(QStringLiteral("arp"), 1); // The "Major" chord: three tones {0, 4, 7}.
		arpeggio.setAttribute(QStringLiteral("arprange"), 1);
		arpeggio.setAttribute(QStringLiteral("arprepeats"), 1);
		arpeggio.setAttribute(QStringLiteral("arpdir"), static_cast<int>(direction));
		arpeggio.setAttribute(QStringLiteral("arptime"), 25);
		trackSettings.appendChild(arpeggio);
		m_track->loadTrackSpecificSettings(trackSettings);
		QVERIFY(m_track->isArpeggioEnabled());

		// Render whole periods offline and record every key that sounds, so a dropped
		// middle tone is seen. Up-and-down cycles 60, 64, 67, 64; down-and-up inverts it.
		Song* song = Engine::getSong();
		song->setPlayPos(0, Song::PlayMode::Song);
		song->playSong();
		QList<int> sounded;
		for (int period = 0; period < 256; ++period)
		{
			Engine::audioEngine()->renderNextPeriod();
			for (int key : handleKeys(m_track)) { if (!sounded.contains(key)) { sounded << key; } }
		}
		song->stop();
		for (int period = 0; period < 64 && !handleKeys(m_track).isEmpty(); ++period) { Engine::audioEngine()->renderNextPeriod(); }

		std::sort(sounded.begin(), sounded.end());
		QStringList soundedText;
		for (int key : sounded) { soundedText << QString::number(key); }
		QVERIFY2(sounded.contains(60) && sounded.contains(64) && sounded.contains(67),
			qPrintable(QStringLiteral("direction %1 sounded keys: %2").arg(static_cast<int>(direction)).arg(soundedText.join(QLatin1Char(' ')))));
	}
}
void NotePlaybackTest::emptyPerNoteLyricsDoNotCreateAnUndoStep() {
	oneNote();
	const QString clip = control::clipIdOf(m_clip);
	ProjectJournal* journal = Engine::projectJournal();
	QVERIFY(journal != nullptr);
	const int depthBefore = journal->undoDepth();

	const ControlResult result = run(QStringLiteral("note.lyrics"),
		{{QStringLiteral("clip"), clip}, {QStringLiteral("lyrics"), QJsonArray{}}});
	QVERIFY2(result.ok, qPrintable(result.errorMessage));
	QCOMPARE(result.result.value(QStringLiteral("set")).toInt(), 0);
	QCOMPARE(journal->undoDepth(), depthBefore);
}
