/*
 * Track.cpp - implementation of Track class
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

/** \file Track.cpp
 *  \brief Implementation of Track class
 */


#include "Track.h"

#include <QDomElement>
#include <QFileInfo>
#include <QThread>
#include <QVariant>

#include <limits>

#include "AutomationClip.h"
#include "AutomationTrack.h"
#include "AudioEngine.h"
#include "Clip.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "NeutralTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "ProjectIds.h"
#include "ProjectJournal.h"
#include "Sample.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SamplePlayHandle.h"
#include "SampleTrack.h"
#include "Song.h"
#include "BounceInPlace.h"
#include "TempoMap.h"
#include "TrackContainer.h"
#include "TrackFolder.h"
#include "UnclaimedElements.h"


namespace lmms
{

namespace
{

/*! SPEC-ARCH-4 1.7 Requirement 6 (slice S4): the <track> element's
 *  checkpoint-restore SCHEMA, stated once.
 *
 *  Reset-on-absence is derived from this table - absent => the default the
 *  entry names - instead of from a comment per field: a journal checkpoint
 *  restores by RE-LOADING the element, so state that survived its own absence
 *  could never be taken back off. The element-valued rules of the same kind
 *  (the frozen take, carried as `frozenAudio` attributes, and the take lanes,
 *  carried as a <takelanes> child) have no string default to table - their
 *  default is "cleared", and their load sites apply exactly that before the
 *  read. An attribute the table does not name is a schema change nobody
 *  declared: trackRestoreDefault() fails loudly rather than inventing a
 *  default at the call site.
 *
 *  docs/TRACK-FOLDER-DESIGN.md 4.3/4.4 carry the folder pair's own history.
 */
struct TrackRestoreRule
{
	const char* attribute; // the attribute read on <track>
	const char* fallback;  // absent => this value
};

constexpr TrackRestoreRule TRACK_RESTORE_SCHEMA[] = {
	{ "folder", "-1" }, // absent => the track is in no folder (-1 = no id)
	{ "visible", "1" },  // absent => visible
	{ "autolanes", "0" }, // absent => this track's automation lanes are shown
	{ "mixlink", "-1" }, // absent => no mixer channel was made for this track (Q050-212)
	// Cluster new-p9-488: the two LOOKS. An empty fallback is a value the field
	// does not have at all (no colour), never an empty string written to it.
	{ "trackheight", "-1" }, // absent => never resized: the constructor's own value, which getHeight() reports as DEFAULT_TRACK_HEIGHT
	{ "color", "" }, // absent => no colour of its own
};

//! Test seam for FrozenTakeHandoffTest; null in product use.
#ifdef LMMS_TESTING
void (*s_frozenTakeLockProbeForTest)() = nullptr;
//! Test seam for Track::create: called once the new track exists, before it is finished; null in product use.
void (*s_createFaultProbeForTest)() = nullptr;
//! Test seam for FrozenTakeWindowBoundsTest: may rewrite a pass's source window before it is narrowed; null in product use.
void (*s_frozenTakeWindowProbeForTest)(qint64&, qint64&) = nullptr;
#endif

//! The schema's default for \a attribute (SPEC-ARCH-4 1.7 R6).
const char* trackRestoreDefault(const char* attribute)
{
	for (const TrackRestoreRule& rule : TRACK_RESTORE_SCHEMA)
	{
		if (qstrcmp(rule.attribute, attribute) == 0)
		{
			return rule.fallback;
		}
	}
	Q_ASSERT_X(false, "trackRestoreDefault", "attribute missing from TRACK_RESTORE_SCHEMA");
	return "";
}

/*! The integer the schema's \a attribute carries on \a element (SPEC-ARCH-4 1.7
 *  R6): the text the file holds, or the default the table declares when the
 *  attribute is ABSENT - and the same default when its text is not a number.
 *
 *  The check is not academic: a silent toInt() answers 0 for text it could not
 *  parse, and 0 is a value this vocabulary already MEANS - `visible="0"` is a
 *  track the file HID, `mixlink="0"` names the master channel, `folder="0"` a
 *  real folder id - so a corrupted or hand-edited value asserted a state the
 *  file never stated: a track hidden that nobody hid (cluster new-p14-347). It
 *  is the rule the visibility-set loader already applies to an unparseable track
 *  id (TrackContainerFolders.cpp, loadVisibilitySetState).
 */
int trackRestoreInt(const QDomElement& element, const char* attribute)
{
	const QString fallback = QString::fromLatin1(trackRestoreDefault(attribute));
	bool parsed = false;
	const int stored = element.attribute(QString::fromLatin1(attribute), fallback).toInt(&parsed);
	return parsed ? stored : fallback.toInt();
}

/*! The clip of a track whose position and length are exactly these ticks, or
 *  nullptr.
 *
 *  A freeze never records a clip it muted by index or pointer: the record is
 *  serialised with the track and replayed on load. It names the clip's STABLE
 *  id instead (clipForMuted); this window match is only what a record written
 *  before that id was stored carries, and the first clip of the window wins -
 *  which is why a record of the window alone could not tell two clips at the
 *  same position apart (cluster new-p10-33).
 */
Clip* clipAt(Track::clipVector& clips, tick_t startTicks, tick_t lengthTicks)
{
	for (Clip* clip : clips)
	{
		if (clip != nullptr && clip->startPosition().getTicks() == startTicks
			&& clip->length().getTicks() == lengthTicks)
		{
			return clip;
		}
	}
	return nullptr;
}

/*! The clip a muted-clip record names, or nullptr when it is gone.
 *
 *  The clip's STABLE id (Clip::id()) is the identity: it is written to the
 *  project file on the clip's own element and taken back by the load, so it
 *  still names this clip after the freeze, a save, a reopen and an undo
 *  checkpoint. A record an older build wrote carries no id (-1), and is
 *  matched by its window, exactly as that build matched it.
 */
Clip* clipForMuted(Track::clipVector& clips, const Track::FrozenTake::MutedClip& muted)
{
	if (muted.clipId >= 0)
	{
		for (Clip* clip : clips)
		{
			if (clip != nullptr && clip->id() == muted.clipId) { return clip; }
		}
		return nullptr;
	}
	return clipAt(clips, muted.startTicks, muted.lengthTicks);
}

//! The clip at @a index of @a clips, or nullptr. A COPY PAYLOAD names a clip it muted by this position, because
//! its own clips are loaded with fresh ids (see resolveCopiedMutedClips).
Clip* clipAtPosition(Track::clipVector& clips, int index)
{
	if (index < 0 || index >= static_cast<int>(clips.size())) { return nullptr; }
	return clips[static_cast<std::size_t>(index)];
}

//! Where @a clip sits in @a clips, or -1.
int positionOfClip(const Track::clipVector& clips, const Clip* clip)
{
	if (clip == nullptr) { return -1; }
	for (std::size_t i = 0; i < clips.size(); ++i)
	{
		if (clips[i] == clip) { return static_cast<int>(i); }
	}
	return -1;
}

/*! The child of a <track> element that loadTrack's walk recognised as nothing
 *  else: a CLIP element is loaded into a real clip, exactly as that branch has
 *  always done, and anything else is kept verbatim as an unclaimed child so
 *  saveTrack() re-emits it (SPEC-ARCH-4 1.6.1/1.6.3).
 *
 *  The name test is what keeps 1.6.3's rule true. That branch used to make a
 *  real Clip out of EVERY child it saw, and that is how every clip in a project
 *  was loaded: a clip element is named for its class and reached that branch
 *  only because no earlier branch matched it. Replacing the coercion with a
 *  capture therefore removed the clip loader with it - no clip element matched
 *  anything, nothing was added to m_clips, TrackContainer::isEmpty() answered
 *  true, and every project loaded empty.
 *
 *  So the accepted names are exactly the ones a clip element can carry, and
 *  nothing else is coerced:
 *
 *   - The four clip classes this build writes. Their names are asked for, not
 *     repeated: Track::createClip() returns one of the four, Clip::saveState()
 *     writes that class's nodeName(), and the class publishes that literal, so
 *     the loader and the writer cannot drift apart. (The four are the complete
 *     set of Clip subclasses, so no clip element this build writes can miss
 *     this test.)
 *   - The four spellings DataFile::upgrade_bbTcoRename renames those elements
 *     FROM. A document that reaches this walk without having been upgraded - a
 *     current `version` attribute carrying a pre-rename tag, which is what the
 *     tree's own legacy-shaped fixtures are - was loaded as a clip before this
 *     change and still is, so nothing that loads today can stop loading.
 *
 *  A clip element of a class that is not this track's own (a <sampleclip> under
 *  an <instrumenttrack>) is loaded into this track's own clip class, exactly as
 *  the name-agnostic branch always did. That is unchanged here, and 1.6.3 does
 *  not ask for it: what it forbids is a child the FORMAT has never heard of
 *  coming back as a phantom clip, and such a child is preserved now. */
void claimClipOrPreserveChild(Track& track, const QDomElement& element,
	QVector<UnclaimedElement>& unclaimed)
{
	const QString name = element.nodeName();
	if (name == MidiClip::classNodeName()
		|| name == SampleClip::classNodeName()
		|| name == PatternClip::classNodeName()
		|| name == AutomationClip::classNodeName()
		|| name == QLatin1String( "pattern" )
		|| name == QLatin1String( "sampletco" )
		|| name == QLatin1String( "bbtco" )
		|| name == QLatin1String( "automationpattern" ))
	{
		Clip* clip = track.createClip(TimePos(0));
		// A track class that owns no clips - TrackFolder::createClip() returns
		// null - cannot claim the element, so it is preserved verbatim like any
		// other unclaimed child: the next save re-emits it and the load report
		// names it. Dereferencing the null here crashed loading a malformed
		// project (cluster 5426).
		if (clip == nullptr)
		{
			captureUnclaimed(element, name, unclaimed);
			return;
		}
		clip->restoreState(element);
		return;
	}

	captureUnclaimed(element, name, unclaimed);
}

/*! The clips a region freeze muted, as one attribute:
 *  "start:length:clipId" entries, comma-separated (ticks). A grammar rather than
 *  a child element, because the take has to live in attributes - see
 *  Track::saveTrack's comment. The third field is the clip's stable id, without
 *  which two clips at the same window were indistinguishable (cluster
 *  new-p10-33); a record with no id (one an older build wrote, or one whose
 *  clip id is unknown) keeps the two-field form this attribute always had. */
QString mutedClipsAttribute(const std::vector<Track::FrozenTake::MutedClip>& muted)
{
	QStringList parts;
	parts.reserve(static_cast<int>(muted.size()));
	for (const Track::FrozenTake::MutedClip& clip : muted)
	{
		QString part = QStringLiteral("%1:%2")
			.arg(static_cast<qint64>(clip.startTicks))
			.arg(static_cast<qint64>(clip.lengthTicks));
		if (clip.clipId >= 0) { part += QLatin1Char(':') + QString::number(clip.clipId); }
		parts.append(part);
	}
	return parts.join(QLatin1Char(','));
}

/*! Where the muted clips sit in @a clips, one position per record entry ("-1" for one the track no longer
 *  holds): what a COPY PAYLOAD carries beside `frozenMuted`, because the clips such a payload carries are
 *  loaded with FRESH ids (a copy is a new object, rule R4) and cannot be named by the source's ids
 *  (cluster new-p10-33). */
QString mutedClipPositionsAttribute(const std::vector<Track::FrozenTake::MutedClip>& muted,
		Track::clipVector& clips)
{
	QStringList parts;
	parts.reserve(static_cast<int>(muted.size()));
	for (const Track::FrozenTake::MutedClip& entry : muted)
	{
		parts.append(QString::number(positionOfClip(clips, clipForMuted(clips, entry))));
	}
	return parts.join(QLatin1Char(','));
}

bool parseTick(const QString& text, tick_t& ticks)
{
	bool ok = false;
	const qint64 value = text.toLongLong(&ok);
	if (!ok || value < std::numeric_limits<tick_t>::min()
		|| value > std::numeric_limits<tick_t>::max())
	{
		return false;
	}
	ticks = static_cast<tick_t>(value);
	return true;
}

/*! The muted-clip records an attribute holds. An entry is "start:length", the
 *  form every file written before the clip identity existed carries, or
 *  "start:length:clipId" - the id is optional so those older files keep loading
 *  and unfreezing exactly as they did (clipForMuted falls back to the window). */
std::vector<Track::FrozenTake::MutedClip> parseMutedClipsAttribute(const QString& text)
{
	std::vector<Track::FrozenTake::MutedClip> muted;
	for (const QString& part : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
	{
		const QStringList fields = part.split(QLatin1Char(':'));
		if (fields.size() != 2 && fields.size() != 3) { continue; }
		Track::FrozenTake::MutedClip clip;
		if (!parseTick(fields.at(0), clip.startTicks) || !parseTick(fields.at(1), clip.lengthTicks)) { continue; }
		if (fields.size() == 3)
		{
			bool known = false;
			const int clipId = fields.at(2).toInt(&known);
			if (known && clipId >= 0) { clip.clipId = clipId; }
		}
		muted.push_back(clip);
	}
	return muted;
}

/*! The record a COPY PAYLOAD names, resolved against the clips THIS load created.
 *
 *  A copy payload (Track::clone's <clonedtrack>, the Ctrl-drag <dnddata> TrackGrip writes) carries its clips
 *  WITHOUT ids - a copy is a new object and takes a fresh id (rule R4, Clip::saveState) - so the ids in
 *  `frozenMuted` name the SOURCE track's clips and cannot be found here at all. The payload carries each muted
 *  clip's POSITION beside the record (`frozenMutedPos`, written by saveTrack), and this resolves it against the
 *  clips the load made, which are in payload order. Position, not window: two clips can share a window exactly
 *  and the copy must keep telling them apart (cluster new-p10-33).
 *
 *  @a record comes back unchanged when the element carries no positions (a project file, a journal checkpoint,
 *  a preset - their clips carry their ids) and when the list does not line up with the record, so a malformed
 *  or hand-edited payload can never be read as a DIFFERENT clip.
 */
std::vector<Track::FrozenTake::MutedClip> resolveCopiedMutedClips(const QDomElement& element,
		Track::clipVector& clips, const std::vector<Track::FrozenTake::MutedClip>& record)
{
	const QString positions = element.attribute(QStringLiteral("frozenMutedPos"));
	if (positions.isEmpty()) { return record; }
	const QStringList fields = positions.split(QLatin1Char(','), Qt::SkipEmptyParts);
	if (fields.size() != static_cast<int>(record.size())) { return record; }
	std::vector<Track::FrozenTake::MutedClip> resolved;
	resolved.reserve(record.size());
	for (const QString& field : fields)
	{
		bool ok = false;
		const Clip* clip = clipAtPosition(clips, field.toInt(&ok));
		if (!ok || clip == nullptr) { continue; }
		resolved.push_back(Track::FrozenTake::MutedClip{clip->startPosition().getTicks(),
			clip->length().getTicks(), clip->id()});
	}
	return resolved;
}

/*! Releases the mute a frozen take put on each clip it names. A clip the take
 *  no longer finds (deleted since the freeze) is skipped; one that moved is
 *  still released, because the record names the clip and not its window. */
void unmuteFrozenClips(const std::vector<Track::FrozenTake::MutedClip>& muted, Track::clipVector& clips)
{
	for (const Track::FrozenTake::MutedClip& clip : muted)
	{
		if (Clip* found = clipForMuted(clips, clip)) { found->setMuted(false); }
	}
}

} // namespace

#ifdef LMMS_TESTING
void Track::setCreateFaultProbeForTest(void (*probe)())
{
	s_createFaultProbeForTest = probe;
}

void Track::setFrozenTakeLockProbeForTest(void (*probe)())
{
	s_frozenTakeLockProbeForTest = probe;
}

//! Free function so the seam needs no Track.h change; FrozenTakeWindowBoundsTest declares the same prototype.
void setFrozenTakeWindowProbeForTest(void (*probe)(qint64&, qint64&))
{
	s_frozenTakeWindowProbeForTest = probe;
}
#endif

/*! \brief Create a new (empty) track object
 *
 *  The track object is the whole track, linking its contents, its
 *  automation, name, type, and so forth.
 *
 * \param type The type of track (Song Editor or Pattern Editor)
 * \param tc The track Container object to encapsulate in this track.
 *
 * \todo check the definitions of all the properties - are they OK?
 */
Track::Track( Type type, TrackContainer * tc ) :
	Model( tc ),                   /*!< The track Model */
	m_trackContainer( tc ),        /*!< The track container object */
	m_type( type ),                /*!< The track type */
	// The stable id, handed out once, here, at creation (SPEC-stable-ids.md
	// 2.1). It is the number in trk-<n> and it never changes while the track
	// lives, so a client that was told trk-7 keeps trk-7 when a sibling is
	// added or removed. loadTrack() overrides it with the file's value on a
	// project load, and a file element with no id keeps this one - which is
	// what makes legacy assignment deterministic, because the load walks the
	// containers in document order.
	m_id( ProjectIds::allocate() ),
	m_name(),                       /*!< The track's name */
	m_mutedModel( false, this, tr( "Mute" ) ), /*!< For controlling track muting */
	m_soloModel( false, this, tr( "Solo" ) ), /*!< For controlling track soloing */
	m_mutedBeforeSolo( false ),     /*!< Transient pre-solo mute state; written to
	                                 * the file by saveTrack as an int, so an
	                                 * uninitialised value made every save
	                                 * nondeterministic (measured: the same fresh
	                                 * track saved as mutedBeforeSolo=1 in one run
	                                 * and 48 in the next, which StableTrackIdsTest
	                                 * compares). This entry sits AFTER
	                                 * m_soloModel because include/Track.h declares
	                                 * m_mutedBeforeSolo after it (merge train 3F:
	                                 * the incoming unit listed it before, which the
	                                 * release configuration's -Werror=reorder
	                                 * rejects; C++ initialises in declaration order
	                                 * either way, so the order here is a no-op). */
	m_clips()        /*!< The clips (segments) */
{
	try
	{
		m_trackContainer->addTrack( this );
#ifdef LMMS_TESTING
		if (s_createFaultProbeForTest != nullptr) { s_createFaultProbeForTest(); }
#endif
		m_height = -1;
		// R2.1: the behaviour this track type had before monitoring existed (Track.h).
		m_monitorMode.store( static_cast<int>( defaultMonitorMode() ), std::memory_order_relaxed );
		// Q050-212: through the signal, not a call in setName: InstrumentLoaderThread names a track off the UI thread, and
		// this connection brings that rename back to the thread the channel's name lives on.
		connect( this, &Track::nameChanged, this, [this] { syncLinkedChannelName(); } );
	}
	catch (...)
	{
		// Track's destructor does not run if its constructor throws. Undo the raw-pointer registration here so an
		// allocation failure in connect() cannot leave a dangling entry in the container.
		m_trackContainer->removeTrack( this );
		throw;
}
}


void Track::setMonitorMode( MonitorMode mode )
{
	if( monitorMode() == mode ) { return; }
	m_monitorMode.store( static_cast<int>( mode ), std::memory_order_relaxed );
	monitorModeChanged();
}

/*! Subscribe to the signals that END a pass through a frozen take (freeze /
 *  bounce-in-place): a stop, a seek or loop, and a mute change.
 *
 *  Without these, the "one handle per pass" flag would still be set after a stop
 *  inside the take and the next play would return early, leaving the track
 *  silent until a seek past the take - which is exactly why the engine's own
 *  clip state is reset on these same signals (SampleClip.cpp's constructor,
 *  "playbutton clicked or space key / on Export Song set isPlaying to false").
 *
 *  Connected lazily, when a take is installed: the tracks a Song creates in its
 *  own constructor are built before Engine::s_song is assigned, so connecting in
 *  the Track constructor would connect to nothing for exactly the tracks a
 *  default project has.
 */
void Track::subscribeFrozenTakeSignals()
{
	if (m_frozenSignalsConnected) { return; }
	m_frozenSignalsConnected = true;
	auto endPass = [this] { m_frozenTakePlaying.store(false, std::memory_order_relaxed); };
	connect(Engine::getSong(), &Song::playbackStateChanged, this, endPass, Qt::DirectConnection);
	connect(Engine::getSong(), &Song::playbackPositionJumped, this, endPass, Qt::DirectConnection);
	connect(getMutedModel(), &BoolModel::dataChanged, this, endPass, Qt::DirectConnection);
}



void Track::frozenVoiceFinished() noexcept
{
	std::uint16_t active = m_frozenActiveVoiceCount.load(std::memory_order_relaxed);
	while (active > 0 && !m_frozenActiveVoiceCount.compare_exchange_weak(
		active, static_cast<std::uint16_t>(active - 1), std::memory_order_relaxed))
	{
	}
}



void Track::updateFrozenVoiceCapacity(bool loopEnabled, tick_t loopBegin, tick_t loopEnd) noexcept
{
	// Preserve the former eight-pass allowance for seeks and re-entries when
	// looping is disabled; short loops can require a larger derived allowance.
	std::uint16_t capacity = 8;
	if (m_frozen.isFrozen() && m_frozen.endTicks > m_frozen.startTicks && loopEnabled && loopEnd > loopBegin
		&& loopEnd > m_frozen.startTicks && loopBegin < m_frozen.endTicks)
	{
		// A pass may start at take start before the loop is first reached, then
		// one starts on every loop. Use the full take duration for the bound so
		// the first pass is included even when the loop starts near take end.
		// Both spans are taken wide: two valid tick_t endpoints (INT32_MIN..INT32_MAX) are 2^32 - 1 ticks
		// apart, which a tick_t subtraction overflows. The guards above make each difference positive.
		const auto takeTicks = static_cast<std::uint64_t>(
			static_cast<std::int64_t>(m_frozen.endTicks) - static_cast<std::int64_t>(m_frozen.startTicks));
		const auto loopTicks = static_cast<std::uint64_t>(
			static_cast<std::int64_t>(loopEnd) - static_cast<std::int64_t>(loopBegin));
		const auto required = std::max<std::uint64_t>(8, (takeTicks - 1) / loopTicks + 1);
		capacity = static_cast<std::uint16_t>(std::min<std::uint64_t>(required,
			AudioEngine::FrozenSampleVoicePoolCapacity));
	}
	m_frozenVoiceCapacity.store(capacity, std::memory_order_relaxed);
}

void Track::setId(int id)
{
	m_id = id;
	// Never let the counter hand this number to anything else, even if the file
	// that carried it had no (or a stale) next-id.
	ProjectIds::observe(id);
}




/*! \brief Destroy this track
 *
 *  Delete the clips and remove this track from the track container.
 */
Track::~Track()
{
	// Frozen sample voices retain this Track only for cancellation/accounting.
	// Remove them under the engine change lock before the base Track state dies;
	// the main-thread recycler clears the association before returning each slot.
	if (AudioEngine* const audio = Engine::audioEngine())
	{
		audio->removePlayHandlesOfTypes(this, PlayHandle::Type::SamplePlayHandle);
	}
	lock();
	// Unlink from the folder FIRST, before the signal: TrackView closes itself
	// from destroyedTrack(), so a slot that runs there must not be able to reach
	// a half-destroyed track through its folder's child list - the same
	// ordering rule the 0.2.0 line's use-after-free fix established for the
	// destroyedTrack() signal itself (docs/CONTROL-UNDO-CONNECTION-DROP.md).
	if (m_parentFolder != nullptr)
	{
		m_parentFolder->childUnlinked(this);
		m_parentFolder = nullptr;
	}
	emit destroyedTrack();

	while (!m_clips.empty())
	{
		delete m_clips.back();
	}

	m_trackContainer->removeTrack( this );
	unlock();
}

/*! \brief Put this track into \a folder (nullptr = the container root).
 *
 *  Reference-only in both directions: the container stays the single owner, so
 *  this never deletes anything. The folder is told, because routing mode's
 *  invariant is that every child of a routing folder points at the folder's own
 *  mixer channel - a child that joins later must be routed too.
 */
void Track::setParentFolder( TrackFolder* folder )
{
	if (m_parentFolder == folder) { return; }
	TrackFolder* previous = m_parentFolder;
	m_parentFolder = nullptr;
	if (previous != nullptr) { previous->childUnlinked(this); }
	m_parentFolder = folder;
	if (folder != nullptr) { folder->childLinked(this); }
}




/*! The automation lanes that FOLLOW this track: every AutomationTrack of this
 *  track's container whose followsTrack() is this track's stable id, in
 *  container (document) order. The relation is DERIVED from that one field,
 *  never stored twice - the same shape a folder's child list has (and indeed a
 *  lane is often a member of the same flat track list as everything else).
 *
 *  The walk takes the container's read lock. That excludes the writers that also
 *  take the lock - TrackContainer::addTrack and ::removeTrack - but NOT every
 *  writer of the list: TrackContainer::moveTrack and ::clearAllTracks mutate
 *  m_tracks without it. So the lock is not a complete barrier against a
 *  concurrent reorder; what actually serializes this walk against a move is that
 *  every caller and every mutator runs on the GUI/control thread (control
 *  commands are marshalled to the UI thread by ControlRegistry::runOnUiThread),
 *  and nothing on the audio thread calls this - by the realtime rule nothing may,
 *  since the lock can wait.
 */
std::vector<Track*> Track::automationLaneChildren() const
{
	std::vector<Track*> lanes;
	if (m_trackContainer == nullptr) { return lanes; }
	m_trackContainer->m_tracksMutex.lockForRead();
	for (Track* each : m_trackContainer->m_tracks)
	{
		auto* lane = dynamic_cast<AutomationTrack*>(each);
		if (lane != nullptr && lane != this && lane->followsTrack() == m_id) { lanes.push_back(each); }
	}
	m_trackContainer->m_tracksMutex.unlock();
	return lanes;
}

bool Track::hasAutomationLaneChildren() const
{
	return !automationLaneChildren().empty();
}




namespace
{

//! The steps after a new track exists: its clips for the existing patterns, and the container's own follow-up (the
//! Pattern Editor's first pattern track).
void finishCreatedTrack(Track* t, TrackContainer* tc)
{
#ifdef LMMS_TESTING
	if (s_createFaultProbeForTest != nullptr) { s_createFaultProbeForTest(); }
#endif
	if (tc == Engine::patternStore() && t)
	{
		t->createClipsForPattern(Engine::patternStore()->numOfPatterns() - 1);
	}

	tc->updateAfterTrackAdd();
}

} // namespace

/*! \brief Create a track based on the given track type and container.
 *
 *  \param tt The type of track to create
 *  \param tc The track container to attach to
 */
Track * Track::create( Type tt, TrackContainer * tc )
{
	// cluster gui-1105: the change lock is held by a guard, so an exception out of the construction below (a
	// std::bad_alloc) releases it on the way out instead of leaving the audio engine's model lock taken for good.
	const auto changeGuard = Engine::audioEngine()->requestChangesGuard();

	Track * t = nullptr;

	switch( tt )
	{
		case Type::Instrument: t = new class InstrumentTrack( tc ); break;
		case Type::Pattern: t = new class PatternTrack( tc ); break;
		case Type::Sample: t = new class SampleTrack( tc ); break;
//		case Type::Event:
//		case Type::Video:
		case Type::Automation: t = new class AutomationTrack( tc ); break;
		case Type::HiddenAutomation:
							t = new class AutomationTrack( tc, true ); break;
		// A folder track (docs/TRACK-FOLDER-DESIGN.md): one more row of the
		// SAME flat track list. An older build reading type=7 hits
		// `default: break` below and drops the row - the forward-compatibility
		// cost TRACK-FOLDER-DESIGN.md section 4.4 states rather than hides.
		case Type::Folder: t = new class TrackFolder( tc ); break;
		// A neutral row (Q050-283.1): type=8, one more row of the same flat list.
		case Type::Neutral: t = new class NeutralTrack( tc ); break;
		default: break;
	}

	// The track is already in the container's list here. A failure while it is being finished takes it back out
	// (its destructor unlinks it) so no half-made row is left behind, then reaches the caller.
	try
	{
		finishCreatedTrack(t, tc);
	}
	catch (...)
	{
		delete t;
		throw;
	}

	return t;
}




/*! \brief Create a track inside TrackContainer from track type in a QDomElement and restore state from XML
 *
 *  \param element The QDomElement containing the type of track to create
 *  \param tc The track container to attach to
 *
 *  TWO rules are checked here, at the ONE place an element is turned into a
 *  track, so that EVERY caller of this factory gets the same answer:
 *
 *   - The element must BE a track element. The name is the tag
 *     `Track::saveTrack` sets on every track's own element (it renames the
 *     element it is given to "track"), and it is the same literal
 *     Song::loadProject's pre-count walk compares against. The LOADER carried
 *     that test in its own claim helper (src/core/TrackContainer.cpp); every
 *     OTHER caller - the capture/restore path (control::restoreTrackFromXml),
 *     the clone path, the drag-and-drop path, the track transplant - hands
 *     this factory whatever element it has, and an element that is NOT a
 *     <track> was fabricated into an Instrument track: 0 is Type::Instrument,
 *     so an element with a `type` of its own became a track nobody wrote.
 *     `control::restoreTrackFromXml` PROMISES nullptr "when the XML ... names
 *     no track element" (include/ControlEdit.h) - this is where that promise
 *     is kept.
 *   - The `type` must be one this build can name. It is read with a CHECKED
 *     QVariant::toInt(): a missing attribute and a value that does not convert
 *     both read as 0 WITHOUT the check, and 0 IS Type::Instrument - so a
 *     <track> with no `type` (or with `type="bad"`) used to be fabricated into
 *     an INSTRUMENT track, with its own children read as clips (cluster
 *     new-p12-287). A type outside the recognised range is refused for the
 *     same reason.
 *
 *  A refusal answers nullptr - the same answer a type this build has no class
 *  for gives - so the caller keeps the element verbatim instead of modelling a
 *  track nobody wrote (SPEC-ARCH-4 1.6.2).
 */
Track * Track::create( const QDomElement & element, TrackContainer * tc )
{
	if( element.nodeName() != QStringLiteral( "track" ) )
	{
		return nullptr;
	}

	bool typeOk = false;
	const int typeValue = element.attribute( "type" ).toInt( &typeOk );
	if( !typeOk || typeValue < 0 || typeValue >= static_cast<int>( Type::Count ) )
	{
		return nullptr;
	}

	// Held by a guard, like Track::create(Type, ...): a throw out of create() or restoreState() releases the lock.
	const auto changeGuard = Engine::audioEngine()->requestChangesGuard();

	Track* t = create( static_cast<Type>( typeValue ), tc );
	if( t != nullptr )
	{
		t->restoreState( element );
	}

	return t;
}




/*! \brief Clone a track from this track
 *
 */
Track* Track::clone()
{
	// Save track to temporary XML and load it to create a new identical track
	QDomDocument doc;
	QDomElement parent = doc.createElement("clonedtrack");
	saveState(doc, parent);
	Track* t = create(parent.firstChild().toElement(), m_trackContainer);

	AutomationClip::resolveAllIDs();
	return t;
}


/*! \brief Save this track's settings to file
 *
 *  We save the track type and its muted state and solo state, then append the track-
 *  specific settings.  Then we iterate through the clips
 *  and save all their states in turn.
 *
 *  \param doc The QDomDocument to use to save
 *  \param element The The QDomElement to save into
 *  \param presetMode Describes whether to save the track as a preset or not.
 *  \todo Does this accurately describe the parameters?  I think not!?
 *  \todo Save the track height
 */
void Track::saveTrack(QDomDocument& doc, QDomElement& element, bool presetMode)
{
	if (!presetMode)
	{
		element.setTagName( "track" );
	}
	element.setAttribute( "type", static_cast<int>(type()) );
	element.setAttribute( "name", name() );
	if (!presetMode)
	{
		// SPEC-stable-ids.md 3.1: an ATTRIBUTE on the track's own element,
		// never a child element - Track::loadTrack turns an unrecognised child
		// element into a real Clip, so an id element would make every track
		// grow a phantom clip on load, on every track, in every project.
		element.setAttribute( "id", m_id );
	}
	m_mutedModel.saveSettings( doc, element, "muted" );
	m_soloModel.saveSettings( doc, element, "solo" );
	// Save the mutedBeforeSolo value so we can recover the muted state if any solo was active (issue 5562)
	element.setAttribute( "mutedBeforeSolo", int(m_mutedBeforeSolo) );
	// R2.1: only a non-default monitor mode is written, so every track saved before
	// monitoring existed - and every track that never changed it - keeps its bytes.
	if( !presetMode && monitorMode() != defaultMonitorMode() )
	{
		element.setAttribute( "monitor", static_cast<int>( monitorMode() ) );
	}

	if( m_height >= MINIMAL_TRACK_HEIGHT )
	{
		element.setAttribute( "trackheight", m_height );
	}
	
	if (m_color.has_value())
	{
		element.setAttribute("color", m_color->name());
	}

	// The folder relation and the visibility flag (docs/TRACK-FOLDER-DESIGN.md
	// section 4.1; owner items 3+20+21): ATTRIBUTES on the track's own element,
	// never child elements - Track::loadTrack turns an unrecognised child
	// element into a REAL Clip, which is the trap SPEC-stable-ids.md section
	// 3.1 records for the track id. Both are written ONLY when they are not the
	// default, so a project that uses neither re-saves the bytes it always had.
	if (!presetMode && m_parentFolder != nullptr)
	{
		element.setAttribute("folder", m_parentFolder->id());
	}
	if (!presetMode && !m_visible)
	{
		element.setAttribute("visible", 0);
	}
	// 0.5.0 Q050-022: the owner-side fold flag for following automation lanes.
	// Written only when folded (default is shown), so a track that never folded
	// its lanes re-saves the bytes it always had.
	if (!presetMode && m_automationLanesCollapsed)
	{
		element.setAttribute("autolanes", 1);
	}
	// Q050-212: written only for a track that has a channel of its own.
	if (!presetMode && m_linkedChannelId >= 0)
	{
		element.setAttribute("mixlink", m_linkedChannelId);
	}
	
	QDomElement tsDe = doc.createElement( nodeName() );
	// let actual track (InstrumentTrack, PatternTrack, SampleTrack etc.) save its settings
	element.appendChild( tsDe );
	saveTrackSpecificSettings(doc, tsDe, presetMode);

	if (presetMode)
	{
		return;
	}

	// Take lanes and the composite (comping; docs/COMPING.md section 3). TWO
	// contexts since ARCH-4 S7 (SPEC-ARCH-4 1.1 / migration upconversion row):
	//
	//  - A PROJECT FILE's lanes are NOT written here. The compatibility rule
	//    (SPEC-ARCH-4 2) puts new model state only in top-level namespaced
	//    sections - never as a child of <track> - because an older build's
	//    loadTrack materialises an unrecognised <track> child as a real Clip
	//    (5.2 risk 1, the phantom this wave's negative control is about).
	//    Song::saveProjectFile writes them into the top-level <z:lanes>
	//    section instead, only when some track's model is non-empty, so the
	//    document's <track> elements gain nothing (I9 at document scope).
	//
	//  - A JOURNAL CHECKPOINT or a copy payload is not a project file: neither
	//    is ever handed to DataFile::write (ProjectJournal serialises a
	//    JournalData document, a clone its <clonedtrack>), and every comp.*
	//    undo step restores through loadTrack's `takelanes` branch below - so
	//    outside a project save the element is still written HERE, now
	//    UNMARKED. The `metadata="1"` marker goes with the migration row
	//    ("markers dropped - the coercion they guard no longer exists"): S1b
	//    closed the unknown-child coercion for unclaimed names, and the marker
	//    bought nothing on a save path anyway - cleanMetaNodes() DELETED a
	//    marked <takelanes> at every save, so the lane list never reached a
	//    disk through this branch at all (measured, 2026-09-13).
	const Song* song = Engine::getSong();
	const bool savingProjectFile = song != nullptr && song->isSavingProject();
	if (m_takeLanes.hasPersistentState() && !savingProjectFile)
	{
		QDomElement lanesElement = doc.createElement(QStringLiteral("takelanes"));
		m_takeLanes.saveSettings(doc, lanesElement);
		element.appendChild(lanesElement);
	}

	// The frozen take (freeze / bounce-in-place), as ATTRIBUTES on the track's
	// own element - never a child element, for the reason SPEC-stable-ids.md
	// §3.1 gives for the track id: Track::loadTrack turns an unrecognised child
	// element of <track> into a REAL Clip, and so would an older build reading
	// this file. Written ONLY when a take is installed, so a track that was never
	// frozen serialises exactly the bytes it always did.
	//
	// A child element marked metadata="1" cannot be used here: DataFile::write
	// calls cleanMetaNodes(), which REMOVES every element carrying that
	// attribute from a saved project, so a marked take would not survive a save
	// at all (measured on this tree, 2026-09-13: a <frozen metadata="1"> child
	// and a <takelanes metadata="1"> child are both absent from the file
	// project.save writes - which is half of why ARCH-4 S7 moved the lanes into
	// the top-level <z:lanes> section; the other half is the compatibility rule
	// that keeps new state out of <track>).
	if (m_frozen.isFrozen())
	{
		element.setAttribute(QStringLiteral("frozenAudio"), m_frozen.path);
		element.setAttribute(QStringLiteral("frozenStart"),
			QString::number(static_cast<qint64>(m_frozen.startTicks)));
		element.setAttribute(QStringLiteral("frozenEnd"),
			QString::number(static_cast<qint64>(m_frozen.endTicks)));
		element.setAttribute(QStringLiteral("frozenMuted"),
			mutedClipsAttribute(m_frozen.mutedClips));
		// cluster new-p10-33: a COPY PAYLOAD (a clone's <clonedtrack>, the Ctrl-drag <dnddata>) strips the clip
		// ids (a copy is a new object) but keeps this record, so the ids above would name the SOURCE's clips
		// while the copy's are created with fresh ones. The payload therefore carries the muted clips' POSITIONS
		// too, and loadTrack() rebuilds the record from the clips it made (resolveCopiedMutedClips).
		if (!m_frozen.mutedClips.empty() && !ProjectIds::isDocumentElement(element))
		{
			element.setAttribute(QStringLiteral("frozenMutedPos"),
				mutedClipPositionsAttribute(m_frozen.mutedClips, m_clips));
		}
		if (m_frozen.region) { element.setAttribute(QStringLiteral("frozenRegion"), 1); }
	}

	// now save settings of all Clip's
	for (const auto& clip : m_clips)
	{
		clip->saveState(doc, element);
	}

	// SPEC-ARCH-4 1.6.1: the track's own unclaimed children, put back after
	// everything this build writes, exactly as the clips above. Nothing is
	// appended for a track whose load claimed every child, so a project this
	// build understands completely still round-trips unchanged. Child order
	// inside a <track> carries no meaning (children are claimed by name and
	// clips by their position attributes), so the recorded sibling positions
	// are deliberately not honoured here: false.
	reemitUnclaimed( m_unclaimedChildren, doc, element, false );

	// ARCH-4 S3 (SPEC-ARCH-4 1.5 R4): the revision pair, stamped LAST - after
	// the clips and the unclaimed children above - so the fingerprint
	// ProjectIds::writeRevision() takes covers every byte of the track
	// element. Reached only on the non-preset path (presetMode returned
	// earlier), the same guard the stable id uses.
	ProjectIds::writeRevision(element, m_revision, m_revisionWriter,
		m_revisionContentHash);
}

namespace
{

/*! The folder a loading \a track may be linked into now: the one \a folderId
 *  names when it already exists AND may hold the track, else nullptr (the
 *  container root, as for a dangling id). It goes through TrackFolder::canHold,
 *  the gate the post-load pass and the control command use, so a link that
 *  would close a parent cycle (a track naming itself, a folder that is already
 *  its own descendant) is never built: every walk that follows parent pointers
 *  terminates on an acyclic relation only. */
TrackFolder* loadableParentFolder( Track* track, int folderId )
{
	if( folderId < 0 ) { return nullptr; }
	TrackFolder* folder = track->trackContainer()->findTrackFolderById( folderId );
	return folder != nullptr && folder->canHold( track, nullptr ) ? folder : nullptr;
}

} // namespace

/*! \brief Load the settings from a file
 *
 *  We load the track's type and muted state and solo state, then clear out our
 *  current Clip.
 *
 *  Then we step through the QDomElement's children and load the
 *  track-specific settings and clip states from it
 *  one at a time.
 *
 *  \param element the QDomElement to load track settings from
 *  \param presetMode Indicates if a preset or a full track is loaded
 *  \todo Load the track height.
 */
void Track::loadTrack(const QDomElement& element, bool presetMode)
{
	if( static_cast<Type>(element.attribute( "type" ).toInt()) != type() )
	{
		qWarning( "Current track-type does not match track-type of "
							"settings-node!\n" );
	}

	setName( element.hasAttribute( "name" ) ? element.attribute( "name" ) :
			element.firstChild().toElement().attribute( "name" ) );

	m_mutedModel.loadSettings( element, "muted" );
	m_soloModel.loadSettings( element, "solo" );
	// Get the mutedBeforeSolo value so we can recover the muted state if any solo was active.
	// Older project files that didn't have this attribute will set the value to false (issue 5562)
	m_mutedBeforeSolo = QVariant( element.attribute( "mutedBeforeSolo", "0" ) ).toBool();
	// R2.1: absent (every older file) or out of range is the type's default - reset on
	// absence, so a journal restore of a pre-change checkpoint takes a mode change back.
	{
		bool ok = false;
		const int monitor = element.attribute( "monitor" ).toInt( &ok );
		setMonitorMode( ok && monitor >= static_cast<int>( MonitorMode::Off )
			&& monitor <= static_cast<int>( MonitorMode::In )
			? static_cast<MonitorMode>( monitor ) : defaultMonitorMode() );
	}

	// Reset-on-absence for the frozen take (freeze / bounce-in-place): the rule
	// and its reason are stated once in TRACK_RESTORE_SCHEMA above
	// (SPEC-ARCH-4 1.7 R6) - an ELEMENT-valued rule, so the reset is the clear
	// below (whatever this object held before the call) and loadFrozenTake()
	// fills in only what the file's `frozenAudio` carries.
	//
	// Cluster 5412: not for a preset. saveTrack() returns before it writes any
	// frozen attribute when presetMode is set, so a preset has no frozen state to
	// restore, and a preset load returns before deleteClips() so the clips the
	// take muted are still muted. Clearing the take here would leave those clips
	// muted with nothing covering for them - a silent track.
	if (!presetMode)
	{
		clearFrozenTake();
		loadFrozenTake(element);
	}

	// Reset-on-absence for the colour (SPEC-ARCH-4 1.7 R6, the `color` row of
	// TRACK_RESTORE_SCHEMA above): a checkpoint saved before this track was
	// coloured carries no attribute, so the restore takes the colour OFF the
	// object instead of keeping the one it held. Not for a preset - a track
	// preset writes `color` only when the track it was taken from had one, and
	// loading a preset has always left the target track's own colour alone when
	// the preset names none, the same exception the frozen take's reset takes
	// above for Cluster 5412.
	const QString storedColor = element.attribute( "color",
		trackRestoreDefault( "color" ) );
	if (!storedColor.isEmpty())
	{
		setColor(QColor{storedColor});
	}
	else if (!presetMode && m_color.has_value())
	{
		// Only when there is something to take off: setColor() emits
		// colorChanged(), and a load into a fresh track has no colour to clear.
		setColor(std::nullopt);
	}

	if (presetMode)
	{
		QDomNode node = element.firstChild();
		while( !node.isNull() )
		{
			if( node.isElement() && node.nodeName() == nodeName() )
			{
				loadTrackSpecificSettings(node.toElement(), true);
				break;
			}
			node = node.nextSibling();
		}

		return;
	}

	// The stable id (SPEC-stable-ids.md rules R1/R2). A file that carries one
	// keeps it; a legacy file that does not gets the number the constructor
	// already handed out, which is deterministic because Song::loadProject walks
	// the containers in document order. Either way ProjectIds::loadAssignments()
	// counts it, and project.open reports the count as `ids_assigned`, so a
	// legacy file's one-time upgrade is stated rather than silent.
	//
	// A track read out of a COPY payload keeps the id its constructor handed
	// out instead (rule R4): Track::clone() - the duplicate-track action - and
	// the Ctrl-drag of a track both re-load the SOURCE track's element, whose
	// id names a track that is still alive, and two live tracks answering to
	// one `trk-<n>` would make the id an ambiguous address. The wrapper decides
	// it (ProjectIds::isDocumentElement): the clone document is
	// <clonedtrack>, a drag payload <dnddata>, a project <song>. A copy is not
	// an assignment, so nothing is counted for it.
	if (ProjectIds::isDocumentElement(element))
	{
		if (element.hasAttribute("id"))
		{
			bool ok = false;
			const int stored = element.attribute("id").toInt(&ok);
			if (ok && stored >= 0) { setId(stored); }
			else { ProjectIds::noteLoadAssignment(id()); }
		}
		else
		{
			ProjectIds::noteLoadAssignment(id());
		}

		// ARCH-4 S3 (SPEC-ARCH-4 1.5 R4): the revision pair and the content
		// fingerprint the next save compares against. An absent `rev` reads
		// back as 0 - a pre-S3 track is an unrevised track, and loading it
		// behaves exactly as it did before this slice existed.
		ProjectIds::readRevision(element, m_revision, m_revisionWriter,
			m_revisionContentHash);
	}

	// ProjectJournal restores a live Track through this path without the outer
	// project-load lock. Keep clip deletion, reconstruction, and post-load clip
	// adjustments out of audio traversal; project loading can nest this guard.
	auto guard = Engine::audioEngine()->requestChangesGuard();
	deleteClips();

	// The audition is monitoring state, never carried by a file or a checkpoint
	// (include/TakeLane.h): a journal restore must leave it exactly as it was,
	// or undoing a comp edit silently exits the audition. A project load needs
	// no care - clearProject() has already replaced the tracks - so only the
	// <journaldata> parent (the rule TrackContainer::loadSettings uses) opts in.
	const bool journalRestore = element.parentNode().nodeName() == QLatin1String("journaldata");
	const int auditionLane = journalRestore ? m_takeLanes.auditionLane() : -1;

	// Reset-on-absence for the take lanes: a track element with no <takelanes>
	// child empties the model rather than inheriting whatever it held before
	// this call - an ELEMENT-valued rule from TRACK_RESTORE_SCHEMA above
	// (SPEC-ARCH-4 1.7 R6), and the rule the ARCH-4 S7 document form rides: a
	// project's lanes arrive LATER than this walk, through the top-level
	// <z:lanes> section (Song::restoreNamedSection), which fills exactly the
	// tracks it names and leaves every other track empty by this clear.
	// Clip::loadClipEdits follows the same rule for the lane tag itself.
	m_takeLanes.clear();

	// The unclaimed children are reset on absence too, and for a sharper reason:
	// they are what this track will RE-EMIT on the next save, so a child kept
	// from the previous project would be written into this one.
	m_unclaimedChildren.clear();

	QDomNode node = element.firstChild();
	while( !node.isNull() )
	{
		if( node.isElement() )
		{
			if( node.nodeName() == nodeName() )
			{
				loadTrackSpecificSettings(node.toElement(), false);
			}
			else if( node.nodeName() == "takelanes" )
			{
				// The take lanes and the composite (comping; docs/COMPING.md).
				// Since ARCH-4 S7 this is the CHECKPOINT/COPY-PAYLOAD form: a
				// project file carries its lanes in the top-level <z:lanes>
				// section instead. Claimed BY NAME, before the clip branch
				// below, so no reader can coerce it; unmarked now that the
				// metadata="1" marker went with the migration row.
				m_takeLanes.loadSettings( node.toElement() );
			}
			else if( node.nodeName() != "muted"
			&& node.nodeName() != "solo"
			&& !node.toElement().attribute( "metadata" ).toInt() )
			{
				// SPEC-ARCH-4 1.6.3: the child this build does not read - a
				// clip element, or one it has never heard of. The three
				// exclusions above stay: `muted` and `solo` are read by the
				// models just before this walk, and a metadata marker is
				// deleted on write by DataFile::cleanMetaNodes(), so preserving
				// one would resurrect a one-way flag.
				claimClipOrPreserveChild( *this, node.toElement(), m_unclaimedChildren );
			}
		}
		node = node.nextSibling();
	}

	// cluster new-p10-33: a COPY PAYLOAD hands this track the SOURCE's muted-clip record, whose ids name clips
	// that stayed in the source (the clips above were created here with fresh ids - rule R4). The payload's
	// positions resolve it against the clips this load made, by position, so two clips at one window stay told
	// apart. Published under the take's guard: the render thread reads m_frozen.
	if (m_frozen.isFrozen() && element.hasAttribute(QStringLiteral("frozenMutedPos")))
	{
		const auto renderLock = Engine::audioEngine()->requestChangesGuard();
		m_frozen.mutedClips = resolveCopiedMutedClips(element, m_clips, m_frozen.mutedClips);
	}

	// A region take whose audio could not be loaded must not leave the clips the freeze muted silent: the file
	// carries them muted, and with no take there is nothing to cover for them. Releasing the mute is safe
	// while the take is there too, because a loaded take silences its window by itself
	// (frozenTakeSilencesSource), so relinking it later changes nothing audible.
	if (m_frozen.isFrozen() && m_frozenBuffer == nullptr)
	{
		unmuteFrozenClips(m_frozen.mutedClips, m_clips);
	}

	// A take this load rejected (a start or end tick that does not parse) is discarded by loadFrozenTake(), but
	// the file still carries the clips its freeze muted as muted. Their record is read from the attribute here,
	// once the clips are loaded, so they come back unmuted with the take gone. The condition is exactly a
	// rejection: frozenAudio names a file, yet no take was installed.
	if (!m_frozen.isFrozen() && !element.attribute(QStringLiteral("frozenAudio")).isEmpty())
	{
		unmuteFrozenClips(resolveCopiedMutedClips(element, m_clips,
			parseMutedClipsAttribute(element.attribute(QStringLiteral("frozenMuted")))), m_clips);
	}

	// Reset-on-absence for the height (SPEC-ARCH-4 1.7 R6, the `trackheight`
	// row of TRACK_RESTORE_SCHEMA above): a checkpoint saved before this track
	// was resized carries no attribute, so the restore takes the resize back
	// instead of keeping the height the object held. The default is the value
	// the constructor installs, which getHeight() reports as
	// DEFAULT_TRACK_HEIGHT and saveTrack() therefore writes no attribute for -
	// a re-save of such a track gains no byte. A value below
	// MINIMAL_TRACK_HEIGHT is one this build never writes; getHeight() reports
	// it as that same default height.
	m_height = element.attribute( "trackheight",
		trackRestoreDefault( "trackheight" ) ).toInt();

	// The folder relation and the visibility flag (docs/TRACK-FOLDER-DESIGN.md
	// sections 4.3/4.4; owner items 3+20+21): both reset on absence - the rule
	// and both defaults live once in TRACK_RESTORE_SCHEMA above
	// (SPEC-ARCH-4 1.7 R6), the attribute-valued half that table drives. The
	// text is read through trackRestoreInt(), so text that is not a number takes
	// that same default rather than the 0 a silent toInt() answers - 0 is the
	// value that HIDES the track, links the master channel, or names folder 0
	// (cluster new-p14-347).
	//
	// It is done HERE, at the END of the walk, and not before it: the child's
	// own `mixch` is loaded by its own loadTrackSpecificSettings above, and
	// linking a child earlier would make a routing-mode folder record a binding
	// for a channel the child has not read out of the file yet.
	//
	// The link is finished here when the folder already exists - a checkpoint
	// restore re-loads ONE track and no post-load walk runs then - and after the
	// walk by TrackContainer::resolveTrackFolders when it does not, because a
	// file may name a folder that is constructed later in the same walk (a
	// folder created after the tracks it holds sits after them in the file).
	m_pendingFolderId = trackRestoreInt( element, "folder" );
	m_visible = trackRestoreInt( element, "visible" ) != 0;
	// 0.5.0 Q050-022: a checkpoint restore re-reads this track's own XML (an
	// undo/redo of automation.lanes_set_collapsed lands here), so the fold flag
	// is announced when it actually changes - the same signal the setter emits -
	// and the arranger follows the undo/redo without the caller realigning it.
	const bool lanesCollapsedBefore = m_automationLanesCollapsed;
	m_automationLanesCollapsed = trackRestoreInt( element, "autolanes" ) != 0;
	if( lanesCollapsedBefore != m_automationLanesCollapsed )
	{
		emit automationLanesCollapsedChanged();
	}
	// Q050-212: a preset leaves the track's link alone; a copy (ProjectIds::isDocumentElement) has none of its own.
	if( !presetMode )
	{
		m_linkedChannelId = ProjectIds::isDocumentElement( element )
			? trackRestoreInt( element, "mixlink" ) : -1;
	}
	{
		TrackFolder* resolved = loadableParentFolder( this, m_pendingFolderId );
		if( resolved != m_parentFolder ) { setParentFolder( resolved ); }
	}
	// Clip attributes name their take groups; the model carries each group's
	// active lane. Publish after both halves have been read on this track.
	m_takeLanes.synchronizeTakePlayback( m_clips );

	// The checkpoint restored the lanes it carried, and the audition it never
	// carried survives only while the lane it named still exists: an undo that
	// takes the lane away ends the audition with it, rather than leaving a
	// monitoring lane no take can match.
	if (journalRestore && m_takeLanes.hasLane(auditionLane))
	{
		m_takeLanes.setAuditionLane(auditionLane);
	}
}

void Track::savePreset(QDomDocument & doc, QDomElement & element)
{
	saveTrack(doc, element, true);
}

void Track::loadPreset(const QDomElement & element)
{
	loadTrack(element, true);
}

void Track::loadTrackSpecificSettings(const QDomElement& element, bool presetMode)
{
	Q_UNUSED(presetMode)
	loadTrackSpecificSettings(element);
}

void Track::saveSettings(QDomDocument& doc, QDomElement& element)
{
	// Assume that everything should be saved if we are called through SerializingObject::saveSettings
	saveTrack(doc, element, false);
}

void Track::loadSettings(const QDomElement& element)
{
	// Assume that everything should be loaded if we are called through SerializingObject::loadSettings 
	loadTrack(element, false);
}




/*! \brief Add another Clip into this track
 *
 *  \param clip The Clip to attach to this track.
 */
Clip * Track::addClip( Clip * clip )
{
	m_clips.push_back( clip );
	if( Song* song = Engine::getSong() )
	{
		// A clip that arrives already holding targets (moved from another track) brings them along.
		const auto* automation = dynamic_cast<const AutomationClip*>( clip );
		song->noteAutomationGrowth( 1, automation != nullptr ? automation->objects().size() : 0 );
	}

	emit clipAdded( clip );

	return clip; // just for convenience
}




/*! \brief Remove a given Clip from this track
 *
 *  \param clip The Clip to remove from this track.
 */
void Track::removeClip( Clip * clip )
{
	clipVector::iterator it = std::find( m_clips.begin(), m_clips.end(), clip );
	if( it != m_clips.end() )
	{
		const bool hasTakeGroup = clip->hasTakeGroup();
		const int takeGroupId = clip->takeGroupId();
		const int takeLane = clip->laneIndex();
		m_clips.erase( it );
		if( hasTakeGroup ) { m_takeLanes.removeTakeClip( takeGroupId, takeLane, m_clips ); }
		if( Engine::getSong() )
		{
			Engine::getSong()->updateLength();
			Engine::getSong()->setModified();
		}
	}
}


/*! \brief Remove all Clips from this track */
void Track::deleteClips()
{
	while (!m_clips.empty())
	{
		delete m_clips.front();
	}
}


/*! \brief Return the number of clips we contain
 *
 *  \return the number of clips we currently contain.
 */
int Track::numOfClips()
{
	return m_clips.size();
}




/*! \brief Get a Clip by number
 *
 *  If the Clip number is less than our Clip array size then fetch that
 *  numbered object from the array.  Otherwise we warn the user that
 *  we've somehow requested a Clip that is too large, and create a new
 *  Clip for them.
 *  \param clipNum The number of the Clip to fetch.
 *  \return the given Clip or a new one if out of range.
 *  \todo reject Clip numbers less than zero.
 *  \todo if we create a Clip here, should we somehow attach it to the
 *     track?
 */
auto Track::getClip(std::size_t clipNum) -> Clip*
{
	if( clipNum < m_clips.size() )
	{
		return m_clips[clipNum];
	}
	printf( "called Track::getClip( %zu ), "
			"but Clip %zu doesn't exist\n", clipNum, clipNum );
	return createClip( clipNum * TimePos::ticksPerBar() );

}




/*! \brief Determine the given Clip's number in our array.
 *
 *  \param clip The Clip to search for.
 *  \return its number in our array.
 */
int Track::getClipNum( const Clip * clip )
{
//	for( int i = 0; i < getTrackContentWidget()->numOfClips(); ++i )
	clipVector::iterator it = std::find( m_clips.begin(), m_clips.end(), clip );
	if( it != m_clips.end() )
	{
/*		if( getClip( i ) == _clip )
		{
			return i;
		}*/
		return it - m_clips.begin();
	}
	qWarning( "Track::getClipNum(...) -> _clip not found!\n" );
	return 0;
}




/*! \brief Retrieve a list of clips that fall within a period.
 *
 *  Here we're interested in a range of clips that intersect
 *  the given time period.
 *
 *  We return the Clips we find in order by time, earliest Clips first.
 *
 *  \param clipV The list to contain the found clips.
 *  \param start The MIDI start time of the range.
 *  \param end   The MIDI endi time of the range.
 */
void Track::getClipsInRange( clipVector & clipV, const TimePos & start,
							const TimePos & end )
{
	for( Clip* clip : m_clips )
	{
		int s = clip->startPosition();
		int e = clip->endPosition();
		if( ( s <= end ) && ( e >= start ) )
		{
			// Clip is within given range
			// Insert sorted by Clip's position
			clipV.insert(std::upper_bound(clipV.begin(), clipV.end(), clip, Clip::comparePosition),
						clip);
		}
	}
}




/*! \brief Swap the position of two clips.
 *
 *  First, we arrange to swap the positions of the two Clips in the
 *  clips list.  Then we swap their start times as well.
 *
 *  \param clipNum1 The first Clip to swap.
 *  \param clipNum2 The second Clip to swap.
 */
void Track::swapPositionOfClips( int clipNum1, int clipNum2 )
{
	qSwap( m_clips[clipNum1], m_clips[clipNum2] );

	const TimePos pos = m_clips[clipNum1]->startPosition();

	m_clips[clipNum1]->movePosition( m_clips[clipNum2]->startPosition() );
	m_clips[clipNum2]->movePosition( pos );
}




void Track::createClipsForPattern(int pattern)
{
	while( numOfClips() < pattern + 1 )
	{
		TimePos position = TimePos( numOfClips(), 0 );
		Clip * clip = createClip( position );
		clip->changeLength( TimePos( 1, 0 ) );
	}
}




/*! \brief Move all the clips after a certain time later by one bar.
 *
 *  \param pos The time at which we want to insert the bar.
 *  \todo if we stepped through this list last to first, and the list was
 *    in ascending order by Clip time, once we hit a Clip that was earlier
 *    than the insert time, we could fall out of the loop early.
 */
void Track::insertBar( const TimePos & pos )
{
	// we'll increase the position of every Clip, positioned behind pos, by
	// one bar
	for (const auto& clip : m_clips)
	{
		if (clip->startPosition() >= pos)
		{
			clip->movePosition(clip->startPosition() + TimePos::ticksPerBar());
		}
	}
}




/*! \brief Move all the clips after a certain time earlier by one bar.
 *
 *  \param pos The time at which we want to remove the bar.
 */
void Track::removeBar( const TimePos & pos )
{
	// we'll decrease the position of every Clip, positioned behind pos, by
	// one bar
	for (const auto& clip : m_clips)
	{
		if (clip->startPosition() >= pos)
		{
			clip->movePosition(clip->startPosition() - TimePos::ticksPerBar());
		}
	}
}




/*! \brief Return the length of the entire track in bars
 *
 *  We step through our list of Clips and determine their end position,
 *  keeping track of the latest time found in ticks.  Then we return
 *  that in bars by dividing by the number of ticks per bar.
 */
bar_t Track::length() const
{
	// find last end-position
	tick_t last = 0;
	for (const auto& clip : m_clips)
	{
		if (Engine::getSong()->isExporting() && clip->isMuted())
		{
			continue;
		}

		const tick_t cur = clip->endPosition();
		if( cur > last )
		{
			last = cur;
		}
	}

	// A frozen take sounds even where the clips it replaced do not: freeze
	// mutes nothing for a whole-track take, but a REGION freeze mutes the clips
	// inside the region, and Track::length() skips a muted clip during an
	// export - so without this floor a render of a project whose last clips were
	// frozen would stop before the take's own audio (the take would be silent in
	// exactly the render it was made to feed).
	if (m_frozen.isFrozen() && m_frozen.endTicks > last)
	{
		last = m_frozen.endTicks;
	}

	return last / TimePos::ticksPerBar();
}


/*! \brief Make this track play a rendered take instead of its own clips.
 *
 *  The take's audio is opened HERE, on the calling thread (a control-surface
 *  handler or a project load), never on the audio thread. Nothing is changed
 *  when the file cannot be opened: the caller gets a false and a reason, and the
 *  track keeps playing its own clips.
 *
 *  \param path The rendered audio file
 *  \param startTicks Where the take begins on the timeline
 *  \param endTicks Where it ends
 *  \param mutedClips The clips this freeze muted, so unfreeze restores exactly
 *  those (empty for a whole-track freeze, which mutes nothing)
 *  \param error Filled with a reason when this returns false
 */
bool Track::freezeTo(const QString& path, tick_t startTicks, tick_t endTicks,
		const std::vector<FrozenTake::MutedClip>& mutedClips, QString* error, bool region)
{
	if (region && !isValidRegionWindow(startTicks, endTicks))
	{
		if (error != nullptr) { *error = QStringLiteral("a region must end past its start"); }
		return false;
	}
	std::shared_ptr<const SampleBuffer> buffer = openFrozenTakeAudio(path, error);
	return buffer != nullptr && freezeToAudio(std::move(buffer), path, startTicks, endTicks, mutedClips, error, region);
}


std::shared_ptr<const SampleBuffer> Track::openFrozenTakeAudio(const QString& path, QString* error)
{
	if (path.isEmpty())
	{
		if (error != nullptr) { *error = QStringLiteral("the take names no audio file"); }
		return nullptr;
	}
	std::shared_ptr<const SampleBuffer> buffer = SampleBuffer::fromFile(path);
	if (buffer == nullptr || buffer->empty())
	{
		if (error != nullptr) { *error = QStringLiteral("'%1' could not be opened as audio").arg(path); }
		return nullptr;
	}
	return buffer;
}


//! new-p14-51: freezeTo()'s install half, for a caller that opened the take's audio before it edited anything.
bool Track::freezeToAudio(std::shared_ptr<const SampleBuffer> buffer, const QString& path, tick_t startTicks,
		tick_t endTicks, const std::vector<FrozenTake::MutedClip>& mutedClips, QString* error, bool region)
{
	if (region && !isValidRegionWindow(startTicks, endTicks))
	{
		if (error != nullptr) { *error = QStringLiteral("a region must end past its start"); }
		return false;
	}
	if (buffer == nullptr || buffer->empty())
	{
		if (error != nullptr) { *error = QStringLiteral("'%1' could not be opened as audio").arg(path); }
		return false;
	}
	subscribeFrozenTakeSignals();

	// Cluster 5415: playFrozenTake() reads the take's buffer and window on the render thread, so
	// this write waits for the render period to end (the file above was read outside the lock).
#ifdef LMMS_TESTING
	if (s_frozenTakeLockProbeForTest != nullptr) { s_frozenTakeLockProbeForTest(); }
#endif
	const auto renderLock = Engine::audioEngine()->requestChangesGuard();
	// Cluster 5428: a take being replaced hands back the clips it muted first. Its record is
	// overwritten below, so without this unfreeze() could never restore them.
	unmuteFrozenClips(m_frozen.mutedClips, m_clips);
	for (const FrozenTake::MutedClip& muted : mutedClips)
	{
		if (Clip* clip = clipForMuted(m_clips, muted))
		{
			clip->setMuted(true);
		}
	}

	m_frozen.path = path;
	m_frozen.startTicks = startTicks;
	m_frozen.endTicks = endTicks;
	m_frozen.mutedClips = mutedClips;
	m_frozen.region = region;
	m_frozenBuffer = buffer;
	m_frozenTakePlaying.store(false, std::memory_order_relaxed);
	adoptTempoMapForFrozenTake(Engine::getSong()->tempoMap().map());
	const Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
	updateFrozenVoiceCapacity(timeline.loopEnabled(), timeline.loopBegin().getTicks(), timeline.loopEnd().getTicks());
	return true;
}


void Track::unfreeze()
{
	// Cluster 5415: the take and the clips it muted are read by the render thread, so the change
	// waits for the render period (clearFrozenTake() takes the same lock, recursively).
#ifdef LMMS_TESTING
	if (s_frozenTakeLockProbeForTest != nullptr) { s_frozenTakeLockProbeForTest(); }
#endif
	const auto renderLock = Engine::audioEngine()->requestChangesGuard();
	// Exactly the clips this freeze muted come back: a clip the user had muted
	// themselves is not in the record, so it stays muted, and the record names
	// each clip by its stable id, so a clip that shares its window with one of
	// them is not released in its place (cluster new-p10-33).
	unmuteFrozenClips(m_frozen.mutedClips, m_clips);
	clearFrozenTake();
}


void Track::clearFrozenTake()
{
	// Cluster 5415: see freezeTo(); the render thread reads m_frozenBuffer and m_frozen.
	const auto renderLock = Engine::audioEngine()->requestChangesGuard();
	m_frozen = FrozenTake{};
	m_frozenBuffer.reset();
	m_frozenTakePlaying.store(false, std::memory_order_relaxed);
	m_frozenVoiceCapacity.store(8, std::memory_order_relaxed);
	m_frozenLastMapInForce = false;
	m_frozenLastMapKnown = false;
}


void Track::loadFrozenTake(const QDomElement& element)
{
	// Track::loadTrack has already cleared the take (reset on absence), so this
	// only fills in what the file carries. The audio is opened HERE, on the
	// loading thread - never on the audio thread - and a take whose file has
	// moved is still frozen state (the file is what the user asked for): it is
	// reported as unloaded by track.get_state rather than silently dropped.
	FrozenTake take;
	take.path = element.attribute(QStringLiteral("frozenAudio"));
	if (take.path.isEmpty()) { return; }

	if ((element.hasAttribute(QStringLiteral("frozenStart"))
			&& !parseTick(element.attribute(QStringLiteral("frozenStart")), take.startTicks))
		|| (element.hasAttribute(QStringLiteral("frozenEnd"))
			&& !parseTick(element.attribute(QStringLiteral("frozenEnd")), take.endTicks)))
	{
		return;
	}
	take.mutedClips = parseMutedClipsAttribute(
		element.attribute(QStringLiteral("frozenMuted")));
	// A file written before the flag existed: a take that starts after tick 0 or muted clips is a region.
	take.region = element.hasAttribute(QStringLiteral("frozenRegion"))
		? element.attribute(QStringLiteral("frozenRegion")).toInt() != 0
		: (take.startTicks > 0 || !take.mutedClips.empty());
	if (take.region && !isValidRegionWindow(take.startTicks, take.endTicks))
	{
		// A region that ends before it starts is refused like an unparseable tick: the track keeps its own
		// clips, and loadTrack() releases the clips this rejected take muted.
		return;
	}

	// The clips the file carries are already muted (the freeze saved them that
	// way), so the record is NOT replayed here: a load must not write to the
	// clips it is still reading.
	subscribeFrozenTakeSignals();
	std::shared_ptr<const SampleBuffer> buffer = SampleBuffer::fromFile(take.path);
	if (buffer != nullptr && buffer->empty()) { buffer.reset(); }
	const bool missingBuffer = buffer == nullptr;
	const QString takePath = take.path;
#ifdef LMMS_TESTING
	// Cluster 5415: the load's file work is done and its take is about to be published.
	if (s_frozenTakeLockProbeForTest != nullptr) { s_frozenTakeLockProbeForTest(); }
#endif
	// Decode and parse into locals first: the track remains untouched until one
	// guarded publication replaces the metadata and its matching audio buffer.
	{
		const auto renderLock = Engine::audioEngine()->requestChangesGuard();
		m_frozen = std::move(take);
		m_frozenBuffer = std::move(buffer);
		adoptTempoMapForFrozenTake(Engine::getSong()->tempoMap().map());
		const Timeline& timeline = Engine::getSong()->getTimeline(Song::PlayMode::Song);
		updateFrozenVoiceCapacity(timeline.loopEnabled(), timeline.loopBegin().getTicks(), timeline.loopEnd().getTicks());
	}
	if (missingBuffer)
	{
		// The take's file moved or cannot be decoded: the track stays frozen (state is kept so project.relink
		// and freeze.unfreeze can repair it) but the source plays; the load report names both ways out.
		Engine::getSong()->collectError(tr("Frozen take not found: %1 (project.relink points it at the moved file; "
			"freeze.unfreeze, undoable, gives the track its own clips back)").arg(takePath));
	}
}


void Track::adoptTempoMapForFrozenTake(const TempoMap& map)
{
	if (!m_frozen.isFrozen()) { return; }
	// Always kept, inactive or not: the pass helper decides from this copy, so a stale in-force copy must not survive.
	m_frozenLastMapInForce = map.active() && !map.empty();
	m_frozenLastMap = map;
	m_frozenLastMapKnown = true;
}


bool Track::frozenTakeFileMissing() const
{
	return m_frozen.isFrozen() && !QFileInfo(m_frozen.path).isFile();
}


bool Track::frozenTakeSilencesSource(tick_t position) const noexcept
{
	if (!m_frozen.isFrozen() || m_frozenBuffer == nullptr) { return false; }
	if (!m_frozen.region) { return true; }
	return position >= m_frozen.startTicks && (m_frozen.endTicks <= m_frozen.startTicks || position < m_frozen.endTicks);
}


qint64 Track::frozenTakeSourceFrame(const TempoMap& map, int globalTempo, tick_t takeStart, tick_t position,
		int bufferRate, float constantFramesPerTick) noexcept
{
	return static_cast<qint64>(std::llround(BounceInPlace::framesBetweenTicks(takeStart, position,
		constantFramesPerTick, map, globalTempo, bufferRate)));
}


bool Track::frozenTakeSampleWindow(qint64 sourceIn, qint64 sourceOut, int& windowIn, int& windowOut) noexcept
{
	constexpr qint64 maxFrame = std::numeric_limits<int>::max();
	const qint64 cutOut = std::min(sourceOut, maxFrame);
	if (sourceIn < 0 || sourceIn >= cutOut) { return false; }
	windowIn = static_cast<int>(sourceIn);
	windowOut = static_cast<int>(cutOut);
	return true;
}


bool Track::playFrozenTake(const TimePos& start, f_cnt_t /*frames*/, f_cnt_t offset)
{
	if (!m_frozen.isFrozen()) { return false; }
	// A muted track is silent and a frozen one is no exception - and solo, which
	// is expressed as the other tracks' mute flags in this engine, is covered by
	// the same line. A muted pass is not a pass: the flag is cleared so that
	// unmuting resumes the take.
	if (isMuted())
	{
		m_frozenTakePlaying.store(false, std::memory_order_relaxed);
		return false;
	}

	const tick_t position = start.getTicks();
	const bool pastTheEnd = m_frozen.endTicks > m_frozen.startTicks
		&& position >= m_frozen.endTicks;
	if (position < m_frozen.startTicks || pastTheEnd)
	{
		// Outside the take's window, or the transport was moved back before it:
		// a handle queued by an earlier pass belongs to that pass, and the next
		// pass through the window starts a new one.
		m_frozenTakePlaying.store(false, std::memory_order_relaxed);
		return false;
	}
	if (m_frozenBuffer == nullptr) { return false; }

	// One voice per pass through the take. Older passes can still be rendering
	// when a stop, seek, mute or loop re-enters the window, so the pass latch and
	// the active-voice count are separate state.
	if (m_frozenTakePlaying.exchange(true)) { return false; }

	// The same tick-to-frame mapping the render used to cut the take (tempo map aware). The map is read
	// pinned (bounded, race-free: TempoMapPublisher::withRealtimeMap) and whether it is in force comes from
	// the pinned map itself; the last good read is kept, so a read that loses every attempt to a publication
	// still maps frames on the tempo map (or on the one rate, if that is what it last saw) - never on a guess.
	Song* const song = Engine::getSong();
	const sample_rate_t bufferRate = m_frozenBuffer->sampleRate();
	const float oneRate = Engine::framesPerTick(bufferRate);
	const int globalTempo = static_cast<int>(song->getTempo());
	const bool pinned = song->tempoMap().withRealtimeMap([&](const TempoMap& map) {
		m_frozenLastMapInForce = map.active() && !map.empty();
		m_frozenLastMap = map;
	});
	if (pinned) { m_frozenLastMapKnown = true; }
	else if (!m_frozenLastMapKnown)
	{
		// Nothing was ever read: a pass cannot be placed on the take without guessing, so it is skipped and
		// the next pass retries (the source stays suppressed only for that one pass).
		m_frozenTakePlaying.store(false, std::memory_order_relaxed);
		return false;
	}
	// Every pass maps through the one helper, in force or not: its no-tempo-map branch is the widened span, so a
	// negative take start with a large seek cannot wrap here either.
	qint64 sourceIn = frozenTakeSourceFrame(m_frozenLastMap, globalTempo, m_frozen.startTicks, position,
		static_cast<int>(bufferRate), oneRate);
	// The take ends where it says it ends, not where its file happens to end: a pass that began
	// inside the window stops at the source frame the same mapping gives for `endTicks` (cluster
	// 5418). endTicks <= startTicks is "to its own end", the one case that reads the whole buffer.
	qint64 sourceOut = static_cast<qint64>(m_frozenBuffer->size());
	if (m_frozen.endTicks > m_frozen.startTicks)
	{
		sourceOut = std::min(sourceOut, frozenTakeSourceFrame(m_frozenLastMap, globalTempo,
			m_frozen.startTicks, m_frozen.endTicks, static_cast<int>(bufferRate), oneRate));
	}
#ifdef LMMS_TESTING
	if (s_frozenTakeWindowProbeForTest != nullptr) { s_frozenTakeWindowProbeForTest(sourceIn, sourceOut); }
#endif
	// Sample holds int frame indices: a window beyond INT_MAX is cut or refused here, never wrapped.
	int windowIn = 0;
	int windowOut = 0;
	if (!frozenTakeSampleWindow(sourceIn, sourceOut, windowIn, windowOut))
	{
		m_frozenTakePlaying.store(false, std::memory_order_relaxed);
		return false;
	}

	std::uint16_t active = m_frozenActiveVoiceCount.load(std::memory_order_relaxed);
	const std::uint16_t capacity = m_frozenVoiceCapacity.load(std::memory_order_relaxed);
	while (active < capacity && !m_frozenActiveVoiceCount.compare_exchange_weak(
		active, static_cast<std::uint16_t>(active + 1), std::memory_order_relaxed))
	{
	}
	if (active >= capacity)
	{
		Engine::audioEngine()->recordSampleVoiceOverflow();
		return false;
	}

	// The half-open source window starts at the transport-derived sourceIn for
	// this pass. The pool keeps each overlapping pass's cursor and resampler
	// separate and supplies one shared no-effects bus.
	AudioEngine* const audio = Engine::audioEngine();
	auto* const handle = audio->acquirePooledSampleVoice(m_frozenBuffer, windowIn,
		windowOut, 1.0f, offset, this, false);
	if (handle == nullptr)
	{
		frozenVoiceFinished();
		return false;
	}
	if (!audio->addPlayHandle(handle))
	{
		// addPlayHandle owns the handle once it is passed in and has already disposed of the rejected one
		// (a pooled voice is recycled, which also releases this track's active-voice reservation through
		// frozenVoiceFinished), so deleting or finishing it here would be a double-free. Only the pass
		// latch is ours: release it so the next block retries, with sourceIn recomputed from the then
		// current position, instead of the take staying silent until a stop, seek or mute.
		m_frozenTakePlaying.store(false, std::memory_order_relaxed);
		return false;
	}
	return true;
}



/*! \brief Invert the track's solo state.
 *
 *  We have to go through all the tracks determining if any other track
 *  is already soloed.  Then we have to save the mute state of all tracks,
 *  and set our mute state to on and all the others to off.
 */
void Track::toggleSolo()
{
	const TrackContainer::TrackList & tl = m_trackContainer->tracks();

	bool soloBefore = false;
	for (const auto& track : tl)
	{
		if (track != this)
		{
			if (track->m_soloModel.value())
			{
				soloBefore = true;
				break;
			}
		}
	}

	const bool solo = m_soloModel.value();
	// Should we use the new behavior of solo or the older/legacy one?
	const bool soloLegacyBehavior = ConfigManager::inst()->value("app", "sololegacybehavior", "0").toInt();

	for (const auto& track : tl)
	{
		if (solo)
		{
			// save mute-state in case no track was solo before
			if (!soloBefore)
			{
				track->m_mutedBeforeSolo = track->isMuted();
			}
			// Don't mute AutomationTracks (keep their original state) unless we are on the sololegacybehavior mode
			if (track == this)
			{
				track->setMuted(false);
			}
			else if (soloLegacyBehavior || track->type() != Type::Automation)
			{
				track->setMuted(true);
			}
			if (track != this)
			{
				track->m_soloModel.setValue(false);
			}
		}
		else if (!soloBefore)
		{
			// Unless we are on the sololegacybehavior mode, only restores the
			// mute state if the track isn't an Automation Track
			if (soloLegacyBehavior || track->type() != Type::Automation)
			{
				track->setMuted(track->m_mutedBeforeSolo);
			}
		}
	}
}

void Track::setColor(const std::optional<QColor>& color)
{
	m_color = color;
	emit colorChanged();
}

BoolModel *Track::getMutedModel()
{
	return &m_mutedModel;
}

MixerChannel* Track::linkedChannel()
{
	Mixer* mixer = Engine::mixer();
	IntModel* model = m_linkedChannelId >= 0 ? mixerChannelModel() : nullptr;
	if (model == nullptr || mixer == nullptr) { return nullptr; }
	const int index = model->value();
	if (index <= 0 || index >= static_cast<int>(mixer->numChannels())) { return nullptr; }
	MixerChannel* channel = mixer->mixerChannel(index);
	return channel->id() == m_linkedChannelId ? channel : nullptr;
}

void Track::syncLinkedChannelName()
{
	// A project being read carries both names already, and its mixer may not be there yet.
	const Song* song = Engine::getSong();
	if (song == nullptr || song->isLoadingProject()) { return; }
	MixerChannel* channel = linkedChannel();
	if (channel == nullptr || channel->m_name == m_name) { return; }
	channel->m_name = m_name;
	emit Engine::mixer()->dataChanged();
}

void Track::reconcileLinkedChannelName()
{
	if (m_linkedChannelId < 0 || QThread::currentThread() != thread()) { return; }
	const Song* song = Engine::getSong();
	ProjectJournal* journal = Engine::projectJournal();
	if (song == nullptr || song->isLoadingProject() || journal == nullptr || !journal->isJournalling()) { return; }
	MixerChannel* channel = linkedChannel();
	if (channel == nullptr || channel->m_name == m_name) { return; }

	const auto nameChannel = [id = m_linkedChannelId](const QString& name) {
		Mixer* mixer = Engine::mixer();
		for (int i = static_cast<int>(mixer->numChannels()) - 1; i > 0; --i)
		{
			if (mixer->mixerChannel(i)->id() != id) { continue; }
			mixer->mixerChannel(i)->m_name = name;
			emit mixer->dataChanged();
			return;
		}
	};
	const QString before = channel->m_name;
	const QString after = m_name;
	// The route's own checkpoint went on the stack just before this signal, unless the writer asked for none.
	const bool routeStepOnTop = journal->topStepCaptures(mixerChannelModel()->id());
	journal->addJournalAction([nameChannel, before] { nameChannel(before); }, [nameChannel, after] { nameChannel(after); });
	if (routeStepOnTop) { journal->coalesceTopStepIntoPrevious(); }
	nameChannel(after);
}

void Track::setName(const QString& newName)
{
	if (m_name != newName)
	{
		m_name = newName;

		if (auto song = Engine::getSong())
		{
			song->setModified();
		}
		
		emit nameChanged();
	}
}

} // namespace lmms
