/*
 * Note.cpp - implementation of class note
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


#include <QDomElement>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "Note.h"
#include "DetuningHelper.h"
#include "ProjectIds.h"
#include "Song.h"

namespace lmms
{

namespace
{

qint64 readNoteInteger( const QDomElement& element, const char* name )
{
	bool ok = false;
	const qint64 value = element.attribute( QString::fromLatin1( name ) ).toLongLong( &ok );
	return ok ? value : 0;
}


//! The note volume or panning an optional document attribute spells, CLAMPED
//! AS AN INTEGER before it is ever narrowed into the member that holds it:
//! volume_t is uint8_t and panning_t int8_t, so assigning the parsed int
//! straight into the member narrowed before it bounded - <note vol="300">
//! loaded as volume 44, <note vol="-1"> as 255 (past MaxVolume), <note
//! pan="200"> as -56. Out of range is audible, not cosmetic:
//! panningToVolumeVector() returns a NEGATIVE gain for |panning| >
//! PanningRight, panningToMidi() leaves the MIDI range, and a plugin that
//! scales by getVolume() / DefaultVolume goes past unity.
//!
//! Text the file cannot express - the attribute absent, or not a number - is
//! the documented neutral default, not what QString::toInt() yields on failure
//! (0): volume zero is a silent note, and a note that exists must be audible.
int noteRangeValue( const QDomElement& element, const char* attribute, int fallback,
							int minimum, int maximum )
{
	bool ok = false;
	const int value = element.attribute( QLatin1String( attribute ) ).toInt( &ok );
	return std::clamp( ok ? value : fallback, minimum, maximum );
}


qint64 legacyNoteKey( const QDomElement& element )
{
	const qint64 tone = readNoteInteger( element, "tone" );
	const qint64 octave = readNoteInteger( element, "oct" );
	constexpr qint64 scale = KeysPerOctave;
	constexpr qint64 maximum = std::numeric_limits<qint64>::max();
	constexpr qint64 minimum = std::numeric_limits<qint64>::min();
	if( octave > maximum / scale ) { return maximum; }
	if( octave < minimum / scale ) { return minimum; }
	const qint64 octaveKey = octave * scale;
	if( tone > 0 && octaveKey > maximum - tone ) { return maximum; }
	if( tone < 0 && octaveKey < minimum - tone ) { return minimum; }
	return octaveKey + tone;
}

} // namespace


namespace
{

//! The float an optional document attribute spells, or `fallback` when it is
//! absent, unparseable, or non-finite. QString::toFloat reports failure with 0
//! and admits "nan"/"inf" as VALID numbers, so neither can be told apart from a
//! real value by the conversion alone - the caller has to ask, which is what
//! this does once for both MIDI-depth attributes.
float loadMidiDepthValue( const QDomElement& element, const char* attribute, float fallback )
{
	bool ok = false;
	const float value = element.attribute( QLatin1String( attribute ) ).toFloat( &ok );
	return ( ok && std::isfinite( value ) ) ? value : fallback;
}

//! The saved pre-quantise position and length, when the element carries a pair
//! that can actually be read. Both are optional: an element with no qpos has no
//! timing, which is what -1 says. Both are required together, and both must
//! parse - QString::toInt() reports a failed conversion by yielding 0, which
//! would otherwise read as "the author had this note at tick 0, one tick long"
//! and let note.restore_timing move the note there. The pair must also be a
//! note the song can hold, as loadSettings clamps the note's own pos and len:
//! a position inside the song and pos + len no longer than MaxSongLength. The
//! sum is taken in 64 bits, so checking it cannot itself overflow.
void loadUnquantisedTiming( const QDomElement& element, tick_t& pos, tick_t& length )
{
	pos = -1;
	length = -1;

	bool posOk = false;
	bool lengthOk = false;
	const int storedPos = element.attribute( "qpos" ).toInt( &posOk );
	const int storedLength = element.attribute( "qlen" ).toInt( &lengthOk );
	if( !posOk || !lengthOk || storedPos < 0 || storedLength < 1 ) { return; }
	if( storedPos >= MaxSongLength || static_cast<qint64>( storedPos ) + storedLength > MaxSongLength ) { return; }

	pos = storedPos;
	length = storedLength;
}


//! Q050-016: one stream axis as the optional attribute text
//! "tick:value,tick:value,..." in the order the points are stored (sorted by
//! tick). Empty when the axis carries no points, so the attribute is not
//! written at all.
QString streamAttributeText( const std::vector<MpeExpressionPoint>& points )
{
	QStringList parts;
	parts.reserve( static_cast<int>( points.size() ) );
	for( const MpeExpressionPoint& point : points )
	{
		parts << QStringLiteral( "%1:%2" ).arg( point.tick ).arg( point.value );
	}
	return parts.join( QLatin1Char( ',' ) );
}


//! The points an optional stream attribute spells. A token the file cannot
//! spell - no colon, text that is not a number, a point past the count cap -
//! is skipped rather than read as a point at zero: QString::toInt() reports
//! failure by yielding 0, so a malformed token would otherwise become a real
//! point at tick 0. Clamping and ordering are the setter's own job, so this
//! stays a pure parser.
std::vector<MpeExpressionPoint> parseStreamAttribute( const QString& text )
{
	std::vector<MpeExpressionPoint> points;
	const QStringList tokens = text.split( QLatin1Char( ',' ), Qt::SkipEmptyParts );
	for( const QString& token : tokens )
	{
		if( points.size() >= static_cast<std::size_t>( MpeExpressionStream::MaxPoints ) ) { break; }
		const int colon = token.indexOf( QLatin1Char( ':' ) );
		if( colon <= 0 ) { continue; }
		bool tickOk = false;
		bool valueOk = false;
		const int tick = token.left( colon ).toInt( &tickOk );
		const int value = token.mid( colon + 1 ).toInt( &valueOk );
		if( !tickOk || !valueOk ) { continue; }
		points.push_back( { static_cast<tick_t>( tick ), value } );
	}
	return points;
}

} // namespace


Note::Note( const TimePos & length, const TimePos & pos,
		int key, volume_t volume, panning_t panning,
						std::shared_ptr<DetuningHelper> detuning ) :
	// The stable id, handed out once, here, at creation (SPEC-stable-ids.md
	// 2.1). It is the number in note-<n> and it never changes while the note
	// lives, so a client that was told note-7 keeps note-7 when a sibling note
	// moves (rearrangeAllNotes re-sorts the list) or is removed.
	// loadSettings() overrides it with the file's value on a project load, and
	// a note element with no id keeps this one - which is what makes legacy
	// assignment deterministic, because MidiClip::loadSettings recreates the
	// notes in document order.
	m_id( ProjectIds::allocate() ),
	m_selected( false ),
	m_oldKey(std::clamp(key, 0, NumKeys - 1)),
	m_oldPos( pos ),
	m_oldLength( length ),
	m_isPlaying( false ),
	m_key(std::clamp(key, 0, NumKeys - 1)),
	m_volume(std::clamp(volume, MinVolume, MaxVolume)),
	m_panning(std::clamp(panning, PanningLeft, PanningRight)),
	m_length( length ),
	m_pos(pos),
	m_detuning(std::move(detuning))
{
}




Note::Note( const Note & note ) :
	SerializingObject( note ),
	// A COPY is a NEW note, so it allocates a FRESH id and does NOT inherit the
	// source's (SPEC-stable-ids.md 2.1: an id names one object). Every copy path
	// goes through here - Note::clone() is what the clipboard, the piano roll's
	// duplicate and MidiClip's copy constructor use - and two notes wearing one
	// id would make the id an ambiguous address.
	m_id( ProjectIds::allocate() ),
	m_selected( note.m_selected ),
	m_oldKey( note.m_oldKey ),
	m_oldPos( note.m_oldPos ),
	m_oldLength( note.m_oldLength ),
	m_isPlaying( note.m_isPlaying ),
	m_key( note.m_key),
	m_volume( note.m_volume ),
	m_panning( note.m_panning ),
	m_length( note.m_length ),
	m_pos( note.m_pos ),
	m_detuning(note.m_detuning),
	m_type(note.m_type),
	m_slide(note.m_slide),
	m_probability(note.m_probability),
	m_velocityJitter(note.m_velocityJitter),
	m_mpeCaptured(note.m_mpeCaptured),
	m_mpePitchCents(note.m_mpePitchCents),
	m_mpePressure(note.m_mpePressure),
	m_mpeTimbre(note.m_mpeTimbre),
	// Round 3: a counted reference to the source's snapshot (lock-free, no
	// allocation) - the audio thread copies notes into handles through here.
	m_mpeStream(MpeStreamSnapshot::acquire(note.m_mpeStream)),
	m_muted(note.m_muted),
	m_releaseVelocity(note.m_releaseVelocity),
	m_unquantisedPos(note.m_unquantisedPos),
	m_unquantisedLength(note.m_unquantisedLength),
	m_conditions(note.m_conditions)
{
}

Note& Note::operator=(const Note& note)
{
	m_selected = note.m_selected;
	m_oldKey = note.m_oldKey;
	m_oldPos = note.m_oldPos;
	m_oldLength = note.m_oldLength;
	m_isPlaying = note.m_isPlaying;
	m_key = note.m_key;
	m_volume = note.m_volume;
	m_panning = note.m_panning;
	m_length = note.m_length;
	m_pos = note.m_pos;
	m_type = note.m_type;
	m_slide = note.m_slide;
	m_probability = note.m_probability;
	m_velocityJitter = note.m_velocityJitter;
	m_detuning = note.m_detuning;
	m_mpeCaptured = note.m_mpeCaptured;
	m_mpePitchCents = note.m_mpePitchCents;
	m_mpePressure = note.m_mpePressure;
	m_mpeTimbre = note.m_mpeTimbre;
	m_muted = note.m_muted;
	m_releaseVelocity = note.m_releaseVelocity;
	m_unquantisedPos = note.m_unquantisedPos;
	m_unquantisedLength = note.m_unquantisedLength;
	m_conditions = note.m_conditions;
	if( this != &note )
	{
		publishMpeStream( MpeStreamSnapshot::acquire( note.m_mpeStream ) );
	}

	return *this;
}

void Note::setReleaseVelocity( int velocity )
{
	m_releaseVelocity = velocity < 0 ? -1 : std::min( velocity, static_cast<int>( MaxVolume ) );
}

int Note::releaseVelocityFromMidi( int midiVelocity, int midiBaseVelocity )
{
	if( midiBaseVelocity <= 0 ) { return 0; }
	// Q050-039: round-half-up. With truncation the round trip through the
	// volume scale lost a unit (an incoming 96 landed on 152 and came back as
	// 95 at the default base velocity 63); rounding makes this the exact
	// inverse of midiReleaseVelocity() below.
	const int scaled =
		( 2 * midiVelocity * DefaultVolume + midiBaseVelocity ) / ( 2 * midiBaseVelocity );
	return std::max( 0, std::min( scaled, static_cast<int>( MaxVolume ) ) );
}

int Note::midiReleaseVelocity( int midiBaseVelocity ) const
{
	if( m_releaseVelocity < 0 ) { return 0; }
	// Q050-039: round-half-up, the exact inverse of releaseVelocityFromMidi()
	// - the velocity the note-off carried is the velocity playback sends.
	return std::min( MidiMaxVelocity,
		( 2 * m_releaseVelocity * midiBaseVelocity + DefaultVolume ) / ( 2 * DefaultVolume ) );
}

void Note::rememberTiming()
{
	if( hasUnquantisedTiming() ) { return; }
	m_unquantisedPos = m_pos.getTicks();
	m_unquantisedLength = m_length.getTicks();
}

bool Note::restoreTiming()
{
	if( !hasUnquantisedTiming() ) { return false; }
	m_pos = TimePos( m_unquantisedPos );
	m_length = TimePos( m_unquantisedLength );
	forgetTiming();
	return true;
}


Note* Note::clone() const
{
	Note* newNote = new Note(*this);
	if (newNote->m_detuning != nullptr)
	{
		newNote->m_detuning = std::make_shared<DetuningHelper>(*newNote->m_detuning);
	}
	return newNote;
}




void Note::setId(int id)
{
	if (id < 0)
	{
		// A file claiming a negative id is not naming a note this build made:
		// keep the number the constructor handed out rather than putting a
		// "-1" on the wire. The load counts this as an assignment.
		return;
	}
	m_id = id;
	// Never let the counter hand this number to anything else, even if the file
	// that carried it had no (or a stale) next-id.
	ProjectIds::observe(id);
}



Note::~Note()
{
	// Off the realtime path this frees the last reference at once; inside a
	// RealtimeScope it retires it (MpeStreamSnapshot::release). A handle has
	// already retired its reference (retireMpeStreamDeferred), so this is null.
	MpeStreamSnapshot::release( m_mpeStream.load( std::memory_order_acquire ), false );
}




void Note::setLength( const TimePos & length )
{
	m_length = length;
}




void Note::setPos( const TimePos & pos )
{
	m_pos = pos;
}




void Note::setKey( const int key )
{
	const int k = std::clamp(key, 0, NumKeys - 1);
	m_key = k;
}




void Note::setVolume( volume_t volume )
{
	const volume_t v = std::clamp(volume, MinVolume, MaxVolume);
	m_volume = v;
}


void Note::setProbability( float probability )
{
	// A non-finite value is not an out-of-range one: every comparison against a
	// NaN is false, so std::clamp would hand it straight back unchanged and the
	// NaN would travel into the playback roll (NoteRandom). Fall back to the
	// documented neutral default instead - the note always plays.
	m_probability = std::isfinite( probability ) ? std::clamp( probability, 0.f, 1.f ) : 1.f;
}


void Note::setVelocityJitter( float jitter )
{
	// As above: an unparseable or non-finite value is not velocity jitter, and
	// the documented default is an untouched velocity.
	m_velocityJitter = std::isfinite( jitter ) ? std::clamp( jitter, 0.f, 1.f ) : 0.f;
}




void Note::setPanning( panning_t panning )
{
	const panning_t p = std::clamp(panning, PanningLeft, PanningRight);
	m_panning = p;
}




void Note::setMpeExpression( const MpeNoteExpression& expression )
{
	setMpePitchCents( expression.pitchCents );
	setMpePressure( expression.pressure );
	setMpeTimbre( expression.timbre );
}




void Note::setMpePitchCents( int cents )
{
	m_mpePitchCents = MpeNoteExpression::clampPitchCents( cents );
	m_mpeCaptured = true;
}




void Note::setMpePressure( int pressure )
{
	m_mpePressure = MpeNoteExpression::clamp7Bit( pressure );
	m_mpeCaptured = true;
}




void Note::setMpeTimbre( int timbre )
{
	m_mpeTimbre = MpeNoteExpression::clamp7Bit( timbre );
	m_mpeCaptured = true;
}




void Note::clearMpeExpression()
{
	m_mpeCaptured = false;
	m_mpePitchCents = 0;
	m_mpePressure = 0;
	m_mpeTimbre = 0;
}




void Note::setMpeStream( const MpeExpressionStream& stream )
{
	// The new snapshot is built here, on the editing thread (the allocation),
	// complete before it is published; the old one is never changed.
	publishMpeStream( stream.empty() ? nullptr : MpeStreamSnapshot::create( stream ) );
}




void Note::clearMpeStream()
{
	publishMpeStream( nullptr );
}




void Note::publishMpeStream( const MpeStreamSnapshot* next ) noexcept
{
	// One atomic exchange is the publication (seq_cst: its release half makes
	// the snapshot's contents visible with the pointer, and it is the swap the
	// reclamation argument in MpeStreamSnapshot.h orders against). The old
	// snapshot is released after it can no longer be loaded from this note.
	const MpeStreamSnapshot* previous = m_mpeStream.exchange( next, std::memory_order_seq_cst );
	MpeStreamSnapshot::release( previous, false );
}




void Note::retireMpeStreamDeferred() noexcept
{
	MpeStreamSnapshot::release( m_mpeStream.exchange( nullptr, std::memory_order_seq_cst ), true );
}




TimePos Note::quantized( const TimePos & m, const int qGrid )
{
	if( qGrid <= 0 )
	{
		return m;
	}
	// new-p16-141: tick positions are integers, and a float cannot represent
	// every one above 2^24 (16,777,217 became 16,777,216 with a grid of 1).
	// Snap with quotient/remainder arithmetic in 64 bits instead, and keep the
	// old rounding: the floor remainder decides the direction, the low side
	// truncates toward zero (as static_cast<int>(p) did for negative p), and
	// the high side is trunc((ticks + grid) / grid).
	const qint64 grid = qGrid;
	const qint64 ticks = m.getTicks();
	const qint64 truncQuotient = ticks / grid;
	qint64 remainder = ticks % grid;
	if( remainder < 0 ) { remainder += grid; }
	qint64 snapped = 2 * remainder < grid
		? truncQuotient * grid
		: ( ( ticks + grid ) / grid ) * grid;
	// Rounding up can pass tick_t's maximum even though every input fit;
	// saturate instead of converting an out-of-range value back to tick_t.
	snapped = std::clamp( snapped,
		static_cast<qint64>( std::numeric_limits<tick_t>::min() ),
		static_cast<qint64>( std::numeric_limits<tick_t>::max() ) );
	return TimePos( static_cast<tick_t>( snapped ) );
}




void Note::quantizeLength( const int qGrid )
{
	if( qGrid <= 0 )
	{
		return;
	}
	// new-p12-153: keep the pre-quantise timing (first-wins, like
	// NoteTransform's quantise paths) so restoreTiming() can put it back -
	// but only when the length actually moves, or an on-grid note would be
	// marked quantised and start saving qpos/qlen. The final value is the
	// snapped length, or one grid when that snapped to zero.
	TimePos snapped = quantized( length(), qGrid );
	if( snapped == 0 )
	{
		snapped = TimePos( qGrid );
	}
	if( snapped != length() )
	{
		rememberTiming();
		setLength( snapped );
	}
}




void Note::quantizePos( const int qGrid )
{
	if( qGrid <= 0 )
	{
		return;
	}
	// new-p12-153: same first-wins remember as quantizeLength, only when
	// the position actually moves.
	const TimePos snapped = quantized( pos(), qGrid );
	if( snapped != pos() )
	{
		rememberTiming();
		setPos( snapped );
	}
}




void Note::saveSettings( QDomDocument & doc, QDomElement & parent )
{
	parent.setAttribute( "key", m_key );
	parent.setAttribute( "vol", m_volume );
	parent.setAttribute( "pan", m_panning );
	parent.setAttribute( "len", m_length );
	parent.setAttribute( "pos", m_pos );
	parent.setAttribute("type", static_cast<int>(m_type));

	// The note's stable id (SPEC-stable-ids.md slice 2, the slice-1 pattern of
	// Track::saveTrack). An ATTRIBUTE on the note's own element, never a child
	// element: Note::loadSettings treats ANY child of this element as detuning
	// info (_this.hasChildNodes() -> createDetuning()), so an id child would
	// make every note grow an automation clip on load, in every project.
	//
	// NOT optional, unlike every other attribute below: it is written
	// unconditionally, "0" included, because a note's id is what makes the note
	// addressable at all - the house rule "an optional attribute is written
	// ONLY when it is not the default" exists so projects that do not use a
	// feature stay byte-identical, and an identity is not a feature that can be
	// switched off. A build without this feature ignores the attribute; this
	// build reads it back in loadSettings().
	parent.setAttribute( "id", m_id );

	// Slide (portamento) flag - only written when set, so notes (and whole
	// projects) saved before slide notes existed serialize byte-identically
	// (SPEC-slide-notes D-1: optional attribute, no DataFile version bump).
	if( m_slide )
	{
		parent.setAttribute( "slide", "1" );
	}

	// MIDI depth: note probability and velocity jitter. Written only when set,
	// exactly like "slide" above, so a note - and a whole project - that does
	// not use them serializes byte-identically to before this existed.
	if( m_probability != 1.f )
	{
		parent.setAttribute( "prob", QString::number( m_probability, 'g', 9 ) );
	}
	if( m_velocityJitter != 0.f )
	{
		parent.setAttribute( "veljit", QString::number( m_velocityJitter, 'g', 9 ) );
	}
	// 0.5.0 L07, each optional in the same way.
	if( m_muted ) { parent.setAttribute( "mute", "1" ); }
	if( m_releaseVelocity >= 0 ) { parent.setAttribute( "relvel", m_releaseVelocity ); }
	if( hasUnquantisedTiming() )
	{
		parent.setAttribute( "qpos", static_cast<int>( m_unquantisedPos ) );
		parent.setAttribute( "qlen", static_cast<int>( m_unquantisedLength ) );
	}
	m_conditions.save( parent );

	// MPE per-note expression (task #601) - likewise optional, so a note with
	// no expression serializes exactly as it did before the feature existed,
	// and an older build reads the project back with the expression absent
	// (it ignores attributes it does not know).
	if( m_mpeCaptured )
	{
		parent.setAttribute( "mpepitch", m_mpePitchCents );
		parent.setAttribute( "mpepressure", m_mpePressure );
		parent.setAttribute( "mpetimbre", m_mpeTimbre );
	}

	// Q050-016: the per-note expression event streams, three optional
	// attributes written only when their axis carries points. A note with no
	// stream - and a whole project without one - serializes exactly as before
	// this feature existed, and an older build ignores the attributes it does
	// not know. Attributes, not child elements: Note::loadSettings treats ANY
	// child of a note element as detuning, so a stream child would make every
	// expressive note grow a detuning curve on load.
	if( hasMpeStream() )
	{
		const MpeExpressionStream& stream = mpeStream();
		if( !stream.pitch().empty() )
		{
			parent.setAttribute( "mpepitchpts", streamAttributeText( stream.pitch() ) );
		}
		if( !stream.pressure().empty() )
		{
			parent.setAttribute( "mpepressurepts", streamAttributeText( stream.pressure() ) );
		}
		if( !stream.timbre().empty() )
		{
			parent.setAttribute( "mpetimbrepts", streamAttributeText( stream.timbre() ) );
		}
	}

	if( m_detuning && m_length )
	{
		m_detuning->saveSettings( doc, parent );
	}
}




void Note::loadSettings( const QDomElement & _this )
{
	const qint64 loadedKey = std::max( legacyNoteKey( _this ), readNoteInteger( _this, "key" ) );
	setKey( static_cast<int>( std::clamp( loadedKey, qint64{ 0 }, qint64{ NumKeys - 1 } ) ) );
	// Volume and panning take the same route as every other edit to the note -
	// the clamping setters - so a project cannot put a value in the members
	// that no setter would accept (see noteRangeValue above).
	setVolume( static_cast<volume_t>( noteRangeValue( _this, "vol", DefaultVolume,
		MinVolume, MaxVolume ) ) );
	setPanning( static_cast<panning_t>( noteRangeValue( _this, "pan", DefaultPanning,
		PanningLeft, PanningRight ) ) );
	const qint64 position = std::clamp( readNoteInteger( _this, "pos" ), qint64{ 0 },
		static_cast<qint64>( MaxSongLength - 1 ) );
	const qint64 maximumLength = static_cast<qint64>( MaxSongLength ) - position;
	m_length = TimePos( static_cast<tick_t>( std::clamp( readNoteInteger( _this, "len" ), qint64{ 1 }, maximumLength ) ) );
	m_pos = TimePos( static_cast<tick_t>( position ) );
	// Default m_type value is 0, which corresponds to RegularNote
	static_assert(0 == static_cast<int>(Type::Regular));
	m_type = static_cast<Type>(_this.attribute("type", "0").toInt());
	// Absent attribute means a regular note (all projects predating slide notes)
	m_slide = _this.attribute( "slide" ).toInt();

	// The note's stable id (SPEC-stable-ids.md slice 2; the slice-1 pattern of
	// Track::loadTrack). A file that carries one keeps it; a file that does not
	// - every project saved before notes had ids - leaves the number the
	// constructor already handed out, which is deterministic because
	// MidiClip::loadSettings recreates the notes in document order. Either way
	// ProjectIds::loadAssignments() counts it, and project.open reports the
	// count as `ids_assigned`, so a legacy file's one-time upgrade is stated
	// rather than silent.
	//
	// A note read out of a COPY payload - the piano roll's clipboard, a track
	// being cloned - keeps the id the constructor handed out instead (rule R4):
	// the payload's id belongs to the note that was copied, which is still
	// alive, and two live notes answering to one `note-<n>` would make the id
	// an ambiguous address. What tells the two apart is the wrapper the element
	// sits in, not the element itself - a project's notes sit under their clip
	// element, a clipboard's under <note-list> - which is what
	// ProjectIds::isDocumentElement reads. Nothing is counted for a copy: it
	// was never an assignment.
	if( ProjectIds::isDocumentElement( _this ) )
	{
		if( _this.hasAttribute( "id" ) )
		{
			bool ok = false;
			const int stored = _this.attribute( "id" ).toInt( &ok );
			if( ok && stored >= 0 ) { setId( stored ); }
			else { ProjectIds::noteLoadAssignment( id() ); }
		}
		else
		{
			ProjectIds::noteLoadAssignment( id() );
		}
	}

	// Absent attributes mean the neutral MIDI-depth values: the note always
	// plays and its velocity is untouched, which is what every project saved
	// before this existed expects. An attribute the file CANNOT express - text
	// that is not a number at all, or a non-finite spelling such as "nan" - is
	// treated as absent rather than as zero: toFloat() reports failure and
	// yields 0, and std::clamp leaves a NaN a NaN, either of which would make
	// the note permanently silent or carry a NaN into the playback roll.
	// Out-of-range but FINITE text still clamps, as before.
	setProbability( loadMidiDepthValue( _this, "prob", 1.f ) );
	setVelocityJitter( loadMidiDepthValue( _this, "veljit", 0.f ) );
	m_muted = _this.attribute( "mute" ).toInt() != 0;
	setReleaseVelocity( _this.attribute( "relvel", "-1" ).toInt() );
	// The pre-quantise timing note.restore_timing puts back is OPTIONAL, and both
	// halves of it are required. A qpos the file cannot spell - or a qlen it
	// cannot spell - is not a timing to restore: QString::toInt() reports
	// failure by yielding 0, so <note qpos="bad"> used to load as "this note was
	// moved to tick 0" and note.restore_timing faithfully moved it there.
	loadUnquantisedTiming( _this, m_unquantisedPos, m_unquantisedLength );
	m_conditions.load( _this );

	// MPE per-note expression (task #601): an old project has none of these, and
	// then the note carries no expression at all. Presence of any one attribute
	// means expression was captured (even an all-zero capture, which is exactly
	// why the presence of the attributes, not their values, is the flag).
	m_mpeCaptured = _this.hasAttribute( "mpepitch" )
		|| _this.hasAttribute( "mpepressure" )
		|| _this.hasAttribute( "mpetimbre" );
	if( m_mpeCaptured )
	{
		m_mpePitchCents = MpeNoteExpression::clampPitchCents( _this.attribute( "mpepitch" ).toInt() );
		m_mpePressure = MpeNoteExpression::clamp7Bit( _this.attribute( "mpepressure" ).toInt() );
		m_mpeTimbre = MpeNoteExpression::clamp7Bit( _this.attribute( "mpetimbre" ).toInt() );
	}

	// Q050-016: the per-note expression streams, optional like the scalar
	// attributes above. A file with none leaves the note with no stream (the
	// default), and each axis's points are clamped and re-sorted by the setter
	// so a hostile file cannot carry an out-of-range value or unsorted points
	// into playback.
	// Round 3: the axes are parsed into a local value and published once, so
	// the note never exposes a half-built stream.
	MpeExpressionStream stream;
	if( _this.hasAttribute( "mpepitchpts" ) )
	{
		stream.setPitch( parseStreamAttribute( _this.attribute( "mpepitchpts" ) ) );
	}
	if( _this.hasAttribute( "mpepressurepts" ) )
	{
		stream.setPressure( parseStreamAttribute( _this.attribute( "mpepressurepts" ) ) );
	}
	if( _this.hasAttribute( "mpetimbrepts" ) )
	{
		stream.setTimbre( parseStreamAttribute( _this.attribute( "mpetimbrepts" ) ) );
	}
	// An attribute that parsed to no points (empty text, or all tokens
	// malformed) leaves the stream empty: setMpeStream() then clears, so
	// hasMpeStream() is false and a re-save writes no attribute.
	setMpeStream( stream );

	if( _this.hasChildNodes() )
	{
		createDetuning();
		m_detuning->loadSettings( _this );
	}
	else
	{
		// Reset on absence, like every attribute above: an element with no
		// detuning child describes a note without a pitch curve, so loading it
		// into a note that has one must drop the curve. Without this line the
		// old curve stayed attached and a restored note disagreed with its
		// element (Note::restoreState() is the note's own state load).
		clearDetuning();
	}
}


AutomationClip* Note::parameterCurve(ParameterType paramType)
{
	switch (paramType)
	{
	// TODO: In the future, more per-note parameters which can be automated are planned. Perhaps velocity, panning, and/or some other plugin-specific parameter.
	case ParameterType::Detuning:
		if (detuning() != nullptr)
		{
			return detuning()->automationClip();
		}
	default:
		return nullptr;
	}
}


void Note::createDetuning()
{
	if( m_detuning == nullptr )
	{
		m_detuning = std::make_shared<DetuningHelper>();
		(void) m_detuning->automationClip();
		m_detuning->setRange( -MaxDetuning, MaxDetuning, 0.5f );
		m_detuning->automationClip()->setProgressionType( AutomationClip::ProgressionType::Linear );
	}
}


namespace
{

//! Put one point of @a curve at @a tick: @a inValue at it, @a outValue at the end of the segment that
//! starts there. A cut's own point and a carried-over one are both put this way, then shaped.
void putCurvePoint( AutomationClip* curve, int tick, float inValue, float outValue )
{
	curve->putValues( TimePos( tick ), inValue, outValue, false );
}

//! The point of @a map at @a tick, or nullptr.
const AutomationNode* pointOf( const AutomationClip::timeMap& map, int tick )
{
	const auto it = map.constFind( tick );
	return it == map.constEnd() ? nullptr : &it.value();
}

//! Give the point at @a tick of @a curve @a node's own shape: its curve, bend, tangents and locked flag.
void copyPointShape( AutomationClip* curve, int tick, const AutomationNode& node )
{
	auto it = curve->getTimeMap().find( tick );
	if( it == curve->getTimeMap().end() ) { return; }
	it.value().setInTangent( node.getInTangent() );
	it.value().setOutTangent( node.getOutTangent() );
	it.value().setLockedTangents( node.lockedTangents() );
	it.value().setCurve( node.curve(), node.bend() );
}

/*! The tangent that reproduces @a slope (curve units per tick). A stored tangent is the segment's slope
 *  per tick OVER the clip's tension (valueAt(): m1 = outTangent * span * tension), so it does not change
 *  when a segment's span does - which is what lets a truncated cubic keep its shape. A zero tension takes
 *  every tangent out of the spline, so there the slope cannot be carried and 0 is the honest tangent. */
float tangentFor( float slope, float tension )
{
	return tension == 0.f ? 0.f : slope / tension;
}

/*! What a cut needs to know about the curve it cuts, read ONCE, before either half is touched. The points
 *  are a copy, so trimming the note's own curve cannot move what the other half is built from. */
struct CutPlan
{
	AutomationClip::timeMap map;
	tick_t tick = 0;
	float tension = 1.f;
	AutomationClip::ProgressionType progression = AutomationClip::ProgressionType::Linear;
	//! What the curve reads at the cut, and the rate it is climbing there (the half that starts there).
	AutomationClip::CurveSample opening;
	//! The same reading from the left: the value the segment ENDING at the cut reaches, and its rate.
	AutomationClip::CurveSample closing;
	//! The last point at or before the cut (-1: none), and the first one after it (-1: none).
	int segmentTick = -1;
	int afterTick = -1;
	//! Only when the cut falls strictly INSIDE a segment whose shape a shorter piece cannot reproduce (see
	//! shapeIsCarried): the value the curve read at every tick between segmentTick and afterTick, exclusive,
	//! taken before either half is touched (index: tick - segmentTick - 1). Empty: the shape is carried.
	std::vector<float> baked;
};

//! Can the segment that starts at the plan's segmentTick keep its shape when a cut shortens it? A Hermite
//! piece does (its tangents are a slope per tick over the tension: a cubic restricted to a sub-interval is
//! the cubic through the value and slope at its ends) and so does any Hold or Linear one. A Bend segment
//! with a bend, and a cubic one whose tension is 0 (no tangent reaches the spline, so the slope at the cut
//! has nowhere to live), are re-shaped by being shortened - those are baked instead.
bool shapeIsCarried( const CutPlan& plan )
{
	const AutomationNode* node = pointOf( plan.map, plan.segmentTick );
	if( node == nullptr ) { return true; }
	using Curve = AutomationNode::Curve;
	if( node->curve() == Curve::Bend ) { return node->bend() == 0.f; }
	const bool cubic = node->curve() == Curve::Smooth
		|| ( node->curve() == Curve::Clip && plan.progression == AutomationClip::ProgressionType::CubicHermite );
	return !cubic || plan.tension != 0.f;
}

//! Record what @a source reads at every tick the cut separates, when the segment it falls in has to be baked.
void recordBakedSegment( const AutomationClip* source, CutPlan& plan )
{
	const bool inside = plan.segmentTick >= 0 && plan.segmentTick < plan.tick && plan.afterTick > plan.tick;
	if( !inside || shapeIsCarried( plan ) ) { return; }
	for( int tick = plan.segmentTick + 1; tick < plan.afterTick; ++tick )
	{
		plan.baked.push_back( source->valueAt( TimePos( tick ) ) );
	}
}

//! The baked value at @a tick (a tick of the ORIGINAL curve, strictly inside the cut segment).
float bakedAt( const CutPlan& plan, int tick )
{
	return plan.baked[static_cast<std::size_t>( tick - plan.segmentTick - 1 )];
}

//! One in==out Linear-bound point per tick of the cut segment that falls in [@a from, @a to] of the
//! ORIGINAL curve, @a shift ticks earlier on @a curve (the right half moves back by the cut, the left none).
void putBakedPoints( AutomationClip* curve, const CutPlan& plan, int from, int to, int shift )
{
	for( int tick = from; tick <= to; ++tick )
	{
		putCurvePoint( curve, tick - shift, bakedAt( plan, tick ), bakedAt( plan, tick ) );
	}
}

CutPlan planCut( AutomationClip* source, tick_t cutTick )
{
	CutPlan plan;
	plan.map = source->getTimeMap();
	plan.tick = cutTick;
	plan.tension = source->getTension();
	plan.progression = source->progressionType();
	plan.opening = source->sampleAt( TimePos( cutTick ) );
	plan.closing = source->sampleBefore( TimePos( cutTick ) );
	const auto after = plan.map.upperBound( cutTick );
	plan.segmentTick = after == plan.map.begin() ? -1 : POS( std::prev( after ) );
	plan.afterTick = after == plan.map.end() ? -1 : POS( after );
	recordBakedSegment( source, plan );
	return plan;
}

/*! The half that starts at the cut. A curve point is a tick from ITS OWN note's start, so its points move
 *  back to the new start and a point is put at tick 0 carrying the value the curve has at the cut - with
 *  the shape of the segment the cut fell in, and the rate the curve was climbing at, so a Hold segment
 *  still holds and a Hermite or Bend one keeps the shape it was cut through.
 *
 *  Two cuts add no such point, because the curve there has not begun or has already ended: past the last
 *  point the half opens on the value the curve holds, and before the FIRST point it opens with no point
 *  at all - holding the initial value every curve holds before its first point (AutomationClip::valueAt)
 *  rather than ramping up to the shifted one. */
void buildRightCurve( AutomationClip* target, const CutPlan& plan )
{
	target->setProgressionType( plan.progression );
	target->setTension( QString::number( plan.tension, 'g', 9 ) );
	const AutomationNode* atCut = pointOf( plan.map, plan.tick );
	const bool startsLater = plan.segmentTick < 0 && plan.afterTick >= 0;
	if( atCut != nullptr ) { putCurvePoint( target, 0, atCut->getInValue(), atCut->getOutValue() ); }
	else if( plan.segmentTick >= 0 ) { putCurvePoint( target, 0, plan.opening.value, plan.opening.value ); }
	else if( startsLater ) { target->removeNode( TimePos( 0 ) ); }  // the seed addObject() put, not a point of the curve
	else { putCurvePoint( target, 0, plan.closing.value, plan.closing.value ); }
	if( !plan.baked.empty() ) { putBakedPoints( target, plan, plan.tick + 1, plan.afterTick - 1, plan.tick ); }
	for( auto it = plan.map.constBegin(); it != plan.map.constEnd(); ++it )
	{
		if( POS( it ) > plan.tick ) { putCurvePoint( target, POS( it ) - plan.tick, INVAL( it ), OUTVAL( it ) ); }
	}
}

/*! The cut's own point at tick 0 of the right half (no point of the original to copy): a baked segment
 *  runs Linear to the next baked point; any other takes the curve of the segment it was cut out of, and the
 *  rate the curve was climbing there as its tangent. */
void shapeOpeningPoint( AutomationNode& node, const CutPlan& plan )
{
	if( !plan.baked.empty() ) { node.setCurve( AutomationNode::Curve::Linear ); return; }
	if( const AutomationNode* segment = pointOf( plan.map, plan.segmentTick ) )
	{
		node.setCurve( segment->curve(), segment->bend() );
	}
	const float slope = tangentFor( plan.opening.slope, plan.tension );
	node.setInTangent( slope );
	node.setOutTangent( slope );
}

/*! Every point of the right half keeps the shape it had: a carried-over point its own curve, bend, tangents
 *  and locked flag; the cut's own point (tick 0) the shape shapeOpeningPoint() gives it. A point that is
 *  neither is a baked one, and a baked point is a straight line to the next. */
void shapeCutCurve( AutomationClip* curve, const CutPlan& plan )
{
	AutomationClip::timeMap& map = curve->getTimeMap();
	for( auto it = map.begin(); it != map.end(); ++it )
	{
		const AutomationNode* from = pointOf( plan.map, POS( it ) + plan.tick );
		if( from != nullptr ) { copyPointShape( curve, POS( it ), *from ); }
		else if( POS( it ) != 0 ) { it.value().setCurve( AutomationNode::Curve::Linear ); }
		else { shapeOpeningPoint( it.value(), plan ); }
	}
}

//! Drop every point of @a left at or after the cut; whether any went.
bool dropPointsFromCut( AutomationClip* left, const CutPlan& plan )
{
	AutomationClip::timeMap& map = left->getTimeMap();
	bool dropped = false;
	while( !map.isEmpty() && POS( std::prev( map.constEnd() ) ) >= plan.tick )
	{
		left->removeNode( TimePos( POS( std::prev( map.constEnd() ) ) ) );
		dropped = true;
	}
	return dropped;
}

/*! Removing and adding points regenerates their neighbours' tangents, so each kept point takes its own shape
 *  back from the source (a baked one - no point of the source - is a straight line to the next). Returns the
 *  last of the source's points before the cut, the segment that ended on it. */
const AutomationNode* restoreKeptShapes( AutomationClip* left, const CutPlan& plan )
{
	const AutomationNode* segment = nullptr;
	AutomationClip::timeMap& map = left->getTimeMap();
	for( auto it = map.begin(); it != map.end(); ++it )
	{
		if( POS( it ) >= plan.tick ) { continue; }
		const AutomationNode* from = pointOf( plan.map, POS( it ) );
		if( from == nullptr ) { it.value().setCurve( AutomationNode::Curve::Linear ); continue; }
		segment = from;
		copyPointShape( left, POS( it ), *from );
	}
	return segment;
}

//! The pinning point at the cut takes the shape of the segment that ended on it (@a segment): its curve and
//! the rate it was climbing at. A baked segment is Linear from its start to the cut instead.
void shapeClosingPoint( AutomationClip* left, const CutPlan& plan, const AutomationNode* segment )
{
	AutomationClip::timeMap& map = left->getTimeMap();
	auto closing = map.find( plan.tick );
	if( segment == nullptr || closing == map.end() ) { return; }
	if( !plan.baked.empty() )
	{
		closing.value().setCurve( AutomationNode::Curve::Linear );
		map.find( plan.segmentTick ).value().setCurve( AutomationNode::Curve::Linear );
		return;
	}
	closing.value().setCurve( segment->curve(), segment->bend() );
	const float slope = tangentFor( plan.closing.slope, plan.tension );
	closing.value().setInTangent( slope );
	closing.value().setOutTangent( slope );
}

/*! The half that ends at the cut: its points at or after the cut are dropped, and when the segment that
 *  ran past the cut was not simply held, a point at the cut pins the value it had reached and carries the
 *  rate it was climbing at, so the last segment keeps the shape it had (a baked one - see shapeIsCarried -
 *  gets a point per tick instead). A curve whose points all lie before the cut is not touched at all, and
 *  one that begins at or after it ends up with no points - both are exactly what the whole note played over
 *  that span. */
void trimLeftCurve( AutomationClip* left, const CutPlan& plan )
{
	if( !dropPointsFromCut( left, plan ) || left->getTimeMap().isEmpty() ) { return; }
	if( !plan.baked.empty() ) { putBakedPoints( left, plan, plan.segmentTick + 1, plan.tick - 1, 0 ); }
	putCurvePoint( left, plan.tick, plan.closing.value, plan.closing.value );
	shapeClosingPoint( left, plan, restoreKeptShapes( left, plan ) );
}

} // namespace


void Note::splitDetuning( tick_t cutTick, Note& right )
{
	if( m_detuning == nullptr || !m_detuning->hasAutomation() || cutTick <= 0 ) { return; }

	// Read the curve before anything changes; both halves are built from this one reading.
	const CutPlan plan = planCut( m_detuning->automationClip(), cutTick );

	right.clearDetuning();
	right.createDetuning();
	buildRightCurve( right.detuning()->automationClip(), plan );
	shapeCutCurve( right.detuning()->automationClip(), plan );

	// The left half keeps the points before the cut. A copy of a note may share its curve, so it edits a
	// private copy rather than the curve of whoever it was copied from.
	m_detuning = std::make_shared<DetuningHelper>( *m_detuning );
	trimLeftCurve( m_detuning->automationClip(), plan );
}




bool Note::hasDetuningInfo() const
{
	return m_detuning && m_detuning->hasAutomation();
}



bool Note::withinRange(int tickStart, int tickEnd) const
{
	return pos().getTicks() >= tickStart && pos().getTicks() <= tickEnd
		&& length().getTicks() != 0;
}




/*! \brief Get the start/end/bottom/top positions of notes in a vector
 *
 *  Returns no value if there are no notes
 */
std::optional<NoteBounds> boundsForNotes(const NoteVector& notes)
{
	if (notes.empty()) { return std::nullopt; }

	TimePos start = notes.front()->pos();
	TimePos end = start;
	int lower = notes.front()->key();
	int upper = lower;

	for (const Note* note: notes)
	{
		// TODO should we assume that NoteVector is always sorted correctly,
		// so first() always has the lowest time position?
		start = std::min(start, note->pos());
		end = std::max(end, note->endPos());
		lower = std::min(lower, note->key());
		upper = std::max(upper, note->key());
	}

	return NoteBounds{start, end, lower, upper};
}


} // namespace lmms
