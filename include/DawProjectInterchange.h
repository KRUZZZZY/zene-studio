/*
 * DawProjectInterchange.h - the DAWproject container: the writer and the reader
 *                           behind the `dawproject.*` command group.
 *
 * The engine half of feature row 37 (docs/FEATURE-LIST-0.3.0.md section 7:
 * "DAWproject import / export"). DAWproject is a PUBLISHED format, so this
 * module implements a named version of it rather than a dialect: see the
 * VERSION section below, and docs/DAWPROJECT-INTERCHANGE.md for the quotation
 * it was read from.
 *
 * WHAT THIS FILE IS. One in-memory MODEL of a DAWproject document (the structs
 * below), plus the four conversions a round trip is made of: modelFromSong,
 * xmlFromModel, modelFromXml and applyModelToSong. Every conversion reports what
 * it could NOT carry (the LOSSY MAPPINGS below). A suite of conversions rather
 * than one save/load pair is what makes the round trip checkable the way the
 * release contract asks: the MODEL can be compared, which a file hash cannot.
 *
 * VERSION. The format is version 1.0 and is stable (the project's README.md,
 * "Status"), and Project.xsd declares version="1.0" on its own <xs:schema>.
 * This module writes version="1.0" and reads version="1.0"; a file declaring
 * another MAJOR version is refused with the version named, rather than read
 * with this module's assumptions. The two integers and the attribute value are
 * one constant each so a reader of the code can see the whole claim, and
 * `dawproject.convention` hands them to a client as data.
 *
 * THE CONTAINER is a ZIP with a `project.xml` entry and an optional
 * `metadata.xml` entry, XML, UTF-8 (README.md, "Format Specification"). This
 * module writes both entries and reads either; the ZIP is WRITTEN with the
 * STORE method (a stored entry is a valid entry in every ZIP reader, and the
 * spec constrains the entries, not the compression method) and READ in STORE or
 * raw DEFLATE (method 8, what the other DAWs write). Reading is bounded - every
 * entry's decompressed size, and the total - and TOLERANT: a corrupt, oversized
 * or unsupported entry never stops the entries around it, and every deviation
 * is listed in DawProjectReadReport::deviations.
 *
 * LOSSY MAPPINGS. Every one is recorded here, in one line each, and in full -
 * with the reasoning - in docs/DAWPROJECT-INTERCHANGE.md, which is the document
 * the release contract asks for when it asks which version was implemented and
 * what it cannot carry. `dawproject.convention` reports the same list as data.
 *
 *   1. IN THE FORMAT, NOT WRITTEN: audio clips and their media, automation,
 *      device/plugin state, sends, fades and clip gain, loop points, scenes and
 *      clip slots. A MidiClip's NOTES are carried; nothing else about it is.
 *   2. IN THIS ENGINE, NOT IN THE FORMAT: take lanes, clip link groups, slide
 *      notes, note probability and detune.
 *   3. A map event carrying BOTH halves becomes TWO points (the format has one
 *      timeline per half), so the mapping is not a bijection. Nothing is lost.
 *   4. FOLDER NESTING: LMMS' track list is flat, so a folder's children import
 *      at the container root; the folder MARKER survives.
 *   5. TRACK TYPES: nine LMMS types onto the format's six-value contentType
 *      list (the exact table is on dawProjectContentTypeForType below).
 *   6. MIXER PAN, AND TWO VOLUME SCALES: <Pan> comes from the TRACK's panning
 *      model (only InstrumentTrack exposes one), and the format's one <Volume>
 *      per Channel must carry LMMS' two - a MixerChannel fader (0..2, unity
 *      1.0) on the bare <Channel>, the track volume (0..200, unity 100) on the
 *      track's own, divided by 100.
	 *   7. MIXER ROUTING: `destination` names the strip a track feeds, and
	 *      multiple tracks may name the same strip. LMMS' wider MixerRoute graph
	 *      and its pre/post-fader flags are not carried.
 *   8. TEMPO BOUNDS: written as 10..999, and a file outside them is REFUSED.
 *   9. TIME VALUES are beats; a FOREIGN time off LMMS' 48-per-beat grid is
 *      rounded onto it and counted in `rounded_times`.
 *  10. THE TRACK TYPE'S NAME is not in the document (the format carries the
 *      contentType), so a typeName spelled another way comes back canonical.
 *  11. AN UNUSABLE OR REPEATED ID is replaced by a generated `id<n>` (xs:ID must
 *      be unique and an NCName); ids a model does carry round-trip (LOSSY #11).
 *  12. A NOTE'S MIDI CHANNEL is not applied to the session: the format carries
 *      one per note, LMMS' Note has none (a note plays on its TRACK's channel),
 *      so a note on a channel other than 0 is imported on the track's channel
 *      and counted in `note_channels_not_applied`.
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

#ifndef LMMS_DAWPROJECT_INTERCHANGE_H
#define LMMS_DAWPROJECT_INTERCHANGE_H

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <utility>
#include <vector>

#include "lmms_export.h"

namespace lmms
{

class Song;

namespace interchange
{

// ---------------------------------------------------------------------------
// The version of the published format this module implements
// ---------------------------------------------------------------------------

//! README.md, "Status": "The format is version 1.0 and is stable."
constexpr int DawProjectMajorVersion = 1;
constexpr int DawProjectMinorVersion = 0;
//! The value of the REQUIRED `version` attribute on the root <Project> element
//! (Project.xsd: project/version is `use="required"`).
constexpr const char* DawProjectVersionAttribute = "1.0";

//! The container's entries (README.md "Format Specification": "Container: ZIP",
//! "Format: XML (project.xml, metadata.xml)", "Text encoding: UTF-8").
constexpr const char* DawProjectProjectEntry = "project.xml";
constexpr const char* DawProjectMetaDataEntry = "metadata.xml";

//! The time unit every time value this module writes declares
//! (Project.xsd simpleType `timeUnit`: beats | seconds).
constexpr const char* DawProjectTimeUnit = "beats";

//! LMMS' own grid, and the one the format's beat coincides with:
//! TimePos::ticksPerQuarterNote() == 48, so one LMMS tick is 1/48 beat.
constexpr int DawProjectTicksPerQuarterNote = 48;

//! The tempo bounds this module writes into <Tempo min max> and enforces on
//! read: the engine's own (TempoMap and Song::setTempo accept 10..999).
constexpr int DawProjectMinTempo = 10;
constexpr int DawProjectMaxTempo = 999;

//! Fraction of a beat one LMMS tick is, as the writer's decimal places use it.
LMMS_EXPORT double dawProjectBeatsFromTicks(qint64 ticks);
//! The tick a beat value lands on - the reader's inverse, rounded to the grid.
//! A value that is not a beat (NaN, an infinity, or a magnitude the tick grid
//! cannot express) has no tick: the conversion refuses and returns 0 rather
//! than casting a double that does not fit qint64.
LMMS_EXPORT qint64 dawProjectTicksFromBeats(double beats);
//! True when @a beats is a beat dawProjectTicksFromBeats() can convert at all,
//! so a reader or an applier can REFUSE the point as a typed refusal instead of
//! applying a tick the conversion invented.
LMMS_EXPORT bool dawProjectBeatRepresentable(double beats);
//! True when `id` is a usable xs:ID (an NCName), so the writer may emit it.
LMMS_EXPORT bool dawProjectUsableDocumentId(const QString& id);

/*! The format's `contentType` value for a LMMS Track::Type name, and back.
 *
 * The format's enum is audio|automation|notes|video|markers|tracks (Project.xsd
 * simpleType `contentType`, a space-separated LIST) and LMMS' Track::Type has
 * nine values, so the mapping is many-to-one in one direction:
 *
 *   Instrument -> "notes"      Pattern -> "notes"     Sample -> "audio"
 *   Automation -> "automation" (and HiddenAutomation -> "automation")
 *   Video      -> "video"      Folder  -> "tracks"    Event -> "" (no counterpart)
 *
 * \\a lost is set true when no format value matches - the type is written with
 * an empty contentType and the count is reported, rather than inventing a
 * vocabulary value the schema does not declare. The reverse direction gives the
 * LMMS type a format value is read back as: "audio" -> Sample, "automation" ->
 * Automation, "video" -> Video, "tracks" -> Folder, anything with "notes" (or
 * nothing at all) -> Instrument.
 */
LMMS_EXPORT QString dawProjectContentTypeForType(const QString& typeName, bool* lost);
LMMS_EXPORT QString dawProjectTypeForContentType(const QString& contentType, bool* lost);

// ---------------------------------------------------------------------------
// The model
// ---------------------------------------------------------------------------

/*! One <Note>. time and duration are BEATS and are CLIP-RELATIVE - the format
 *  places a Note on its clip's own timeline, which is where LMMS' MidiClip
 *  keeps its notes too. */
struct DawProjectNote
{
	double time = 0.0;
	double duration = 0.25;
	int channel = 0;
	int key = 60;
	//! velocity and release velocity, both 0..1 (LMMS' note volume is 0..200).
	double vel = 0.5;
	double rel = 0.5;

	bool operator==(const DawProjectNote& other) const
	{
		return time == other.time && duration == other.duration && channel == other.channel
			&& key == other.key && vel == other.vel && rel == other.rel;
	}
	bool operator!=(const DawProjectNote& other) const { return !(*this == other); }
};

//! One <Clip> of notes. An audio clip is not in the model: see LOSSY #1.
struct DawProjectClip
{
	double time = 0.0;       //!< where the clip sits, in beats
	double duration = 0.0;   //!< its length, in beats
	double playStart = 0.0;  //!< content start offset (LMMS startTimeOffset())
	QString name;
	QString color;           //!< "#rrggbb", empty when the clip has none
	QVector<DawProjectNote> notes;

	int noteCount() const { return notes.size(); }
	bool operator==(const DawProjectClip& other) const
	{
		return time == other.time && duration == other.duration
			&& playStart == other.playStart && name == other.name
			&& color == other.color && notes == other.notes;
	}
	bool operator!=(const DawProjectClip& other) const { return !(*this == other); }
};

/*! One bare <Channel> of <Structure> - a MIXER strip in its own right.
 *
 * <Structure> is a choice of Track | Channel (Project.xsd), and LMMS'
 * MixerChannel is a SUMMING STRIP several tracks may feed, not a property of any
 * one track. `index` is the LMMS MixerChannel index it came from (-1 for a
 * file), the conversion-time key that joins a track to its strip; the file
 * itself joins them by IDREF. docs/DAWPROJECT-INTERCHANGE.md section 4. */
struct DawProjectMixerChannel
{
	QString id;              //!< the document's own id (xs:ID), the IDREF target
	QString name;
	QString role = QStringLiteral("regular");  //!< "master" for index 0, "submix" for a bus
	bool solo = false;
	bool mute = false;
	double volume = 1.0;     //!< linear, 0..2
	int audioChannels = 2;
	//! The pan the DOCUMENT declared, normalized 0..1 (0.5 = centre). A fact about
	//! the file: the session path leaves hasPan false because the writer emits no
	//! strip <Pan> (LOSSY #6). The apply path uses it to put a strip back at the
	//! centre when the document says so; an off-centre declaration is counted lost.
	double pan = 0.5;
	bool hasPan = false;
	int index = -1;          //!< the LMMS MixerChannel index this came from

	bool operator==(const DawProjectMixerChannel& other) const
	{
		return id == other.id && name == other.name && role == other.role && solo == other.solo
			&& mute == other.mute && volume == other.volume
			&& audioChannels == other.audioChannels
			&& pan == other.pan && hasPan == other.hasPan;
	}
	bool operator!=(const DawProjectMixerChannel& other) const { return !(*this == other); }
};

/*! One <Track> and the <Channel> inside it - the TRACK's own strip.
 *
 * `volume`, `mute`, `solo` and `pan` come from the TRACK's own models, NOT from
 * a mixer channel: conflating the two would write the master fader onto every
 * track, because a fresh LMMS track is assigned mixer channel 0.
 *
 * `destinationChannelId` is the `destination` IDREF - the mixer strip above that
 * this track feeds. That is the one routing fact the format CAN express. */
struct DawProjectTrack
{
	QString id;              //!< the document's own id (xs:ID), also its lane's IDREF
	QString name;
	QString color;           //!< "#rrggbb", empty when the track has none
	QString contentType;     //!< the format's space-separated contentType list
	QString typeName;        //!< the LMMS Track::Type name this was mapped from/to
	bool lostContentType = false;  //!< true when no format value matched the type

	QString channelId;
	bool solo = false;
	bool mute = false;
	double volume = 1.0;     //!< the TRACK's volume (linear 0..2), when it has one
	bool hasVolume = false;  //!< false when the track type exposes no volume model
	double pan = 0.5;        //!< normalized, 0..1
	bool hasPan = false;     //!< false when the format had no <Pan> for this channel
	//! The mixer strip this track feeds: the id of a DawProjectMixerChannel.
	QString destinationChannelId;
	//! The LMMS MixerChannel index behind destinationChannelId (-1 when none,
	//! or when the model came from a file). Session-generated ids are temporary,
	//! so this index preserves the destination when writing the model.
	int mixerChannelIndex = -1;

	QVector<DawProjectClip> clips;

	int clipCount() const { return clips.size(); }
	int noteCount() const;
	bool operator==(const DawProjectTrack& other) const;
	bool operator!=(const DawProjectTrack& other) const { return !(*this == other); }
};

//! One point of a tempo or time-signature timeline. `isMeter` picks the arm,
//! because the format has one element type per arm: <RealPoint value> and
//! <TimeSignaturePoint numerator denominator>.
struct DawProjectPoint
{
	double time = 0.0;       //!< beats
	bool isMeter = false;
	double value = 0.0;      //!< bpm, for the tempo arm
	int numerator = 0;
	int denominator = 0;

	bool operator==(const DawProjectPoint& other) const
	{
		return time == other.time && isMeter == other.isMeter && value == other.value
			&& numerator == other.numerator && denominator == other.denominator;
	}
	bool operator!=(const DawProjectPoint& other) const { return !(*this == other); }
};

//! A whole document, in the terms both conversions agree on.
struct DawProjectModel
{
	// <Project version> and <Application name version>
	QString formatVersion = QString::fromLatin1(DawProjectVersionAttribute);
	QString applicationName;
	QString applicationVersion;

	// <Transport>
	double tempo = 120.0;
	int numerator = 4;
	int denominator = 4;

	QVector<DawProjectMixerChannel> mixerChannels;  //!< bare <Channel> of <Structure>
	QVector<DawProjectTrack> tracks;         //!< <Structure>, in order
	QVector<DawProjectPoint> tempoPoints;    //!< <Arrangement>/<TempoAutomation>
	QVector<DawProjectPoint> meterPoints;    //!< <Arrangement>/<TimeSignatureAutomation>

	int trackCount() const { return tracks.size(); }
	int mixerChannelCount() const { return mixerChannels.size(); }
	int clipCount() const;
	int noteCount() const;
	//! Points at which a LMMS tempo-map event carried BOTH halves (LOSSY #2).
	int splitEvents = 0;

	bool operator==(const DawProjectModel& other) const;
	bool operator!=(const DawProjectModel& other) const { return !(*this == other); }
};

/*! A printable, line-per-entity view of the model - what a round trip compares.
 *  Deliberately NOT a hash: a failure prints the two lines that differ, so the
 *  proof says WHAT changed rather than that something did (the shape
 *  SmfInterchangeRoundTripTest uses for the tempo map, generalised to tracks,
 *  clips and notes). */
LMMS_EXPORT QString dawProjectModelDigest(const DawProjectModel& model);

//! The model as JSON, for `dawproject.read` and for a test that must not read
//! the file twice.
LMMS_EXPORT QJsonObject dawProjectModelJson(const DawProjectModel& model);

//! What a conversion could not carry. Every field is a count or a flag a test
//! can assert on, so "lossy" is a measurement rather than a claim.
struct DawProjectLossReport
{
	//! Clips whose type carries content other than notes (SampleClip, ...).
	int audioClipsSkipped = 0;
	int automationClipsSkipped = 0;
	//! Track types with no content counterpart in the format's contentType list.
	int unmappedTrackTypes = 0;
	//! Folder tracks written as a flat track: the relation is not carried.
	int folderChildrenLost = 0;
	//! A pan the conversion did not take: on export, a track whose type has no
	//! panning model, so no <Pan> was written; on import, a mixer strip's <Pan> off
	//! centre, which the strip cannot be given (a declared centre is applied).
	int panNotWritten = 0;
	//! Mixer routes other than "everything to master", not carried.
	int routingLost = 0;
	//! Not counted: a folder has no mixer channel by design, and tracks that
	//! share a strip are written as shared IDREFs. No code path increments it
	//! now; the key stays in the report so its shape does not change.
	int mixerSharingLost = 0;
	//! Notes or clips whose time was not on LMMS' grid and was rounded.
	int roundedTimes = 0;
	//! Device state (<Devices>): in the format, not written by this module.
	int devicesNotWritten = 0;
	int sendsNotWritten = 0;
	int fadesNotWritten = 0;
	//! LMMS tempo-map events that carried both halves: two points, one event.
	int splitMapEvents = 0;
	//! <Channel>s (mixer strips and tracks' own) declaring an audioChannels other
	//! than 2: LMMS' mixer strips are stereo, so the count is read but not applied.
	int audioChannelsNotApplied = 0;
	//! <Note>s whose channel is not 0: the format carries a per-note MIDI
	//! channel and LMMS' Note has none - a note plays on its track's channel
	//! (NotePlayHandle.cpp's m_midiChannel) - so the value stays in the model
	//! and is not applied to the session. Counted, not dropped in silence.
	int noteChannelsNotApplied = 0;

	//! Every count above, as JSON, for the wire.
	QJsonObject toJson() const;
	//! True when the conversion carried everything it claims to carry.
	bool clean() const;
};

//! What one successful write produced. `bytes` and `sha256` describe the FILE
//! and are for the caller's own identification; the model digest is what the
//! proof compares.
struct DawProjectWriteReport
{
	QString path;
	qint64 bytes = 0;
	QString sha256;
	int trackCount = 0;
	int mixerChannelCount = 0;
	int clipCount = 0;
	int noteCount = 0;
	int tempoPointCount = 0;
	int meterPointCount = 0;
	QString modelDigest;
	DawProjectLossReport loss;
};

// ---------------------------------------------------------------------------
// Deviations: what a container did that this reader could not take as written
// ---------------------------------------------------------------------------

//! The `kind` of a DawProjectDeviation. A fixed vocabulary, because a client
//! (and a test) switches on it.
constexpr const char* DeviationCorruptEntry = "corrupt_entry";          //!< bytes that do not decode
constexpr const char* DeviationCrcMismatch = "crc_mismatch";            //!< decoded, but not what the CRC says
constexpr const char* DeviationUnsupportedMethod = "unsupported_method"; //!< a compression method not read
constexpr const char* DeviationUnsupportedFeature = "unsupported_feature"; //!< encryption, ZIP64
constexpr const char* DeviationOversized = "oversized_entry";           //!< past the per-entry bound
constexpr const char* DeviationTotalOversized = "total_oversized";      //!< past the whole-container bound
constexpr const char* DeviationTruncatedDirectory = "truncated_directory"; //!< the central directory ends early
constexpr const char* DeviationMissingProject = "missing_project_entry"; //!< no project.xml to import
constexpr const char* DeviationMissingReferenced = "missing_referenced_file"; //!< a <File path> the container lacks
constexpr const char* DeviationDuplicateEntry = "duplicate_entry";      //!< one name twice; the last one is used
//! An element the document's structure should have carried under a name this reader knows, found
//! under a name it does not (a damaged `project.xml`), with the tracks or channels inside it
//! reported rather than dropped in silence. `entry` is `project.xml`, the entry the damage is in.
constexpr const char* DeviationDamagedStructure = "damaged_structure";

//! The most `damaged_structure` deviations one document may report: a mangled or hostile document
//! must not choose how large the reply grows, and the ones recorded already say the file is damaged.
constexpr int DawProjectMaxStructureDeviations = 16;

//! One deviation. `entry` is the ZIP entry (or the referenced path) it concerns,
//! empty when it concerns the container as a whole.
struct DawProjectDeviation
{
	QString entry;
	QString kind;
	QString detail;

	QJsonObject toJson() const;
};

//! The bounds the reader holds every entry to. The decompressed size is what is
//! bounded, not the file's: a few kilobytes of DEFLATE can claim gigabytes.
struct DawProjectZipLimits
{
	//! The most one entry may inflate to; a larger entry is skipped and reported.
	qint64 maxEntryBytes = 512LL * 1024 * 1024;
	//! The most all entries may inflate to together; the entry that would pass it
	//! is skipped and reported.
	qint64 maxTotalBytes = 1024LL * 1024 * 1024;
	//! False reads STORE only (an entry using DEFLATE is a deviation): the
	//! `.mmpz` v2 container is written STORE by this program and keeps that contract.
	bool allowDeflate = true;
};

//! What a container read saw, entry by entry.
struct DawProjectZipReport
{
	//! Every entry name the central directory lists, readable or not.
	QStringList entryNames;
	int entriesRead = 0;       //!< entries whose bytes were decoded and CRC-checked
	int entriesDeflated = 0;   //!< of those, the ones that were DEFLATE-compressed
	qint64 inflatedBytes = 0;  //!< every byte decoded, good entry or not: what the total bound counts
	std::vector<DawProjectDeviation> deviations;
};

//! \a deviations as the JSON array both `dawproject.*` replies carry.
LMMS_EXPORT QJsonArray dawProjectDeviationsJson(const std::vector<DawProjectDeviation>& deviations);
//! \a deviations as one sentence-per-deviation text, for a refusal message or a dialog.
LMMS_EXPORT QString dawProjectDeviationText(const std::vector<DawProjectDeviation>& deviations);

//! What one read produced: the document it carried, or the refusal it left.
struct DawProjectReadReport
{
	bool ok = false;
	QString error;                 //!< the refusal, verbatim, when ok is false
	QString formatVersion;
	QString applicationName;
	QString applicationVersion;
	bool hasMetaData = false;
	QString title;                 //!< <MetaData>/<Title>, when the entry is there
	int trackCount = 0;
	int mixerChannelCount = 0;
	int clipCount = 0;
	int noteCount = 0;
	int tempoPointCount = 0;
	int meterPointCount = 0;
	//! Entries the container carried that this module does not use.
	QStringList unusedEntries;
	int entryCount = 0;            //!< entries the central directory lists
	int deflatedEntryCount = 0;    //!< entries read from DEFLATE
	int referencedFileCount = 0;   //!< distinct internal <File path> references in project.xml
	//! Everything the container did that was not taken as written, in the order
	//! met. Filled on a refusal too, so a refusal can list all of it.
	std::vector<DawProjectDeviation> deviations;
	DawProjectLossReport loss;
};

// ---------------------------------------------------------------------------
// The convention, as data on the wire (`dawproject.convention`)
// ---------------------------------------------------------------------------

/*! The version, container and time conventions this module implements, and the
 *  stated losses, as data rather than as prose in a comment. */
struct DawProjectConvention
{
	QString formatName;
	QString formatVersion;
	int majorVersion = DawProjectMajorVersion;
	int minorVersion = DawProjectMinorVersion;
	QString container;
	QString projectEntry;
	QString metaDataEntry;
	QString textEncoding;
	QString timeUnit;
	int ticksPerQuarterNote = DawProjectTicksPerQuarterNote;
	QString tickRule;
	QString zipMethod;
	QString contentTypeVocabulary;
	QString statedLosses;
};

LMMS_EXPORT const DawProjectConvention& dawProjectConvention();

// ---------------------------------------------------------------------------
// The four conversions
// ---------------------------------------------------------------------------

/*! The session as a DAWproject model. \\a loss receives what could not be
 *  carried. Never fails: a session always describes a document. */
LMMS_EXPORT DawProjectModel dawProjectModelFromSong(Song* song, DawProjectLossReport* loss);

/*! The model as the bytes of the container's project.xml entry (no XML
 *  declaration prefix beyond the format's own, no namespace: Project.xsd
 *  declares no targetNamespace). False - with \\a error set - when the model
 *  holds a value the format cannot express (a tempo outside 10..999, a metre
 *  numerator outside 1..32, a denominator that is not one the engine's meter
 *  uses - a power of two up to 32, a negative time). */
LMMS_EXPORT bool dawProjectXmlFromModel(const DawProjectModel& model, QByteArray* xml,
	QString* error);

/*! The model the container's project.xml bytes describe. False - with \\a error
 *  set and \\a model untouched - when the document is not a DAWproject
 *  document, declares another MAJOR version, or holds a value the engine will
 *  not accept; \\a report then describes THAT refusal (`ok` false, `error` set,
 *  the deviations collected so far), never a read before it. */
LMMS_EXPORT bool dawProjectModelFromXml(const QByteArray& xml, DawProjectModel* model,
	DawProjectReadReport* report, QString* error);

/*! Write \\a model at \\a path as a .dawproject container (ZIP: project.xml and
 *  metadata.xml, UTF-8). False - with \\a error set - when the path is unusable
 *  or the model cannot be expressed (no file left behind), or when a requested
 *  \\a report cannot describe the written file because that file cannot be read
 *  back whole (the file written is left in place). */
LMMS_EXPORT bool writeDawProject(const QString& path, const DawProjectModel& model,
	DawProjectWriteReport* report, QString* error);

/*! Read the container at \\a path. False - with \\a error set - when the file
 *  is not a ZIP, has no project.xml entry, or holds a document this module
 *  refuses; \\a report then describes THAT refusal (`ok` false, `error` set,
 *  the deviations collected so far), never a read before it. */
LMMS_EXPORT bool readDawProject(const QString& path, DawProjectModel* model,
	DawProjectReadReport* report, QString* error);

/*! Apply \\a model to \\a song: replace its tracks, its tempo map, its global
 *  tempo and metre and each track's mixer channel. Discards the tracks that
 *  were there - the caller's inverse is responsible for them. False - with
 *  \\a error set - when a track type cannot be created, or when the file gives
 *  a clip to a track that holds none (a folder or a neutral row): both are
 *  refused before the session is touched, so a refusal writes nothing. */
LMMS_EXPORT bool applyDawProjectModel(Song* song, const DawProjectModel& model, QString* error);

// ---------------------------------------------------------------------------
// The container (a ZIP with STORE entries, and the two functions that make one)
// ---------------------------------------------------------------------------

//! One entry of a container: its name and its bytes, in the order written.
using DawProjectEntry = std::pair<QString, QByteArray>;

/*! Write \\a entries as a ZIP container. STORE only (no compression): the
 *  format constrains the entries, not the method, and a stored entry needs no
 *  compression dependency to be a valid entry. False - with \\a error set, no
 *  new file left behind and a file already at \\a path untouched - when the
 *  path is unusable, an entry name is empty or the write fails.
 */
LMMS_EXPORT bool dawProjectZipWrite(const QString& path,
	const std::vector<DawProjectEntry>& entries, QString* error);

/*! Read every entry of the ZIP at \\a path, in central-directory order, STRICTLY:
 *  STORE entries only, and the first deviation of any kind refuses the whole
 *  container with \\a error. Bounds-checked against the file's own sizes: a
 *  truncated or hostile container is refused rather than read past its end.
 *  This is the `.mmpz` v2 container's reader. */
LMMS_EXPORT bool dawProjectZipRead(const QString& path,
	std::vector<DawProjectEntry>* entries, QString* error, bool* unreadable = nullptr);

/*! Read the ZIP at \\a path TOLERANTLY: STORE and raw DEFLATE entries, each held
 *  to \\a limits, and an entry that is corrupt, fails its CRC, uses an unsupported
 *  method or is oversized is skipped and LISTED in \\a report rather than ending
 *  the read - the entries around it are still returned. \\a entries receives the
 *  entries that decoded cleanly, in central-directory order; when \\a retain is
 *  non-empty only those names are kept (the others are still decoded and
 *  CRC-checked, so a damaged one is still reported, but their bytes are dropped).
 *  False - with \\a error set - only when there is no usable directory at all:
 *  the file is unreadable, is not a ZIP, is spanned, or declares a directory
 *  past its own end. */
LMMS_EXPORT bool dawProjectZipReadTolerant(const QString& path,
	std::vector<DawProjectEntry>* entries, DawProjectZipReport* report, QString* error,
	const DawProjectZipLimits& limits = DawProjectZipLimits(),
	const QStringList& retain = QStringList(), bool* unreadable = nullptr);

//! The SHA-256 of \\a bytes, lowercase hex - the writer's own file identity.
LMMS_EXPORT QString dawProjectSha256(const QByteArray& bytes);

} // namespace interchange
} // namespace lmms

#endif // LMMS_DAWPROJECT_INTERCHANGE_H
