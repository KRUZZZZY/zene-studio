/*
 * Clip.cpp - implementation of Clip class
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

#include "Clip.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <span>

#include <QDomDocument>
#include <QDomElement>

#include "AutomationEditor.h"
#include "AutomationClip.h"
#include "ClipLinks.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "ProjectIds.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "Track.h"
#include "TrackContainer.h"


namespace lmms
{

/*! \brief Create a new Clip
 *
 *  Creates a new clip for the given track.
 *
 * \param _track The track that will contain the new object
 */
Clip::Clip( Track * track ) :
	Model( track ),
	m_track( track ),
	// The stable id, handed out once, here, at creation (SPEC-stable-ids.md
	// 2.1, slice 2). It is the number in clip-<n> and it never changes while
	// the clip lives, so a client that was told clip-4 keeps clip-4 when a
	// sibling clip is inserted, deleted, split, reordered or undone - and it
	// is the same number after a save/open cycle, because saveState() writes
	// it into the project file and restoreState() takes it back. The counter
	// is the project-scoped one, shared with the track ids.
	m_id( ProjectIds::allocate() ),
	m_startPosition(),
	m_length(),
	m_mutedModel( false, this, tr( "Mute" ) ),
	m_selectViewOnCreate{false}
{
	if( getTrack() )
	{
		getTrack()->addClip( this );
	}
	setJournalling( false );
	movePosition( 0 );
	changeLength( 0 );
	setJournalling( true );

	// gui-1129: the clip's mute is announced as the CLIP's change. Every writer of it goes through
	// m_mutedModel - the song editor's own toggle and the clip.set_mute command it dispatches, the
	// journal's undo of the BoolModel's checkpoint, a loader - and ClipView repaints on
	// Clip::dataChanged (ModelView::doConnections), never on the model's own signal. Clip::toggleMute
	// used to emit it by hand, for the one writer that existed then; the announcement belongs where
	// every write passes, or a mute written any other way (the command above all) paints nothing.
	connect( &m_mutedModel, &BoolModel::dataChanged, this, &Clip::dataChanged );
}


/*! \brief Copy a Clip
 *
 *  Creates a duplicate clip of the one provided.
 *
 * \param other The clip object which will be copied.
 */
Clip::Clip(const Clip& other):
	Model(other.m_track),
	// The warp state rides the base clip (SPEC-ARCH-4 census row 5): a copy
	// carries it exactly as SampleClip's own copy constructor did when the
	// four members lived there.
	m_warp(other.m_warp),
	m_tempoMode(other.m_tempoMode),
	m_sourceTempo(other.m_sourceTempo),
	m_stretchMode(other.m_stretchMode.load(std::memory_order_relaxed)),
	m_transientRate(other.m_transientRate.load(std::memory_order_relaxed)),
	m_track(other.m_track),
	m_name(other.m_name),
	// A COPY IS A NEW CLIP: it gets its own id and does NOT inherit the
	// source's. clone() is what clip.duplicate, clip.split and the piano
	// roll's own copy/paste are built on, and two clips wearing one id would
	// make an id an ambiguous address - the one thing the contract forbids.
	m_id(ProjectIds::allocate()),
	m_startPosition(other.m_startPosition),
	m_length(other.m_length),
	m_startTimeOffset(other.m_startTimeOffset),
	m_mutedModel(other.m_mutedModel.value(), this, tr( "Mute" )),
	m_autoResize(other.m_autoResize),
	m_selectViewOnCreate{other.m_selectViewOnCreate},
	m_color(other.m_color),
	m_edits(other.m_edits),
	m_laneIndex(other.m_laneIndex),
	m_takeGroupId(other.m_takeGroupId),
	m_activeTakeLane(other.m_activeTakeLane.load(std::memory_order_relaxed)),
	m_linkId(other.m_linkId)
{
	// Before the track holds this clip: a pass must never find the copy without its generation.
	if (!m_warp.empty()) { m_warpLive.publish(m_warp); }
	if (getTrack())
	{
		getTrack()->addClip(this);
	}
	// gui-1129: a copy announces its own mute too - clone() (split, paste, duplicate) builds through
	// this constructor, and a copy whose mute never reached its views would paint stale.
	connect(&m_mutedModel, &BoolModel::dataChanged, this, &Clip::dataChanged);
}

/*! The clip's own element, plus the STABLE ID as an `id` attribute
 *  (SPEC-stable-ids.md slice 2).
 *
 *  ONE override covers all four clip types: MidiClip, SampleClip, PatternClip
 *  and AutomationClip each override saveSettings/loadSettings but NONE of them
 *  overrides saveState/restoreState, so every clip that is written into a
 *  project file - through Track::saveTrack's `clip->saveState(doc, element)`
 *  and through a Journal checkpoint - carries its id, and a checkpoint restore
 *  (which re-loads the element) puts the SAME id back on the clip.
 *
 *  JournallingObject::saveState is called BY NAME, and not SerializingObject's:
 *  it is the override this class inherited before this feature existed, and it
 *  is the one that appends the `<journallingObject id=N metadata="true">` child
 *  every journal checkpoint and every undo step is recorded against. Calling
 *  SerializingObject::saveState directly - as the first cut of this slice did -
 *  drops that child from every clip element the build writes, which is the
 *  defect docs/UNDO-BOUNDS.md records for exactly this reader/writer pair: a
 *  re-created object carries a NEW journal id, every step recorded before the
 *  re-load names a dead object, ProjectJournal::undo() skips it and unwinds an
 *  OLDER one, and ONE control.undo takes back edits the caller never asked for.
 *
 *  The id attribute is written only when the clip is going into a DOCUMENT
 *  (ProjectIds::isDocumentElement): a copy payload carries the source clip's
 *  attributes verbatim, and a clip built from one is a NEW clip that must keep
 *  the id its constructor handed out (rule R4), or two live clips would answer
 *  to one `clip-<n>`.
 */
QDomElement Clip::saveState( QDomDocument & doc, QDomElement & parent )
{
	// cluster new-p14-238: a clip with journalling off - an ARMED sample clip,
	// whose off state is what stops its take's changes journaling - serialises
	// to a null element everywhere, so a track captured for an undo/redo side
	// omitted it and the restore deleted it. Into a JOURNAL capture
	// (ProjectJournal::capturingState) it serialises as itself: the capture is
	// state a step will restore, and the restore re-creates the clip (with the
	// arm flag its capture carries), then puts its own journalling back off.
	// A project save is not a capture, so an armed clip still writes nothing
	// there and every saved project is unchanged. No other clip reaches this
	// branch: only an armed sample clip turns its own journalling off.
	const bool forced = !isJournalling() && ProjectJournal::capturingState();
	if (forced) { setJournalling( true ); }
	QDomElement element = JournallingObject::saveState( doc, parent );
	if (forced) { setJournalling( false ); }

	// The `<warp>` child (SPEC-ARCH-4 census row 5: warp is native to the base
	// clip; formerly written by SampleClip::saveSettings). Deliberately BEFORE
	// the revision stamp below, so writeRevision()'s fingerprint still covers
	// these bytes as it did when saveSettings wrote them.
	saveWarp( doc, element );

	if( ProjectIds::isDocumentElement( element ) )
	{
		element.setAttribute( QStringLiteral( "id" ), m_id );
		// ARCH-4 S3 (SPEC-ARCH-4 1.5 R4): the revision pair, stamped LAST so
		// the fingerprint writeRevision() takes covers every byte the subclass
		// just wrote. Copy payloads never reach this line (the guard above).
		ProjectIds::writeRevision( element, m_revision, m_revisionWriter,
			m_revisionContentHash );
	}

	return element;
}

/*! The clip's own element, plus the id it was written with.
 *
 *  A file that carries one keeps it; a legacy file (or a file that came back
 *  through a build without this feature, which drops the attribute) keeps the
 *  number the constructor already handed out. That fallback is deterministic
 *  because the load walks the containers and their clips in that order, and
 *  the assignment is COUNTED - ProjectIds::loadAssignments() - so project.open
 *  reports it as `ids_assigned` instead of upgrading the file silently.
 *
 *  JournallingObject::restoreState is called BY NAME for the reason saveState
 *  above records: it is the reader that hands the clip back the journal id the
 *  document carries, so the undo steps already recorded against this clip still
 *  find it after a re-load (a checkpoint restore, a track undo).
 *
 *  A clip built from a COPY payload is skipped entirely: it keeps the id its
 *  constructor handed out, because the payload's id names the clip that was
 *  copied, which is still alive (rule R4). A skip is not an assignment, so it
 *  is not counted.
 */
void Clip::restoreState( const QDomElement & element )
{
	JournallingObject::restoreState( element );

	// The `<warp>` child, read UNCONDITIONALLY — before the copy-payload guard
	// below: saveWarp writes it for every payload, so a pasted or cloned clip
	// keeps its warp. It runs after loadSettings, which is where SampleClip read
	// it before the census-row-5 move, and the order is load-bearing:
	// `len`/`off`/`srcin`/`srcout`/`autoresize` and `setSampleFile()` have all
	// applied by then, so the window the markers clamp into is the file's window
	// and the source they are anchored to has been replaced (setSampleFile
	// CLEARS the map when a source changes).
	loadWarp( element );

	if( !ProjectIds::isDocumentElement( element ) )
	{
		return;
	}

	const QString stored = element.attribute( QStringLiteral( "id" ) );
	bool ok = false;
	const int id = stored.toInt( &ok );
	if( !stored.isEmpty() && ok && id >= 0 )
	{
		setId( id );
	}
	else
	{
		// m_id, not id(): the local above is named `id` and shadows the accessor.
		ProjectIds::noteLoadAssignment( m_id );
	}

	// ARCH-4 S3: the loaded content fingerprint and the revision pair the next
	// save compares against. Absent attributes read back as "rev 0, no
	// writer" - a pre-S3 clip is an unrevised clip.
	ProjectIds::readRevision( element, m_revision, m_revisionWriter,
		m_revisionContentHash );
}

/*! Replace the id with \a id, and raise the project counter above it so the
 *  number can never be handed out again (SPEC-stable-ids.md rule R3).
 *
 *  A negative value is ignored: it is not a number this surface can address,
 *  and the constructor's id is always a valid answer.
 */
void Clip::setId( int id )
{
	if( id < 0 )
	{
		return;
	}
	m_id = id;
	ProjectIds::observe( id );
}

void Clip::setClipEdits(const ClipEdits& edits)
{
	if (m_edits == edits) { return; }
	m_edits = edits;
	emit clipEditsChanged();
	emit dataChanged();
}

/*! \brief Destroy a Clip
 *
 *  Destroys the given clip.
 *
 */
Clip::~Clip()
{
	emit destroyedClip();

	if( getTrack() )
	{
		getTrack()->removeClip( this );
	}
}




/*! \brief Move this Clip's position in time
 *
 *  If the clip has moved, update its position.  We
 *  also add a journal entry for undo and update the display.
 *
 * \param _pos The new position of the clip.
 */
void Clip::movePosition( const TimePos & pos )
{
	TimePos newPos = std::max(0, pos.getTicks());
	if (m_startPosition != newPos)
	{
		Engine::audioEngine()->requestChangeInModel();
		m_startPosition = newPos;
		Engine::audioEngine()->doneChangeInModel();
		Engine::getSong()->updateLength();
		emit positionChanged();
	}
}




/*! \brief Change the length of this Clip
 *
 *  If the clip's length has changed, update it.  We
 *  also add a journal entry for undo and update the display.
 *
 * \param _length The new length of the clip.
 */
void Clip::changeLength( const TimePos & length )
{
	if (m_length == length) { return; }

	m_length = length;
	Engine::getSong()->updateLength();
	emit lengthChanged();
}




bool Clip::comparePosition(const Clip *a, const Clip *b)
{
	return a->startPosition() < b->startPosition();
}




/*! \brief Copies the state of a Clip to another Clip
 *
 *  This method copies the state of a Clip to another Clip
 */
void Clip::copyStateTo( Clip *src, Clip *dst )
{
	// If the node names match we copy the state
	if( src->nodeName() == dst->nodeName() ){
		QDomDocument doc;
		QDomElement parent = doc.createElement( "StateCopy" );
		src->saveState( doc, parent );

		const TimePos pos = dst->startPosition();
		dst->restoreState( parent.firstChild().toElement() );
		dst->movePosition( pos );

		AutomationClip::resolveAllIDs();
		// Headless there is no automation editor to refresh.
		if (gui::getGUI() != nullptr && gui::getGUI()->automationEditor() != nullptr)
		{
			gui::getGUI()->automationEditor()->m_editor->updateAfterClipChange();
		}
	}
}

bool Clip::hasTrackContainer() const
{
	return getTrack() != nullptr && getTrack()->trackContainer() != nullptr;
}

bool Clip::isInPattern() const
{
	return hasTrackContainer()
		&& getTrack()->trackContainer()->type() == TrackContainer::Type::Pattern;
}

bool Clip::manuallyResizable() const
{
	return !isInPattern();
}



/*! \brief Mutes this Clip, or unmutes it: the pair the song editor's gesture and clip.set_mute flip
 *
 *  The value is the clip's mute BoolModel, so the write journals the same one-step checkpoint either
 *  way, and the model's own change is announced as Clip::dataChanged by the constructor (gui-1129:
 *  the announcement used to be made here, which left every other writer - the clip.set_mute command
 *  the song editor dispatches above all - painting nothing).
 */
void Clip::toggleMute()
{
	setMuted( !isMuted() );
}




TimePos Clip::startTimeOffset() const
{
	return m_startTimeOffset;
}




void Clip::setStartTimeOffset( const TimePos &startTimeOffset )
{
	m_startTimeOffset = startTimeOffset;
}




/*! \brief Write the clip's fades and its gain onto its own element.
 *
 *  Additive by construction (docs/CLIP-CAPTURE-DESIGN.md §2.6, invariant I9):
 *  every new attribute is written ONLY for a value that differs from the neutral
 *  default, so a clip nobody has edited serialises exactly as it did before
 *  these values existed. That is the same rule this file's callers already
 *  follow for `srcin`/`srcout` and for the `<warp>` child element, and it is
 *  what makes "an old project with no fade element loads byte-identically" a
 *  property rather than a hope.
 *
 *  The gain is stored in dB (the design's file format) and the fades in ticks,
 *  because ticks are the unit of the timeline they ramp over.
 *
 *  The take lane (comping, docs/COMPING.md) rides the same helper rather than a
 *  second one: it is the clip's other non-default attribute, it follows the same
 *  write-nothing-when-default rule, and every caller of this pair therefore
 *  carries the lane tag by construction. Since ARCH-4 S7 the value names the
 *  clip's per-track slot among the track's `<z:lane id>` entities (the
 *  top-level `<z:lanes>` section, docs/COMPING.md section 3); the attribute
 *  itself is byte-identical to what it always wrote - an older build reading
 *  the same index is exactly the point.
 */
namespace
{

//! ED-152 / ED-179: the speed ramp, the speed fades and the pre-fades, each written only when set (I9, additive).
void saveSpeed(const ClipEdits& edits, QDomElement& element)
{
	if (edits.speedFrom != 100) { element.setAttribute("speedfrom", edits.speedFrom); }
	if (edits.speedTo != 100) { element.setAttribute("speedto", edits.speedTo); }
	if (edits.speedInTicks > 0) { element.setAttribute("speedin", edits.speedInTicks); }
	if (edits.speedOutTicks > 0) { element.setAttribute("speedout", edits.speedOutTicks); }
	if (edits.preFadeInTicks > 0) { element.setAttribute("prefadein", edits.preFadeInTicks); }  // 0.5.0 ED-179
	if (edits.preFadeOutTicks > 0) { element.setAttribute("prefadeout", edits.preFadeOutTicks); }
}

//! A speed percent attribute, 25..400; absent or unreadable is plain playback (100), never the slowest speed.
int speedPercentOf(const QDomElement& element, const QString& name)
{
	bool ok = false;
	const int percent = element.attribute(name).toInt(&ok);
	return ok ? std::clamp(percent, 25, 400) : 100;
}

void loadSpeed(const QDomElement& element, ClipEdits* edits)
{
	edits->speedFrom = speedPercentOf(element, QStringLiteral("speedfrom"));
	edits->speedTo = speedPercentOf(element, QStringLiteral("speedto"));
	edits->speedInTicks = std::max(0, element.attribute("speedin", "0").toInt());
	edits->speedOutTicks = std::max(0, element.attribute("speedout", "0").toInt());
	edits->preFadeInTicks = std::max(0, element.attribute("prefadein", "0").toInt());  // 0.5.0 ED-179: absent is none
	edits->preFadeOutTicks = std::max(0, element.attribute("prefadeout", "0").toInt());
}

} // namespace

void Clip::saveClipEdits(QDomElement& element) const
{
	// The design's own attribute name for a clip's take lane (§2.6): since
	// ARCH-4 S7 the value indexes the track's `<z:lane id>` entities; the
	// name, the >0 rule and the bytes do not move.
	if (m_laneIndex > 0)
	{
		element.setAttribute("lane", m_laneIndex);
	}
	// The group is additive clip state: ordinary clips keep the old bytes, and
	// the track-owned TakeLaneModel persists the active lane and user-choice bit.
	if (m_takeGroupId >= 0)
	{
		element.setAttribute("takegroup", m_takeGroupId);
	}
	/* The link group (row 6). Written only when the clip is a member, like the
	 * lane above: an unlinked clip - every clip in every project written before
	 * this feature - carries no `link` attribute at all, so I9 (additive
	 * serialisation) holds without a migration entry. */
	if (m_linkId > 0)
	{
		element.setAttribute("link", m_linkId);
	}
	if (m_edits.gain != 1.0f)
	{
		element.setAttribute("gain", QString::number(gainLinearToDb(m_edits.gain), 'f', 6));
	}
	if (m_edits.fadeInTicks != 0)
	{
		element.setAttribute("fadein", m_edits.fadeInTicks);
	}
	if (m_edits.fadeOutTicks != 0)
	{
		element.setAttribute("fadeout", m_edits.fadeOutTicks);
	}
	// Owner decision 2026-10-08: the offset fades are written only when set (I9, additive).
	if (m_edits.fadeInOffsetTicks != 0) { element.setAttribute("fadeinoffset", m_edits.fadeInOffsetTicks); }
	if (m_edits.fadeOutOffsetTicks != 0) { element.setAttribute("fadeoutoffset", m_edits.fadeOutOffsetTicks); }
	if (m_edits.fadeOffsetGap) { element.setAttribute("fadeoffsetgap", "1"); }
	if (m_edits.fadeInShape != FadeShape::Linear)
	{
		element.setAttribute("fadeinshape", static_cast<int>(m_edits.fadeInShape));
	}
	if (m_edits.fadeOutShape != FadeShape::Linear)
	{
		element.setAttribute("fadeoutshape", static_cast<int>(m_edits.fadeOutShape));
	}
	// ED-038: the transpose, written only when it is not zero (I9, additive).
	if (m_edits.transpose != 0)
	{
		element.setAttribute("transpose", m_edits.transpose);
	}
	// ED-153: the formant handling, each written only when set (I9, additive).
	if (m_edits.keepFormants) { element.setAttribute("formantkeep", 1); }
	if (m_edits.formant != 0) { element.setAttribute("formant", m_edits.formant); }
	if (m_edits.loopTicks > 0) { element.setAttribute("loop", m_edits.loopTicks); }  // ED-029
	if (m_edits.hasAudioLoop())  // ED-029 / ED-028 (audio): the loop in source frames, the offset only when set
	{
		element.setAttribute("loopfrom", QString::number(m_edits.audioLoopStart));
		element.setAttribute("loopframes", QString::number(m_edits.audioLoopFrames));
		if (m_edits.audioLoopOffset != 0) { element.setAttribute("loopoffset", QString::number(m_edits.audioLoopOffset)); }
	}
	if (m_edits.snapTicks > 0) { element.setAttribute("snappoint", m_edits.snapTicks); }  // ED-022
	saveSpeed(m_edits, element);  // ED-152 / ED-179
	// ED-042: the gain envelope, written only when there is one (I9, additive).
	if (m_edits.hasEnvelope())
	{
		element.setAttribute("gainenv", envelopeToText(m_edits));
	}
	// Q050-125: the clip's polarity, written only when it is inverted (I9, additive): every project
	// written before this loads with polarity off and renders exactly as it did.
	if (m_edits.hasPolarity()) { element.setAttribute("invert", "1"); }
}




/*! Write the clip's `<warp>` child (SPEC-ARCH-4 census row 5: the element
 *  moves from SampleClip::saveSettings to the base clip — the mode/tempo/
 *  stretch/marker vocabulary ports unchanged; task #597, design §2.4/§2.6).
 *
 *  Additive by construction (I9), the same rule saveClipEdits follows: a clip
 *  with no markers, the default (follower) tempo mode and the default
 *  (resampling) stretch mode writes no `<warp>` element at all, so a project
 *  without warp serialises exactly as it did before warp existed.
 *
 *  The child is inserted BEFORE the element's first child, not appended:
 *  saveSettings runs inside JournallingObject::saveState, which appends
 *  `<journallingObject>` after it, so `[warp][journallingObject]` is the order
 *  every writer has produced so far. Appending here would silently reorder the
 *  file on the first resave of a warp project; contentSignature() excludes the
 *  journal node, but a file a human diffs must not move either.
 */
void Clip::saveWarp(QDomDocument& doc, QDomElement& element) const
{
	// !isJournalling: saveState handed back a null element and saveSettings
	// never ran, so there is nothing to mirror — the guard the old call site
	// inside saveSettings had by construction.
	if (element.isNull())
	{
		return;
	}
	const TransientRepeatRate rate = TransientRepeatRate::unpack(m_transientRate.load(std::memory_order_acquire));
	if (!m_warp.empty() || m_tempoMode != WarpTempoMode::FollowProject
		|| m_stretchMode != WarpStretchMode::Resample || !rate.isDefault())
	{
		QDomElement warp = doc.createElement( "warp" );
		warp.setAttribute( "mode", m_tempoMode == WarpTempoMode::SourceTempo ? "source" : "follow" );
		if (m_tempoMode == WarpTempoMode::SourceTempo)
		{
			warp.setAttribute( "tempo", QString::number( m_sourceTempo ) );
		}
		// Row 30 of the 0.3.0 list: how the rate change is rendered. Written
		// only when it is not the historical resampling, so a clip that never
		// chose the stretch serialises byte for byte as #597 left it.
		//
		// The FILE vocabulary is the one the two older modes have always used:
		// "wsola" (PreservePitch) and "rubberband" (Complex) keep every file
		// this and older builds wrote mutually readable, so only the three
		// genuinely new modes introduce new tokens (Q050-036). The wire and UI
		// vocabulary is the canonical one (warpStretchModeName); both are read
		// back by warpStretchModeFromName.
		if (m_stretchMode != WarpStretchMode::Resample)
		{
			switch (m_stretchMode)
			{
			case WarpStretchMode::PreservePitch: warp.setAttribute("stretch", "wsola"); break;
			case WarpStretchMode::Complex: warp.setAttribute("stretch", "rubberband"); break;
			case WarpStretchMode::Beats: warp.setAttribute("stretch", "beats"); break;
			case WarpStretchMode::Tones: warp.setAttribute("stretch", "tones"); break;
			case WarpStretchMode::Texture: warp.setAttribute("stretch", "texture"); break;
			case WarpStretchMode::Repeat: warp.setAttribute("stretch", "repeat"); break;
			case WarpStretchMode::Gate: warp.setAttribute("stretch", "gate"); break;
			case WarpStretchMode::Resample: break;
			}
		}
		// Q050-162: the Repeat / Gate interval ("1/8", "125ms"), only when it is
		// not the default, so every file that never set it is unchanged.
		if (!rate.isDefault()) { warp.setAttribute("repeat_rate", rate.name()); }
		for (const auto& marker : m_warp.all())
		{
			QDomElement node = doc.createElement( "marker" );
			node.setAttribute( "src", QString::number( marker.sourceFrame ) );
			node.setAttribute( "pos", QString::number( marker.offsetTicks ) );
			warp.appendChild( node );
		}
		element.insertBefore( warp, element.firstChild() );
	}
}




namespace
{

/*! SPEC-ARCH-4 1.7 Requirement 6 (slice S4): the clip element's
 *  checkpoint-restore SCHEMA, stated once - reset-on-absence is derived from
 *  this table (absent => default) instead of from a comment per field. A
 *  journal checkpoint restores by RE-LOADING the element, so state that
 *  survived its own absence could never be taken back off; an attribute the
 *  table does not name is a schema change nobody declared and fails loudly.
 */
struct ClipRestoreRule
{
	const char* attribute; // the attribute read on the clip's own element
	const char* fallback;  // absent => this value
};

constexpr ClipRestoreRule CLIP_RESTORE_SCHEMA[] = {
	{ "lane", "0" }, // absent => never assigned to a take lane (lane 0)
	{ "takegroup", "0" }, // absent => not a member of a loop-recording take group
	{ "link", "0" }, // absent => unlinked, exactly what link_create's checkpoint carries
};

//! The schema's default for \a attribute (SPEC-ARCH-4 1.7 R6).
const char* clipRestoreDefault(const char* attribute)
{
	for (const ClipRestoreRule& rule : CLIP_RESTORE_SCHEMA)
	{
		if (qstrcmp(rule.attribute, attribute) == 0)
		{
			return rule.fallback;
		}
	}
	Q_ASSERT_X(false, "clipRestoreDefault", "attribute missing from CLIP_RESTORE_SCHEMA");
	return "";
}

} // namespace

/*! \brief Read the clip's fades and its gain back off its own element.
 *
 *  A file that carries none of these attributes - every project written before
 *  this change - leaves the edits at their neutral defaults, which is what makes
 *  the load side of I9 hold without a migration entry: an unknown attribute is
 *  ignored by an old build, and an absent attribute is neutral in a new one.
 *
 *  A negative length or an out-of-range shape index is a malformed file rather
 *  than a user edit, so it is clamped to the nearest legal value instead of
 *  being carried into the render (the render path must never see a fade that
 *  runs backwards).
 */
void Clip::loadClipEdits(const QDomElement& element)
{
	ClipEdits edits;
	if (element.hasAttribute("gain"))
	{
		// Same policy as the malformed shapes above: an unreadable or
		// non-finite value loads neutral, a finite out-of-range one is clamped
		// to the gain range `clip.set_gain` accepts. Either way the render path
		// never sees a NaN or an infinite multiplier from a project file.
		bool ok = false;
		const float gainDb = element.attribute("gain").toFloat(&ok);
		if (!ok || !std::isfinite(gainDb))
		{
			edits.gain = 1.0f;
		}
		else
		{
			edits.gain = gainDbToLinear(std::clamp(gainDb, MinGainPointDb, MaxGainPointDb));
		}
	}
	edits.fadeInTicks = std::max(0, element.attribute("fadein", "0").toInt());
	edits.fadeOutTicks = std::max(0, element.attribute("fadeout", "0").toInt());
	edits.fadeInOffsetTicks = std::max(0, element.attribute("fadeinoffset", "0").toInt());
	edits.fadeOutOffsetTicks = std::max(0, element.attribute("fadeoutoffset", "0").toInt());
	edits.fadeOffsetGap = element.attribute("fadeoffsetgap", "0") == "1";
	// An offset fade is a pair (withValidOffsetFades); a file with a lone one - or one next to a zero-length ramp - loads
	// as the ordinary fades. A pair that no longer lines up with the clip's length is repaired where it is used.
	if (edits.fadeInOffsetTicks == 0 || edits.fadeOutOffsetTicks == 0 || edits.fadeInTicks == 0 || edits.fadeOutTicks == 0)
	{
		edits.fadeInOffsetTicks = 0;
		edits.fadeOutOffsetTicks = 0;
		edits.fadeOffsetGap = false;
	}

	const auto shapeFromIndex = [](int index) {
		switch (index)
		{
		case static_cast<int>(FadeShape::Exponential): return FadeShape::Exponential;
		case static_cast<int>(FadeShape::EqualPower): return FadeShape::EqualPower;
		case static_cast<int>(FadeShape::Logarithmic): return FadeShape::Logarithmic;
		case static_cast<int>(FadeShape::SCurve): return FadeShape::SCurve;
		default: return FadeShape::Linear;
		}
	};
	edits.fadeInShape = shapeFromIndex(element.attribute("fadeinshape", "0").toInt());
	edits.fadeOutShape = shapeFromIndex(element.attribute("fadeoutshape", "0").toInt());
	envelopeFromText(element.attribute("gainenv"), &edits);
	edits.transpose = std::clamp(element.attribute("transpose", "0").toInt(), -48, 48);
	edits.keepFormants = element.attribute("formantkeep", "0").toInt() != 0;
	edits.formant = std::clamp(element.attribute("formant", "0").toInt(), -24, 24);
	edits.loopTicks = std::max(0, element.attribute("loop", "0").toInt());
	edits.audioLoopFrames = std::max<qlonglong>(0, element.attribute("loopframes", "0").toLongLong());
	if (edits.audioLoopFrames > 0)  // an offset or a start without a loop is not a loop
	{
		edits.audioLoopStart = std::max<qlonglong>(0, element.attribute("loopfrom", "0").toLongLong());
		edits.audioLoopOffset = element.attribute("loopoffset", "0").toLongLong();
	}
	edits.snapTicks = std::max(0, element.attribute("snappoint", "0").toInt());
	loadSpeed(element, &edits);
	// Q050-125: polarity is reset by absence, so every file written before this attribute loads
	// non-inverted - the same additive rule as the gain and the envelope above.
	edits.polarityInverted = element.attribute("invert", "0").toInt() != 0;

	m_edits = edits;
	// Reset-on-absence for `lane` and `link`: both defaults live once in
	// CLIP_RESTORE_SCHEMA above (SPEC-ARCH-4 1.7 R6). Every file written before
	// comping has no `lane`, so such a clip loads as lane 0 and the pre-edit
	// state stays reachable from a journal checkpoint; the checkpoint a
	// clip.link_create takes BEFORE the first link carries no `link`, so loading
	// it restores "unlinked" exactly - the inverse of a first link is a real
	// inverse rather than a no-op.
	m_laneIndex = std::max(0, element.attribute("lane", clipRestoreDefault("lane")).toInt());
	bool takeGroupOk = false;
	const int takeGroupId = element.attribute("takegroup", clipRestoreDefault("takegroup")).toInt(&takeGroupOk);
	m_takeGroupId = element.hasAttribute("takegroup") && takeGroupOk && takeGroupId >= 0
		? takeGroupId : -1;
	/* A take-group id is an id READ FROM THE FILE, so it is observed here for
	 * the same reason `link` is below (SPEC-stable-ids.md R3: a number that has
	 * been handed out is never handed out again). The number comes from this
	 * same project counter - a recorded take group is named after the clip that
	 * started it (MidiTakeRecorder::commitLoopTakes), a sample take group after
	 * its source clip (SampleClip::newLaneClip) - and it outlives that clip:
	 * delete the armed take clip and the takes remaining still wear its number
	 * while no clip in the file names it any more. A file does not always carry
	 * the counter either (an older build drops `next-id`, which it does not
	 * know, and keeps `takegroup`), so without this reservation the counter is
	 * only the walk's high-water mark and a NEW take group can be handed the
	 * number those takes carry - which merges unrelated takes into one comp.
	 * Only a POSITIVE id is observed, exactly like `link` below: a file that
	 * writes the group number 0 necessarily holds a clip, and that clip's own
	 * id has already lifted the counter to 1, so 0 cannot come back anyway and
	 * observing it would only move a `next-id` the file already wrote. */
	if (m_takeGroupId > 0)
	{
		ProjectIds::observe(m_takeGroupId);
	}
	m_activeTakeLane.store(-1, std::memory_order_relaxed); // rebound from TakeLaneModel after load
	/* An id read from a file is OBSERVED by the project-scoped counter
	 * (SPEC-stable-ids.md R3), so a group number that a project already uses can
	 * never be handed out again by allocateGroupId() - including for a reloaded
	 * document whose ids are read before any new clip is created. */
	m_linkId = std::max(0, element.attribute("link", clipRestoreDefault("link")).toInt());
	if (m_linkId > 0)
	{
		ProjectIds::observe(m_linkId);
	}
}




/*! Read the clip's `<warp>` child (SPEC-ARCH-4 census row 5: the reader moved
 *  here from SampleClip::loadSettings; the mode/tempo/stretch/marker
 *  vocabulary is read unchanged — task #597).
 *
 *  Called from restoreState right after loadSettings — the position this code
 *  had inside SampleClip::loadSettings — and UNCONDITIONALLY, before the
 *  copy-payload guard, because saveWarp writes the child for every payload: a
 *  pasted or cloned clip keeps its warp.
 *
 *  RESET-ON-ABSENCE (SPEC-ARCH-4 1.7 R6, the CLIP_RESTORE_SCHEMA rule stated
 *  here in its child-element form): no `<warp>` child means "this clip has no
 *  markers and follows the project" — #597 writes the element only when that
 *  is not the truth. Resetting in the else branch is what makes the clip's own
 *  journal checkpoint a TRUE inverse of a warp edit: the checkpoint a warp.*
 *  command takes captures the clip BEFORE its first marker is added, i.e.
 *  state with no `<warp>` element, and control.undo replays it through this
 *  function. Without the branch the restore would leave the added marker in
 *  place (the registered catcher is ControlWarpCommandsTest
 *  markerEditsAreReversibleThroughTheJournal, and ClipWarpPersistenceTest
 *  restores an element without `<warp>` onto a warped clip directly).
 *
 *  A fresh load from a project file is unaffected — the members already hold
 *  exactly these defaults — so no existing project's sound moves.
 */
void Clip::loadWarp(const QDomElement& element)
{
	if (const auto warpNode = element.firstChildElement("warp"); !warpNode.isNull())
	{
		std::array<WarpMarker, WarpMarkers::MaxMarkers> markers{};
		std::size_t count = 0;
		for (auto node = warpNode.firstChildElement("marker");
			!node.isNull() && count < static_cast<std::size_t>(WarpMarkers::MaxMarkers);
			node = node.nextSiblingElement("marker"))
		{
			markers[count++] = { node.attribute("src", "0").toULongLong(),
				node.attribute("pos", "0").toInt() };
		}
		// The engine keeps the first MaxMarkers entries (the loop above). The
		// rest are not loaded, so the next save would not write them: say so
		// instead of shrinking the map silently (BUG 10, cluster new-p16-325).
		if (const int stored = warpNode.elementsByTagName("marker").count(); stored > WarpMarkers::MaxMarkers)
		{
			Engine::getSong()->collectError(tr("Warp markers in the project file: %1 found, "
				"but this build keeps %2; the other %3 were left out and will not be saved again.")
				.arg(stored).arg(WarpMarkers::MaxMarkers).arg(stored - WarpMarkers::MaxMarkers));
		}

		m_tempoMode = warpNode.attribute("mode", "follow") == "source"
			? WarpTempoMode::SourceTempo : WarpTempoMode::FollowProject;
		m_sourceTempo = warpNode.attribute("tempo", "0").toFloat();
		// Row 30: absent means varispeed resampling, which is what every file
		// written before this attribute existed asks for. The vocabulary is
		// the FILE one ("wsola", "rubberband") plus the canonical mode names
		// and the "resample" alias — all through one mapping, so a name the
		// engine does not know is the default, not an error (owner decision 12).
		WarpStretchMode mode = WarpStretchMode::Resample;
		warpStretchModeFromName(warpNode.attribute("stretch", "resample"), &mode);
		// Q050-162: absent (or unreadable) is the default interval, before the
		// mode is published so a handle that sees a Repeat mode sees its rate.
		TransientRepeatRate rate;
		TransientRepeatRate::fromName(warpNode.attribute("repeat_rate"), &rate);
		m_transientRate.store(rate.pack(), std::memory_order_release);
		// Voices first, mode second: a render thread that sees the mode finds its pool.
		prepareWarpStretchMode(mode);
		m_stretchMode.store(mode, std::memory_order_release);

		WarpMarkers loaded;
		if (count > 0 && !loaded.set(std::span<const WarpMarker>(markers.data(), count)))
		{
			Engine::getSong()->collectError(tr("Warp markers in the project file "
				"are not strictly increasing; they were ignored."));
		}
		publishWarp(loaded);
	}
	else
	{
		// Reset-on-absence: see the function comment — this branch IS the
		// negative control's subject (neuter it and the two tests named above
		// fail, because a restored checkpoint would keep its warp).
		publishWarp(WarpMarkers{});
		m_tempoMode = WarpTempoMode::FollowProject;
		m_sourceTempo = 0.0f;
		m_stretchMode.store(WarpStretchMode::Resample, std::memory_order_release);
		m_transientRate.store(TransientRepeatRate{}.pack(), std::memory_order_release);
	}
}

void Clip::publishWarp(const WarpMarkers& map)
{
	// Only this (control) thread touches m_warp. An old project's clip has no markers and publishes nothing on load.
	if (m_warp == map) { return; }
	m_warp = map;
	m_warpLive.publish(m_warp);
}

namespace
{
const WarpMarkers s_noWarp{};
thread_local const Clip* s_passClip = nullptr;
thread_local const WarpMarkers* s_passMap = nullptr;
} // namespace

Clip::WarpPassScope::WarpPassScope(const Clip& clip, const WarpSnapshot& snapshot) noexcept :
	m_previousClip(s_passClip),
	m_previousMap(s_passMap)
{
	s_passClip = &clip;
	s_passMap = snapshot.map();
}

Clip::WarpPassScope::~WarpPassScope()
{
	s_passClip = m_previousClip;
	s_passMap = m_previousMap;
}

const WarpMarkers& Clip::passWarp() const noexcept
{
	if (s_passClip != this) { return m_warp; }
	return s_passMap != nullptr ? *s_passMap : s_noWarp;
}

void Clip::setName(const QString& name)
{
	if (m_name == name) { return; }
	m_name = name;
	emit dataChanged();
	ClipLinks::mirrorPresentation(this);
}

void Clip::setColor(const std::optional<QColor>& color)
{
	if (m_color == color) { return; }
	m_color = color;
	emit colorChanged();
	ClipLinks::mirrorPresentation(this);
}

} // namespace lmms
