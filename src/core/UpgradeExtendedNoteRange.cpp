/*
 * UpgradeExtendedNoteRange.cpp - Upgrades the extended note range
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

#include "UpgradeExtendedNoteRange.h"

#include "Track.h"

#include <QDomElement>

#include <cassert>
#include <limits>
#include <set>
#include <vector>


namespace lmms
{

/**
 * @brief Used by the helper function that analyzes automation patterns.
 */
struct PatternAnalysisResult
{
	PatternAnalysisResult(bool hasBaseNoteAutomations, bool hasNonBaseNoteAutomations)
	{
		this->hasBaseNoteAutomations = hasBaseNoteAutomations;
		this->hasNonBaseNoteAutomations = hasNonBaseNoteAutomations;
	}
	bool hasBaseNoteAutomations;
	bool hasNonBaseNoteAutomations;
};

/**
 * @brief Reads the id an element was saved with.
 * @param element The element to read the id from.
 * @param id Set to the id if the read succeeds and left untouched otherwise.
 * @return false if the element does not carry an id that is a number.
 * A save file can carry a malformed id. 0 is a valid saved id (ProjectJournal::idToSave()
 * clears the top bit, so a real object can be saved with id 0), so the id a failed
 * conversion would give must not be used: it would alias that object.
 */
static bool readSavedId(QDomElement const & element, unsigned int & id)
{
	bool converted = false;
	unsigned int const value = element.attribute("id").toUInt(&converted);
	if (!converted)
	{
		return false;
	}
	id = value;
	return true;
}

/**
 * @brief Records the id of an automated base note so that its automations can be found later.
 * @param baseNote The saved base note element.
 * @param automatedBaseNoteIds The set of ids of automated base notes, extended by this id.
 * A base note whose saved id is not a number names no object, so no id is recorded for it.
 */
static void addAutomatedBaseNoteId(QDomElement const & baseNote, std::set<unsigned int> & automatedBaseNoteIds)
{
	unsigned int id = 0;
	if (readSavedId(baseNote, id))
	{
		automatedBaseNoteIds.insert(id);
	}
}

/**
 * @brief Checks if an element that automates something targets one of the automated base notes.
 * @param element The saved automation target element.
 * @param automatedBaseNoteIds The set of ids of automated base notes.
 * An id that is not a number names no object, so it never targets a base note.
 */
static bool isAutomatedBaseNoteId(QDomElement const & element, std::set<unsigned int> const & automatedBaseNoteIds)
{
	unsigned int id = 0;
	return readSavedId(element, id) && automatedBaseNoteIds.find(id) != automatedBaseNoteIds.end();
}

/**
 * @brief Helper function that checks for an automation pattern if it contains automation for
 * targets that are base notes and/or other targets.
 * @param automationPattern The automation pattern to be checked.
 * @param automatedBaseNoteIds A set of id of automated base notes that are used in the check.
 * @return A struct that contains the results.
 */
static PatternAnalysisResult analyzeAutomationPattern(QDomElement const & automationPattern, std::set<unsigned int> const & automatedBaseNoteIds)
{
	bool hasBaseNoteAutomations = false;
	bool hasNonBaseNoteAutomations = false;

		   // Iterate the objects. These contain the ids of the automated objects.
	QDomElement object = automationPattern.firstChildElement("object");
	while (!object.isNull())
	{
			   // Check if the automated object is a base note. An id that is not a number
			   // names no object, so it cannot be one of the base notes.
		if (isAutomatedBaseNoteId(object, automatedBaseNoteIds))
		{
			hasBaseNoteAutomations = true;
		}
		else
		{
			hasNonBaseNoteAutomations = true;
		}

		object = object.nextSiblingElement("object");
	}

	return PatternAnalysisResult(hasBaseNoteAutomations, hasNonBaseNoteAutomations);
}

static void fixNotePatterns(QDomNodeList & patterns)
{
	for (int i = 0; i < patterns.size(); ++i)
	{
		QDomNodeList notes = patterns.item(i).toElement().elementsByTagName("note");
		for (int j = 0; j < notes.size(); ++j)
		{
			QDomElement note = notes.item(j).toElement();
			if (note.hasAttribute("key"))
			{
				bool converted = false;
				int const currentKey = note.attribute("key").toInt(&converted);
				if (converted && currentKey <= std::numeric_limits<int>::max() - 12)
				{
					note.setAttribute("key", currentKey + 12);
				}
			}
		}
	}
}

/**
 * @brief Checks that a base note can be raised by @p semitones and still fit in an int.
 * A value that would overflow, or that is not a number (NaN fails both comparisons),
 * is left as it was saved.
 */
static bool canRaiseBaseNote(double const baseNote, int const semitones)
{
	return baseNote >= std::numeric_limits<int>::min() && baseNote <= std::numeric_limits<int>::max() - semitones;
}

static void fixInstrumentBaseNoteAndCollectIds(QDomElement & instrument, std::set<unsigned int> & automatedBaseNoteIds)
{
	// Raise the base note of every instrument by 12 to compensate for the change
	// of A4 key code from 57 to 69. This ensures that notes are labeled correctly.
	QDomElement instrumentParent = instrument.parentNode().toElement();

		   // Correct the base note of the instrument. Base notes which are automated are
		   // stored as elements. Non-automated base notes are stored as attributes.
	if (instrumentParent.hasAttribute("basenote"))
	{
		// Base notes can have float values in the save file, so the value is read as a
		// double and keeps its fraction. A value that is not a number, or that would
		// overflow int, is left as it was saved.
		bool converted = false;
		double const currentBaseNote = instrumentParent.attribute("basenote").toDouble(&converted);
		if (converted && canRaiseBaseNote(currentBaseNote, 12))
		{
			instrumentParent.setAttribute("basenote", currentBaseNote + 12);
		}
	}
	else
	{
		// Check if the instrument track has an automated base note.
		// Correct the value of the base note and collect their ids while doing so.
		// The ids are used later to find the automations that automate these corrected base
		// notes so that we can correct the automation values as well.
		QDomNodeList baseNotes = instrumentParent.elementsByTagName("basenote");
		for (int j = 0; j < baseNotes.size(); ++j)
		{
			QDomElement baseNote = baseNotes.item(j).toElement();
			if (!baseNote.isNull())
			{
				if (baseNote.hasAttribute("value"))
				{
					// Base notes can have float values in the save file, e.g. if the file
					// is saved after a linear automation has run on the base note. Therefore
					// it is fixed here as a float even if the nominal values of base notes
					// are integers.
					// A value that is not a number, or that would overflow int, is left as it was saved.
					bool converted = false;
					float const value = baseNote.attribute("value").toFloat(&converted);
					if (converted && canRaiseBaseNote(value, 12))
					{
						baseNote.setAttribute("value", value + 12);
					}
				}

					   // The ids of base notes are of type jo_id_t which are in fact uint32_t.
					   // So let's just use these here to save some casting.
				addAutomatedBaseNoteId(baseNote, automatedBaseNoteIds);
			}
		}
	}
}

/**
 * @brief Helper method that fixes the values and out values for an automation pattern.
 * @param automationPattern The automation pattern to be fixed.
 */
static void fixAutomationPattern(QDomElement & automationPattern)
{
	QDomElement time = automationPattern.firstChildElement("time");
	while (!time.isNull())
	{
		// Automation patterns can automate base notes as floats
		// so we read and correct them as floats here. A node whose value cannot be read is
		// kept as it was saved, outValue included, because the outValue follows from the value.
		bool converted = false;
		float const value = time.attribute("value").toFloat(&converted);
		if (converted)
		{
			time.setAttribute("value", value + 12.);

			// The method "upgrade_automationNodes" adds some attributes
			// with the name "outValue". We have to correct these as well.
			// A missing or unreadable outValue is not invented or changed.
			bool outConverted = false;
			float const outValue = time.attribute("outValue").toFloat(&outConverted);
			if (outConverted)
			{
				time.setAttribute("outValue", outValue + 12.);
			}
		}

		time = time.nextSiblingElement("time");
	};
}

static void fixBaseNoteOnlyAutomationPatterns(QDomElement const & track, std::set<unsigned int> const & automatedBaseNoteIds)
{
	QDomElement automationPattern = track.firstChildElement("automationpattern");
	while (!automationPattern.isNull())
	{
		// Only patterns that actually target a base note are corrected. Patterns without
		// any target are left alone because no base note value was changed for them.
		auto const analysis = analyzeAutomationPattern(automationPattern, automatedBaseNoteIds);
		if (analysis.hasBaseNoteAutomations)
		{
			fixAutomationPattern(automationPattern);
		}

		automationPattern = automationPattern.nextSiblingElement("automationpattern");
	}
}

static bool affected(QDomElement & instrument)
{
	assert(instrument.hasAttribute("name"));
	QString const name = instrument.attribute("name");

	return name == "zynaddsubfx" ||
		name  == "vestige" || name == "lv2instrument" ||
		name  == "carlapatchbay" || name == "carlarack";
}

static bool parentAlreadyFixed(std::vector<QDomElement> const & fixedParents, QDomElement const & parent)
{
	for (QDomElement const & fixedParent : fixedParents)
	{
		if (fixedParent == parent)
		{
			return true;
		}
	}
	return false;
}

static void fixTrack(QDomElement & track, std::set<unsigned int> & automatedBaseNoteIds)
{
	if (!track.hasAttribute("type"))
	{
		return;
	}

	Track::Type const trackType = static_cast<Track::Type>(track.attribute("type").toInt());

		   // BB tracks need special handling because they contain a track container of their own
	if (trackType == Track::Type::Pattern)
	{
		// Assuming that a BB track cannot contain another BB track here...
		QDomNodeList subTracks = track.elementsByTagName("track");
		for (int i = 0; i < subTracks.size(); ++i)
		{
			QDomElement subTrack = subTracks.item(i).toElement();
			assert (static_cast<Track::Type>(subTrack.attribute("type").toInt()) != Track::Type::Pattern);
			fixTrack(subTrack, automatedBaseNoteIds);
		}
	}
	else
	{
		QDomNodeList instruments = track.elementsByTagName("instrument");

		// A track normally holds a single instrument, but a payload with
		// several <instrument> elements must not shift the shared base note
		// or the shared patterns once per element. Fix each distinct
		// instrument parent's base note once, and the track's patterns
		// once if any of its instruments is unaffected (see below).
		bool hasUnaffectedInstrument = false;
		std::vector<QDomElement> fixedInstrumentParents;
		fixedInstrumentParents.reserve(instruments.size());

		for (int i = 0; i < instruments.size(); ++i)
		{
			QDomElement instrument = instruments.item(i).toElement();
			QDomElement instrumentParent = instrument.parentNode().toElement();

			if (!parentAlreadyFixed(fixedInstrumentParents, instrumentParent))
			{
				fixedInstrumentParents.push_back(instrumentParent);
				fixInstrumentBaseNoteAndCollectIds(instrument, automatedBaseNoteIds);
			}

			if (!affected(instrument))
			{
				hasUnaffectedInstrument = true;
			}
		}

			   // Raise the pitch of all notes in patterns assigned to instruments not affected
			   // by #1857 by an octave. This negates the base note change for normal instruments,
			   // but leaves the MIDI-based instruments sounding an octave lower, preserving their
			   // pitch in existing projects. Patterns belong to the track, not to an individual
			   // instrument element, so they are shifted exactly once here.
		if (hasUnaffectedInstrument)
		{
			QDomNodeList patterns = track.elementsByTagName("pattern");
			fixNotePatterns(patterns);
		}
	}
}

static void fixAutomationTracks(QDomElement & song, std::set<unsigned int> const & automatedBaseNoteIds)
{
	// Now fix all the automation tracks.
	QDomNodeList tracks = song.elementsByTagName("track");

		   // We have to collect the tracks that we need to duplicate and cannot do this in-place
		   // because if we did the iteration might never stop.
	std::vector<QDomElement> tracksToDuplicate;
	tracksToDuplicate.reserve(tracks.size());

		   // Iterate the tracks again. This time work on all automation tracks.
	for (int i = 0; i < tracks.size(); ++i)
	{
		QDomElement currentTrack = tracks.item(i).toElement();
		if (static_cast<Track::Type>(currentTrack.attribute("type").toInt()) != Track::Type::Automation)
		{
			continue;
		}

			   // Check each track for the types of automations it contains in its patterns.
		bool containsPatternsWithBaseNoteTargets = false;
		bool containsPatternsWithNonBaseNoteTargets = false;

		QDomElement automationPattern = currentTrack.firstChildElement("automationpattern");
		while (!automationPattern.isNull())
		{
			auto const analysis = analyzeAutomationPattern(automationPattern, automatedBaseNoteIds);
			containsPatternsWithBaseNoteTargets |= analysis.hasBaseNoteAutomations;
			containsPatternsWithNonBaseNoteTargets |= analysis.hasNonBaseNoteAutomations;

			automationPattern = automationPattern.nextSiblingElement("automationpattern");
		}

		if (!containsPatternsWithBaseNoteTargets)
		{
			// No base notes are automated by this automation track so we have nothing to do
			continue;
		}
		else
		{
			if (!containsPatternsWithNonBaseNoteTargets)
			{
				// Only base note targets. This means we can simply keep the track and fix it.
				fixBaseNoteOnlyAutomationPatterns(currentTrack, automatedBaseNoteIds);
			}
			else
			{
				// The automation track has automations for base notes and other targets in its patterns.
				// We will later need to duplicate/split the track.
				tracksToDuplicate.push_back(currentTrack);
			}
		}
	}

		   // Now fix the tracks that need duplication/splitting
	for (QDomElement & track : tracksToDuplicate)
	{
		// First clone the original track
		QDomNode cloneOfTrack = track.cloneNode();

			   // Now that we have the original and the clone we can manipulate both of them.
			   // The original track will keep only patterns without base note automations.
			   // Note: for the original track these might also be automation patterns without
			   // any targets. We will keep these because they might have been saved by the users
			   // like this.
		QDomElement automationPattern = track.firstChildElement("automationpattern");
		while (!automationPattern.isNull())
		{
			auto const analysis = analyzeAutomationPattern(automationPattern, automatedBaseNoteIds);
			if (!analysis.hasBaseNoteAutomations)
			{
				// This pattern has no base note automations. Leave it alone.
				automationPattern = automationPattern.nextSiblingElement("automationpattern");
			}
			else if (!analysis.hasNonBaseNoteAutomations)
			{
				// The pattern only has base note automations. Remove it completely as it would become empty.
				QDomElement patternToRemove = automationPattern;
				automationPattern = automationPattern.nextSiblingElement("automationpattern");
				track.removeChild(patternToRemove);
			}
			else
			{
				// The pattern itself is mixed. Remove the base note objects.
				QDomElement object = automationPattern.firstChildElement("object");
				while (!object.isNull())
				{
					if (isAutomatedBaseNoteId(object, automatedBaseNoteIds))
					{
						QDomElement objectToRemove = object;
						object = object.nextSiblingElement("object");
						automationPattern.removeChild(objectToRemove);
					}
					else
					{
						object = object.nextSiblingElement("object");
					}
				}

				automationPattern = automationPattern.nextSiblingElement("automationpattern");
			}
		}

			   // The clone will only keep non-empty patterns with base note automations
			   // and the values of the patterns will be corrected.
		automationPattern = cloneOfTrack.firstChildElement("automationpattern");
		while (!automationPattern.isNull())
		{
			auto const analysis = analyzeAutomationPattern(automationPattern, automatedBaseNoteIds);
			if (analysis.hasBaseNoteAutomations)
			{
				// This pattern has base note automations. Remove all other ones and fix the pattern.
				QDomElement object = automationPattern.firstChildElement("object");
				while (!object.isNull())
				{
					if (!isAutomatedBaseNoteId(object, automatedBaseNoteIds))
					{
						QDomElement objectToRemove = object;
						object = object.nextSiblingElement("object");
						automationPattern.removeChild(objectToRemove);
					}
					else
					{
						object = object.nextSiblingElement("object");
					}
				}

				fixAutomationPattern(automationPattern);

				automationPattern = automationPattern.nextSiblingElement("automationpattern");
			}
			else
			{
				// The pattern has no base note automations. Remove it completely.
				QDomElement patternToRemove = automationPattern;
				automationPattern = automationPattern.nextSiblingElement("automationpattern");
				cloneOfTrack.removeChild(patternToRemove);
			}
		}
		track.parentNode().appendChild(cloneOfTrack);
	}
}


UpgradeExtendedNoteRange::UpgradeExtendedNoteRange(QDomElement & domElement) :
	m_domElement(domElement)
{
}

void UpgradeExtendedNoteRange::upgrade()
{
	QDomElement song = m_domElement.firstChildElement("song");
	while (!song.isNull())
	{
		// This set will later contain all ids of automated base notes. They are
		// used to find out which automation patterns must to be corrected, i.e. to
		// check if an automation pattern has one or more base notes as its target.
		std::set<unsigned int> automatedBaseNoteIds;

		QDomElement trackContainer = song.firstChildElement("trackcontainer");
		while (!trackContainer.isNull())
		{
			QDomElement track = trackContainer.firstChildElement("track");
			while (!track.isNull())
			{
				fixTrack(track, automatedBaseNoteIds);

				track = track.nextSiblingElement("track");
			}

			trackContainer = trackContainer.nextSiblingElement("trackcontainer");
		}

		fixAutomationTracks(song, automatedBaseNoteIds);

		song = song.nextSiblingElement("song");
	};

	if (m_domElement.elementsByTagName("song").item(0).isNull())
	{
		// Dealing with a preset, not a song
		QDomNodeList presets = m_domElement.elementsByTagName("instrumenttrack");
		if (presets.item(0).isNull()) { return; }
		QDomElement preset = presets.item(0).toElement();
		// Common correction for all instrument presets (make base notes match the new MIDI range).
		// NOTE: Many older presets do not have any basenote defined, assume they were "made for 57".
		// (Specifying a default like this also happens to fix a FileBrowser bug where previews of presets
		// with undefined basenote always play with the basenote inherited from previously played preview.)
		bool converted = false;
		double const oldBase = preset.attribute("basenote", "57").toDouble(&converted);
		// Extra correction for Zyn, VeSTige, LV2 and Carla (to preserve the original buggy behavior).
		QDomNodeList instruments = presets.item(0).toElement().elementsByTagName("instrument");
		int shift = 12;
		if (!instruments.isEmpty())
		{
			QDomElement instrument = instruments.item(0).toElement();
			if (affected(instrument))
			{
				shift += 12;
			}
		}
		// Both corrections are applied as one shift. A base note that is not a number, or that
		// would overflow int, is left as it was saved.
		if (converted && canRaiseBaseNote(oldBase, shift))
		{
			preset.setAttribute("basenote", oldBase + shift);
		}
	}
}

} // namespace lmms
