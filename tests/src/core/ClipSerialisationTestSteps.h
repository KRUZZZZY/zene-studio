/*
 * ClipSerialisationTestSteps.h - MIDI step counts and cloning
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

//! Luna cluster 3261: `MidiClip::loadSettings()` reset `m_steps` only when it
//! was exactly 0, so a project carrying a negative or astronomically large
//! `steps` loaded it verbatim. `MidiClipView`'s beat step-menu then evaluates
//! `(at.x() - BORDER_WIDTH) * m_steps` and `m_steps - 1` in `int`, which
//! overflows for exactly those values.
//!
//! `m_steps` is private (only `gui::MidiClipView` is a friend), so the value
//! is observed the way the project file states it: `saveState()` writes the
//! `steps` attribute, and a load of a malformed one must not survive it.
void ClipSerialisationTest::aMalformedStepCountDoesNotSurviveALoad()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(track != nullptr);
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	QVERIFY(clip != nullptr);

	QDomDocument doc;
	QDomElement parent = doc.createElement("track");
	const QDomElement authored = clip->saveState(doc, parent);
	const int sane = authored.attribute("steps").toInt();
	QVERIFY(sane > 0);

	// the loader's own reset rule still holds for 0 (unchanged behaviour)
	for (const QString& malformed : {QStringLiteral("-2147483648"), QStringLiteral("2147483647"),
									  QStringLiteral("-1"), QStringLiteral("0")})
	{
		QDomElement broken = authored.cloneNode(true).toElement();
		broken.setAttribute("steps", malformed);
		clip->restoreState(broken);

		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const int loaded = clip->saveState(doc2, parent2).attribute("steps").toInt();
		QVERIFY2(loaded > 0, qPrintable(QStringLiteral("steps=\"%1\" loaded as %2")
									   .arg(malformed).arg(loaded)));
		QVERIFY2(loaded <= sane * 64,
				 qPrintable(QStringLiteral("steps=\"%1\" loaded as %2, wildly out of range")
							.arg(malformed).arg(loaded)));
	}
}

//! The other side of the same load: a pattern longer than one bar is legitimate (addSteps and
//! cloneSteps grow it), and a multi-bar step count must come back from a save and load unchanged.
void ClipSerialisationTest::aMultiBarStepCountSurvivesALoad()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(track != nullptr);
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	QVERIFY(clip != nullptr);

	QDomDocument doc;
	QDomElement parent = doc.createElement("track");
	const QDomElement authored = clip->saveState(doc, parent);
	for (const QString& steps : {QStringLiteral("256"), QStringLiteral("1024")})
	{
		QDomElement wide = authored.cloneNode(true).toElement();
		wide.setAttribute("steps", steps);
		clip->restoreState(wide);

		QDomDocument doc2;
		QDomElement parent2 = doc2.createElement("track");
		const int loaded = clip->saveState(doc2, parent2).attribute("steps").toInt();
		QCOMPARE(loaded, steps.toInt());
	}
}

//! Clone Steps (the beat clip's duplicate-the-pattern action) must clone the whole step
//! note, chance included: a 50% step cloned at 100% plays every pass instead of every
//! other, which is a different pattern wearing the same pitches. The velocity jitter
//! and the ratchet (conditions.repeats) are the same class of per-step setting and are
//! pinned here beside the chance, so the clone cannot quietly go back to cherry-picking
//! the fields that happened to exist when it was written.
void ClipSerialisationTest::cloningStepsPreservesChanceAndTheOtherStepSettings()
{
	auto* track = dynamic_cast<InstrumentTrack*>(Track::create(Track::Type::Instrument, Engine::getSong()));
	QVERIFY(track != nullptr);
	auto* clip = dynamic_cast<MidiClip*>(track->createClip(TimePos(0)));
	QVERIFY(clip != nullptr);
	const int stepsPerBar = TimePos::stepsPerBar();
	QVERIFY(stepsPerBar > 5);

	Note* source = clip->addStepNote(2);
	QVERIFY(source != nullptr);
	source->setKey(65);
	source->setLength(TimePos(36));
	source->setVolume(static_cast<volume_t>(140));
	source->setPanning(static_cast<panning_t>(25));
	source->setProbability(0.5f);
	source->setVelocityJitter(0.25f);
	NoteConditions conditions;
	conditions.repeats = 2;
	source->setConditions(conditions);
	source->setMuted(true);
	source->setSlide(true);
	source->rememberTiming();
	source->setSelected(true);
	source->setIsPlaying(true);

	// An untouched step beside it: the default chance must stay the default.
	QVERIFY(clip->addStepNote(5) != nullptr);

	clip->cloneSteps();

	const Note* original = clip->noteAtStep(2);
	const Note* cloned = clip->noteAtStep(2 + stepsPerBar);
	QVERIFY(original != nullptr);
	QVERIFY(cloned != nullptr);
	QVERIFY(cloned->pos() == TimePos::stepPosition(2 + stepsPerBar));
	QCOMPARE(cloned->key(), 65);
	QVERIFY(cloned->length() == TimePos(36));
	QCOMPARE(cloned->getVolume(), static_cast<volume_t>(140));
	QCOMPARE(cloned->getPanning(), static_cast<panning_t>(25));
	QCOMPARE(cloned->probability(), 0.5f);
	QCOMPARE(cloned->velocityJitter(), 0.25f);
	QCOMPARE(cloned->conditions().repeats, 2);
	QCOMPARE(cloned->muted(), true);
	QCOMPARE(cloned->slide(), true);
	QCOMPARE(cloned->type(), Note::Type::Step);
	QVERIFY(cloned->id() != original->id());
	// Transient edit/playback state is not a setting: a fresh clone is not
	// selected or playing just because its source was, and the source's
	// pre-quantise timing (kept for the source's position) must not travel
	// to the clone's new position.
	QCOMPARE(cloned->selected(), false);
	QCOMPARE(cloned->isPlaying(), false);
	QCOMPARE(cloned->hasUnquantisedTiming(), false);

	const Note* defaultClone = clip->noteAtStep(5 + stepsPerBar);
	QVERIFY(defaultClone != nullptr);
	QCOMPARE(defaultClone->probability(), 1.f);
	QCOMPARE(defaultClone->velocityJitter(), 0.f);

	// The source is untouched by being cloned, and no extra notes appear.
	QCOMPARE(original->probability(), 0.5f);
	QCOMPARE(clip->notes().size(), std::size_t{4});

	// Cloning the doubled pattern again carries the chance into the next copy too.
	clip->cloneSteps();
	const Note* twiceCloned = clip->noteAtStep(2 + 2 * stepsPerBar);
	QVERIFY(twiceCloned != nullptr);
	QCOMPARE(twiceCloned->probability(), 0.5f);
	QCOMPARE(twiceCloned->velocityJitter(), 0.25f);
	QCOMPARE(twiceCloned->conditions().repeats, 2);
}
