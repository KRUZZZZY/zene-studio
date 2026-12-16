/*
 * DawProjectRead.cpp - a DAWproject document as the model.
 *
 * The reader half of feature row 37 (docs/FEATURE-LIST-0.3.0.md section 7). It
 * reads a file a FOREIGN program wrote as readily as one this module wrote, so
 * everything it does is a decision about a document it did not produce:
 *
 *   - The version is checked, not assumed. Project.xsd declares version="1.0"
 *     on the root and the README says the format "is version 1.0 and is
 *     stable"; a document declaring another MAJOR version is REFUSED with the
 *     version named. Reading a 2.0 document with 1.0's assumptions is how a
 *     format dialect starts.
 *   - A document with no <Project> root, no <Application>, or a <Tempo> whose
 *     value the engine will not accept is refused. <Application> and the root's
 *     version attribute are `use="required"` in Project.xsd, so their absence
 *     is a malformed document rather than a default.
 *   - A timeline that declares seconds AND carries notes is refused. LMMS
 *     places notes on a beat grid; converting a seconds timeline needs the
 *     tempo curve in force, and a silent misplacement is worse than a named
 *     refusal. (Audio timelines are seconds in the format's own example and are
 *     skipped whole: this module carries notes and not audio - LOSSY #1.)
 *   - Track elements NEST in the format and LMMS' container is FLAT, so a
 *     nested track is read at the container root and the relation is counted as
 *     lost. A document that nests is not refused - its tracks are all there.
 *   - Times are beats, and LMMS' grid is 48 ticks per beat, so a foreign time
 *     that is not on that grid is ROUNDED and counted (`rounded_times`). The
 *     count is reported rather than hidden, the same rule the SMF reader
 *     follows for a foreign division.
 *
 * WHAT IT DOES NOT READ, and says so: <Devices> (plugin and built-in device
 * state), <Channel>/<Sends>, fades, loop points, <Audio>, <Video>, <Markers>,
 * <Scenes> and <ClipSlot>. A document carrying any of them reads fine; the
 * parts this module does not carry are counted in the loss report instead of
 * being silently dropped.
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
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>

#include "DawProjectInterchange.h"
#include "DawProjectReadShared.h"
#include "TempoMap.h"

namespace lmms
{
namespace interchange
{

// The reader's own state and its attribute readers live in
// src/core/DawProjectReadShared.h, beside the walk over the track elements.
using namespace readdetail;

namespace
{

//! Leaves the caller's report describing the read that was ASKED FOR when it fails: `ok` false,
//! the refusal verbatim, and whatever @a collected had recorded before the read gave up (the
//! container's counts and deviations, the parser's). A caller that keeps one report across files
//! would otherwise read a refusal while the report still described the file before it.
void fillRefusalReport(DawProjectReadReport* report, const DawProjectReadReport& collected,
	const QString& error)
{
	if (report == nullptr) { return; }
	*report = collected;
	report->ok = false;
	report->error = error;
}

//! True when @a tempo is one the engine accepts (NaN is not: both comparisons fail); otherwise
//! false with state.error naming it - a <Tempo> and a tempo automation point alike.
bool tempoAccepted(double tempo, ReadState& state)
{
	if (tempo >= DawProjectMinTempo && tempo <= DawProjectMaxTempo) { return true; }
	state.error = QStringLiteral("the document's tempo %1 is outside the "
		"engine's own %2..%3").arg(tempo).arg(DawProjectMinTempo).arg(DawProjectMaxTempo);
	return false;
}

//! True when the engine will accept this metre (the same closed rule
//! TempoMap::validEvent applies: a numerator inside [1, 32] and a denominator
//! that is a power of two). Otherwise false, with state.error naming the value:
//! a metre the engine cannot hold is carried into the session as an unusable
//! signature, and the fallback of 4/4 would report a document's own silence.
bool meterAccepted(int numerator, int denominator, ReadState& state)
{
	if (numerator < TempoMapMinNumerator || numerator > TempoMapMaxNumerator)
	{
		state.error = QStringLiteral("the document's time signature numerator %1 is outside the "
			"engine's own %2..%3").arg(numerator).arg(TempoMapMinNumerator)
			.arg(TempoMapMaxNumerator);
		return false;
	}
	if (!isSupportedTempoMapDenominator(denominator))
	{
		state.error = QStringLiteral("the document's time signature denominator %1 is not one the "
			"engine's meter uses (a power of two up to %2)").arg(denominator)
			.arg(TempoMapLargestDenominator);
		return false;
	}
	return true;
}

//! The point's `time` attribute as BEATS on LMMS' 48-tick grid - the same
//! conversion the notes and clips go through, so an automation point off the
//! grid is normalised and counted (`rounded_times`) rather than kept as raw
//! beats. False - with state.error set - for a time the conversion refuses.
bool pointTime(const QXmlStreamAttributes& attributes, ReadState& state, double* beats)
{
	const double raw = doubleAttribute(attributes, state, QStringLiteral("time"), 0.0);
	if (!dawProjectBeatRepresentable(raw))
	{
		state.error = QStringLiteral("a map point at time %1 is not a time this engine's "
			"48-tick-per-beat grid can express").arg(raw, 0, 'g', 17);
		return false;
	}
	const qint64 ticks = ticksFromBeats(state, raw);
	if (!state.error.isEmpty()) { return false; }
	*beats = static_cast<double>(ticks) / DawProjectTicksPerQuarterNote;
	return true;
}

//! The unit in force for a WHOLE <TempoAutomation> element: its own `timeUnit`
//! when it declares one, else the document's own (beats) - a sibling <Lanes>
//! that declares a unit does not reach it. False - with state.error set - for
//! any effective unit besides beats. Seconds require a tempo-curve conversion
//! this module will not guess; other units are unsupported.
bool automationUnitAccepted(QXmlStreamReader& reader, ReadState& state, const QString& element)
{
	QString unit = attribute(reader.attributes(), QStringLiteral("timeUnit"));
	if (unit.isEmpty()) { unit = state.timeUnit; }
	if (unit == QLatin1String(DawProjectTimeUnit)) { return true; }
	if (unit == QLatin1String("seconds"))
	{
		state.error = QStringLiteral("a <%1> timeline declares timeUnit=\"seconds\"; this module "
			"places its points on a beat grid and will not guess the tempo curve that would "
			"convert them").arg(element);
	}
	else
	{
		state.error = QStringLiteral("a <%1> timeline declares unsupported timeUnit=\"%2\"; this "
			"module supports only timeUnit=\"beats\"").arg(element, unit);
	}
	return false;
}

//! One point of the map, read and checked: its time on the 48-tick grid, then
//! its value - a tempo or a metre - against the engine's own rule. False - with
//! state.error set - when either refuses.
bool parseAutomationPoint(const QXmlStreamAttributes& attributes, ReadState& state, bool isMeter)
{
	DawProjectPoint entry;
	entry.isMeter = isMeter;
	if (!pointTime(attributes, state, &entry.time)) { return false; }
	if (isMeter)
	{
		entry.numerator = intAttribute(attributes, state, QStringLiteral("numerator"), 4);
		entry.denominator = intAttribute(attributes, state, QStringLiteral("denominator"), 4);
		if (!meterAccepted(entry.numerator, entry.denominator, state)) { return false; }
		state.model->meterPoints.append(entry);
		return true;
	}
	entry.value = doubleAttribute(attributes, state, QStringLiteral("value"), 120.0);
	if (!tempoAccepted(entry.value, state)) { return false; }
	state.model->tempoPoints.append(entry);
	return true;
}

//! The points of one <TempoAutomation> (or, @a isMeter, <TimeSignatureAutomation>). Only
//! RealPoint / TimeSignaturePoint is read; other children are skipped. False - with state.error
//! set - for a tempo point the engine will not accept, as for the global <Tempo>.
bool parseAutomationPoints(QXmlStreamReader& reader, ReadState& state, bool isMeter)
{
	const QString element = isMeter ? QStringLiteral("TimeSignatureAutomation") : QStringLiteral("TempoAutomation");
	if (!automationUnitAccepted(reader, state, element)) { return false; }
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement() && reader.name() == element) { break; }
		if (!reader.isStartElement()) { continue; }
		const QStringView child = reader.name();
		const bool isPoint = isMeter
			? child == QLatin1String("TimeSignaturePoint")
			: child == QLatin1String("RealPoint");
		if (!isPoint) { skipElement(reader); continue; }
		if (!parseAutomationPoint(reader.attributes(), state, isMeter)) { return false; }
		skipElement(reader);
	}
	return true;
}

//! True for the element names whose content this reader CARRIES: a <Track>, and the <Channel> a track
//! or a mixer strip is written as. A skipped subtree that holds one of them is content this module
//! would have imported, so the skip is reported; a subtree that holds none is what the module's own
//! header lists as "does not read" (<Resources>, <Markers>, <Video>, <Devices>, ...) and stays silent.
template <typename Name>
bool structureElementName(Name name)
{
	return name == QLatin1String("Track") || name == QLatin1String("Channel");
}

//! Walk the subtree of the element the reader stands on WITHOUT keeping it, counting the <Track> and
//! <Channel> elements inside it and collecting the distinct names met (at most those two). Iterative,
//! not recursive: a hostile document must not choose the stack depth (skipCurrentElement() is a loop for
//! the same reason). Leaves the reader on the element's end tag, as skipElement() does.
int countStructureChildren(QXmlStreamReader& reader, QStringList* names)
{
	int held = 0;
	int depth = 0;
	while (!reader.atEnd())
	{
		reader.readNext();
		if (reader.isEndElement())
		{
			if (depth == 0) { break; }  // the element this walk started on
			--depth;
			continue;
		}
		if (!reader.isStartElement()) { continue; }
		++depth;
		if (!structureElementName(reader.name())) { continue; }
		++held;
		const QString name = reader.name().toString();
		if (!names->contains(name)) { names->append(name); }
	}
	return held;
}

/*! Consume an element this walk does not know, and REPORT it when a <Track> or a <Channel> sits inside
 *  it: the document's structure is damaged (an element renamed or misspelt), and without this the tracks
 *  it carries vanish with no refusal and no deviation at all - the import would replace the session with
 *  what is left and say nothing about the loss. An element carrying none of them is what the module
 *  does not carry, and stays silent as it always has. @a where names the parent it was found in, for the
 *  report; the number kept is bounded by DawProjectMaxStructureDeviations. */
void skipUnrecognisedStructure(QXmlStreamReader& reader, ReadState& state, const QString& where)
{
	if (!reader.isStartElement()) { skipElement(reader); return; }
	const QString skipped = reader.name().toString();
	QStringList names;
	const int held = countStructureChildren(reader, &names);
	if (held == 0) { return; }
	if (static_cast<int>(state.report->deviations.size()) >= DawProjectMaxStructureDeviations) { return; }
	state.report->deviations.push_back({QString::fromLatin1(DawProjectProjectEntry),
		QString::fromLatin1(DeviationDamagedStructure),
		QStringLiteral("the element <%1> inside %2 is not one this reader knows, and it holds %3 "
			"element(s) this reader carries (<%4>); what they hold was not imported")
			.arg(skipped, where).arg(held).arg(names.join(QLatin1String(">, <")))});
}

bool parseDocument(QXmlStreamReader& reader, ReadState& state)
{
	bool sawProject = false;
	bool sawApplication = false;
	while (!reader.atEnd())
	{
		reader.readNext();
		if (!reader.isStartElement()) { continue; }
		const auto element = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
		if (element == QLatin1String("Project"))
		{
			sawProject = true;
			const QXmlStreamAttributes attributes = reader.attributes();
			state.model->formatVersion = attribute(attributes, QStringLiteral("version"));
			if (!state.model->formatVersion.startsWith(
					QString::number(DawProjectMajorVersion) + QLatin1Char('.')))
			{
				state.error = QStringLiteral("the document declares DAWproject version %1; this "
					"module implements %2 exactly and will not read another MAJOR version with its "
					"own assumptions").arg(state.model->formatVersion,
						QString::fromLatin1(DawProjectVersionAttribute));
				return false;
			}
		}
		else if (element == QLatin1String("Application"))
		{
			const QXmlStreamAttributes attributes = reader.attributes();
			state.model->applicationName = attribute(attributes, QStringLiteral("name"));
			state.model->applicationVersion = attribute(attributes, QStringLiteral("version"));
			sawApplication = true;
			if (state.model->applicationName.isEmpty())
			{
				state.error = QStringLiteral("<Application> declares no name, which Project.xsd "
					"makes required");
				return false;
			}
			skipElement(reader);
		}
		else if (element == QLatin1String("Transport"))
		{
			while (!reader.atEnd())
			{
				reader.readNext();
				if (reader.isEndElement() && reader.name() == QLatin1String("Transport")) { break; }
				if (!reader.isStartElement()) { continue; }
				const QXmlStreamAttributes attributes = reader.attributes();
				if (reader.name() == QLatin1String("Tempo"))
				{
					state.model->tempo =
						doubleAttribute(attributes, state, QStringLiteral("value"), 120.0);
					if (!tempoAccepted(state.model->tempo, state)) { return false; }
				}
				else if (reader.name() == QLatin1String("TimeSignature"))
				{
					state.model->numerator =
						intAttribute(attributes, state, QStringLiteral("numerator"), 4);
					state.model->denominator =
						intAttribute(attributes, state, QStringLiteral("denominator"), 4);
					if (!meterAccepted(state.model->numerator, state.model->denominator, state))
					{
						return false;
					}
				}
				else { skipElement(reader); }
			}
		}
		else if (element == QLatin1String("Structure"))
		{
			while (!reader.atEnd())
			{
				reader.readNext();
				if (reader.isEndElement() && reader.name() == QLatin1String("Structure")) { break; }
				if (!reader.isStartElement()) { continue; }
				if (reader.name() == QLatin1String("Track")) { parseTrack(reader, state, 0); }
				else if (reader.name() == QLatin1String("Channel"))
				{
					parseMixerChannel(reader, state);
				}
				else { skipUnrecognisedStructure(reader, state,
					QStringLiteral("the document's <Structure> element")); }
			}
		}
		else if (element == QLatin1String("Arrangement"))
		{
			while (!reader.atEnd())
			{
				reader.readNext();
				if (reader.isEndElement() && reader.name() == QLatin1String("Arrangement")) { break; }
				if (!reader.isStartElement()) { continue; }
				const auto child = reader.name();  // QStringRef on Qt 5, QStringView on Qt 6
				if (child == QLatin1String("Lanes"))
				{
					// The unit this Lanes declares holds for the timelines INSIDE it, as
					// parseNestedLanes does for a nested one: a sibling of this element - the
					// next <Lanes>, a <TempoAutomation> - is not enclosed by it and keeps the
					// document's own unit.
					const QString savedUnit = state.timeUnit;
					const QString unit = attribute(reader.attributes(), QStringLiteral("timeUnit"));
					if (!unit.isEmpty()) { state.timeUnit = unit; }
					parseLanes(reader, state);
					state.timeUnit = savedUnit;
				}
				else if (child == QLatin1String("TempoAutomation")
					|| child == QLatin1String("TimeSignatureAutomation"))
				{
					if (!parseAutomationPoints(reader, state, child == QLatin1String("TimeSignatureAutomation")))
					{
						return false;
					}
				}
				else { skipElement(reader); }
			}
		}
		else if (element == QLatin1String("Scenes") || element == QLatin1String("MetaData"))
		{
			skipElement(reader);
		}
		// An element <Project> should not carry, or carries under another name: when a <Track> or a
		// <Channel> sits inside it, that content is lost and the skip is reported (see above).
		else { skipUnrecognisedStructure(reader, state, QStringLiteral("the document's <Project> element")); }
	}
	if (!sawProject)
	{
		state.error = QStringLiteral("the project.xml entry has no <Project> root element");
		return false;
	}
	// <Application> is use="required" in Project.xsd, and this reader's own header
	// claims its absence is a refusal: a model carrying an empty application name
	// is a document the writer never produced.
	if (!sawApplication)
	{
		state.error = QStringLiteral("the document has no <Application> element, which Project.xsd "
			"makes required");
		return false;
	}
	// A refusal the nested walks recorded (a seconds <Notes> timeline, a <Clip> with no track, a
	// nesting past MaxNesting) fails the read: the walks are void and only leave state.error.
	return state.error.isEmpty();
}

} // namespace


bool dawProjectModelFromXml(const QByteArray& xml, DawProjectModel* model,
	DawProjectReadReport* report, QString* error)
{
	DawProjectModel parsed;
	DawProjectReadReport local;
	ReadState state;
	state.model = &parsed;
	state.report = &local;

	QXmlStreamReader reader(xml);
	if (!parseDocument(reader, state))
	{
		const QString refusal = !state.error.isEmpty()
			? state.error
			: QStringLiteral("the document could not be parsed: %1").arg(reader.errorString());
		fillRefusalReport(report, local, refusal);
		if (error) { *error = refusal; }
		return false;
	}
	if (reader.hasError())
	{
		const QString refusal = QStringLiteral("the document could not be parsed: %1")
			.arg(reader.errorString());
		fillRefusalReport(report, local, refusal);
		if (error) { *error = refusal; }
		return false;
	}

	local.ok = true;
	local.formatVersion = parsed.formatVersion;
	local.applicationName = parsed.applicationName;
	local.applicationVersion = parsed.applicationVersion;
	local.trackCount = parsed.trackCount();
	local.mixerChannelCount = parsed.mixerChannelCount();
	local.clipCount = parsed.clipCount();
	local.noteCount = parsed.noteCount();
	local.tempoPointCount = parsed.tempoPoints.size();
	local.meterPointCount = parsed.meterPoints.size();
	*model = parsed;
	if (report != nullptr) { *report = local; }
	return true;
}

namespace
{

//! The container-relative paths project.xml's `<File path="...">` elements name
//! (Project.xsd: `File` carries `path` and `external`; an `external="true"` path
//! points outside the container and is not this reader's to find). The attribute is an
//! xs:boolean, whose whiteSpace facet is collapse, so it is collapsed before it is compared -
//! the same rule flagAttribute applies - or `external=" true "` reads as an internal path.
QStringList internalFileReferences(const QByteArray& xml)
{
	QStringList paths;
	QXmlStreamReader reader(xml);
	while (!reader.atEnd())
	{
		reader.readNext();
		if (!reader.isStartElement() || reader.name() != QLatin1String("File")) { continue; }
		const QString external = collapseXmlWhitespace(
			readdetail::attribute(reader.attributes(), QStringLiteral("external")));
		const QString path = readdetail::attribute(reader.attributes(), QStringLiteral("path"));
		const bool isExternal = external == QLatin1String("true") || external == QLatin1String("1");
		if (!isExternal && !path.isEmpty() && !paths.contains(path)) { paths.append(path); }
	}
	return paths;
}

QString metaDataTitle(const QByteArray& metaData)
{
	QXmlStreamReader meta(metaData);
	while (!meta.atEnd())
	{
		meta.readNext();
		if (meta.isStartElement() && meta.name() == QLatin1String("Title"))
		{
			return meta.readElementText();
		}
	}
	return QString();
}

//! What the two entries the reader uses held, and what the others were.
struct ContainerContents
{
	QByteArray projectXml;
	bool hasProject = false;
	bool hasMetaData = false;
	QString title;
	QStringList unused;
};

//! Sorts the container's entries into the two this reader uses and the rest. A name seen twice is
//! reported (the last one wins, as it always has).
void classifyEntries(const std::vector<DawProjectEntry>& entries, const QStringList& names,
	ContainerContents* contents, DawProjectReadReport* report)
{
	QStringList seen;
	for (const DawProjectEntry& entry : entries)
	{
		if (seen.contains(entry.first))
		{
			report->deviations.push_back({entry.first, QString::fromLatin1(DeviationDuplicateEntry),
				QStringLiteral("entry '%1' appears more than once; the last one is used").arg(entry.first)});
		}
		seen.append(entry.first);
		if (entry.first == QLatin1String(DawProjectProjectEntry))
		{
			contents->projectXml = entry.second;
			contents->hasProject = true;
		}
		else if (entry.first == QLatin1String(DawProjectMetaDataEntry))
		{
			contents->hasMetaData = true;
			contents->title = metaDataTitle(entry.second);
		}
	}
	for (const QString& name : names)
	{
		if (name != QLatin1String(DawProjectProjectEntry) && name != QLatin1String(DawProjectMetaDataEntry))
		{
			contents->unused.append(name);
		}
	}
}

//! One deviation for every file project.xml points at that the container does not hold. An entry
//! that IS listed but could not be read already has its own deviation, so it is not also "missing".
void reportMissingReferences(const QStringList& referenced, const QStringList& names,
	DawProjectReadReport* report)
{
	report->referencedFileCount = referenced.size();
	for (const QString& path : referenced)
	{
		if (names.contains(path)) { continue; }
		report->deviations.push_back({path, QString::fromLatin1(DeviationMissingReferenced),
			QStringLiteral("project.xml references '%1', which the container does not hold; "
				"what it points to was not imported").arg(path)});
	}
}

//! The refusal for a container whose project.xml cannot be used.
QString missingProjectMessage(const QString& path, bool listed, DawProjectReadReport* report)
{
	if (listed)
	{
		return QStringLiteral("%1 holds a '%2' entry that could not be read, so there is nothing to "
			"import (see the deviations)").arg(path, QString::fromLatin1(DawProjectProjectEntry));
	}
	report->deviations.push_back({QString::fromLatin1(DawProjectProjectEntry),
		QString::fromLatin1(DeviationMissingProject),
		QStringLiteral("the container has no '%1' entry").arg(QString::fromLatin1(DawProjectProjectEntry))});
	return QStringLiteral("%1 has no '%2' entry, so it is not a DAWproject container")
		.arg(path, QString::fromLatin1(DawProjectProjectEntry));
}

void fillContainerCounts(const DawProjectZipReport& zip, DawProjectReadReport* report)
{
	report->entryCount = zip.entryNames.size();
	report->deflatedEntryCount = zip.entriesDeflated;
	report->deviations = zip.deviations;
}

} // namespace

bool readDawProject(const QString& path, DawProjectModel* model, DawProjectReadReport* report,
	QString* error)
{
	std::vector<DawProjectEntry> entries;
	DawProjectZipReport zip;
	QString zipError;
	const QStringList wanted = {QString::fromLatin1(DawProjectProjectEntry),
		QString::fromLatin1(DawProjectMetaDataEntry)};
	if (!dawProjectZipReadTolerant(path, &entries, &zip, &zipError, DawProjectZipLimits(), wanted))
	{
		// The report describes THIS attempt, so the refusal replaces whatever an earlier file
		// left in it. The zip reader records nothing when it refuses, so its own counts and
		// deviations are the empty ones - never the previous container's.
		DawProjectReadReport refused;
		fillContainerCounts(zip, &refused);
		fillRefusalReport(report, refused, zipError);
		if (error) { *error = zipError; }
		return false;
	}

	DawProjectReadReport local;
	fillContainerCounts(zip, &local);
	ContainerContents contents;
	classifyEntries(entries, zip.entryNames, &contents, &local);
	QString refusal;
	if (!contents.hasProject)
	{
		refusal = missingProjectMessage(path,
			zip.entryNames.contains(QString::fromLatin1(DawProjectProjectEntry)), &local);
	}
	else
	{
		reportMissingReferences(internalFileReferences(contents.projectXml), zip.entryNames, &local);
		DawProjectReadReport parsed;
		if (dawProjectModelFromXml(contents.projectXml, model, &parsed, &refusal))
		{
			parsed.hasMetaData = contents.hasMetaData;
			parsed.title = contents.title;
			parsed.unusedEntries = contents.unused;
			parsed.entryCount = local.entryCount;
			parsed.deflatedEntryCount = local.deflatedEntryCount;
			parsed.referencedFileCount = local.referencedFileCount;
			// The document's OWN deviations (a structure under a name this reader does not know) are the
			// reply's too: the container's list is appended to them, never substituted for them, so a
			// loss the reader reported inside project.xml still reaches `dawproject.read` and `-import`
			// and the dialog the import shows afterwards.
			parsed.deviations.insert(parsed.deviations.end(), local.deviations.begin(), local.deviations.end());
			if (report != nullptr) { *report = parsed; }
			return true;
		}
	}
	local.error = refusal;
	if (report != nullptr) { *report = local; }
	if (error) { *error = refusal; }
	return false;
}

} // namespace interchange
} // namespace lmms
