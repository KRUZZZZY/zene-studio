/*
 * SessionModelPrivate.h - internal serialisation helpers (Session View)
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


#ifndef LMMS_SESSION_MODEL_PRIVATE_H
#define LMMS_SESSION_MODEL_PRIVATE_H

#include <QDomDocument>
#include <QDomElement>
#include <QString>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <vector>

#include "SessionModel.h"

namespace lmms
{

//! Internal helpers shared by SessionModel.cpp and SessionClip.cpp. Not part
//! of the public API.
namespace sessionSerialization
{

//! Shortest decimal that round-trips `value` exactly: readable in the XML
//! ("0.6", "-3.25", "174") but never lossy - a value that needs more digits
//! falls back to 'g' with 17 significant digits, which round-trips every
//! IEEE-754 double through QString::toDouble().
inline QString doubleToAttribute( double value )
{
	const QString shortForm = QString::number( value );
	bool ok = false;
	const double parsed = shortForm.toDouble( &ok );
	if( ok && parsed == value )
	{
		return shortForm;
	}
	return QString::number( value, 'g', 17 );
}

inline double doubleAttribute( const QDomElement& element, const QString& name, double defaultValue )
{
	bool ok = false;
	const double value = element.attribute( name ).toDouble( &ok );
	return ok && std::isfinite( value ) ? value : defaultValue;
}

//! Per-field numeric policy for triggerable doubles. Non-finite or out-of-range
//! values never enter the model: chance clamps to [0,1] (Follow Action chance
//! 0..1), all others fall back to defaultValue, gain clamps to [-60,24] dB
//! (ClipEdits Min/MaxGainPointDb), tempo/warpBpm aborts to default when outside
//! (0,4096] BPM. timeBars defaults non-finite values and clamps negatives to 0.
inline double clampedChanceAttribute( const QDomElement& element, const QString& name, double defaultValue )
{
	bool ok = false;
	const double value = element.attribute( name ).toDouble( &ok );
	if( !ok || !std::isfinite( value ) ) { return defaultValue; }
	return std::clamp( value, 0.0, 1.0 );
}

inline double gainDbAttribute( const QDomElement& element, const QString& name, double defaultValue )
{
	bool ok = false;
	const double value = element.attribute( name ).toDouble( &ok );
	if( !ok || !std::isfinite( value ) ) { return defaultValue; }
	return std::clamp( value, -60.0, 24.0 );
}

inline double bpmAttribute( const QDomElement& element, const QString& name, double defaultValue )
{
	bool ok = false;
	const double value = element.attribute( name ).toDouble( &ok );
	if( !ok || !std::isfinite( value ) || value <= 0.0 || value > 4096.0 ) { return defaultValue; }
	return value;
}

//! A whole-number attribute, read STRICTLY. False when the attribute is
//! absent or does not hold a number at all - QString::toInt() answers 0 for a
//! nonnumeric text AND for an overflow, and 0 is a VALID index: an unchecked
//! read of a damaged attribute does not fail loudly, it silently addresses the
//! first scene, the first track or the first cell. The reader of an index must
//! therefore go through this helper and REFUSE the malformed value instead of
//! taking the 0 that toInt() hands back.
inline bool intAttribute( const QDomElement& element, const QString& name, int& value )
{
	if( !element.hasAttribute( name ) ) { return false; }
	bool ok = false;
	const int parsed = element.attribute( name ).toInt( &ok );
	if( !ok ) { return false; }
	value = parsed;
	return true;
}

//! A 0/1 attribute, read STRICTLY: the given default when the attribute is
//! absent or does not hold a number (the same discipline doubleAttribute
//! applies to a floating-point attribute).
inline bool boolAttribute( const QDomElement& element, const QString& name, bool defaultValue )
{
	if( !element.hasAttribute( name ) ) { return defaultValue; }
	bool ok = false;
	const int parsed = element.attribute( name ).toInt( &ok );
	return ok ? parsed != 0 : defaultValue;
}

//! True only for a version of a legacy <session> block this build can
//! interpret: 1..SessionModel::CurrentVersion. An ABSENT attribute is the
//! feature's first version ("1"), the reader's documented default; a value that
//! is not a number, 0 or a negative one is not a version this build knows -
//! QString::toInt() answers 0 for a text it cannot convert, so an unchecked
//! read ran a malformed block through the version 1 loader, which accepted it
//! and rewrote it in the current format, dropping the children it did not
//! understand. Such a block is ignored and kept verbatim, like one from a newer
//! build.
inline bool sessionVersionIsReadable( const QDomElement& element )
{
	bool ok = false;
	const int version = element.attribute( QStringLiteral( "version" ), QStringLiteral( "1" ) ).toInt( &ok );
	return ok && version >= 1 && version <= SessionModel::CurrentVersion;
}

inline LaunchMode launchModeFromInt( int value )
{
	if( value < static_cast<int>( LaunchMode::Trigger )
		|| value > static_cast<int>( LaunchMode::Repeat ) )
	{
		return LaunchMode::Trigger;
	}
	return static_cast<LaunchMode>( value );
}

inline LaunchQuantisation launchQuantisationFromInt( int value, bool allowGlobal )
{
	// EVERY grid the enum names, listed rather than switched on: the sub-bar
	// values and EightBars carry their own enumerators (include/SessionModel.h),
	// and a switch that stopped at FourBars sent all of them to the fallback -
	// a 1/16 cell came back as Global, and a global EightBars came back as Bar.
	// A value that is not a grid at all still falls back rather than producing
	// an enum no switch downstream has a case for.
	static constexpr LaunchQuantisation Grids[] = {
		LaunchQuantisation::None,
		LaunchQuantisation::Bar,
		LaunchQuantisation::TwoBars,
		LaunchQuantisation::FourBars,
		LaunchQuantisation::Sixteenth,
		LaunchQuantisation::Eighth,
		LaunchQuantisation::Quarter,
		LaunchQuantisation::Half,
		LaunchQuantisation::EightBars,
	};
	for( const LaunchQuantisation grid : Grids )
	{
		if( static_cast<int>( grid ) == value ) { return grid; }
	}
	return allowGlobal ? LaunchQuantisation::Global : LaunchQuantisation::Bar;
}

inline FollowAction::Type followActionTypeFromInt( int value )
{
	if( value < static_cast<int>( FollowAction::Type::NoAction )
		|| value > static_cast<int>( FollowAction::Type::Jump ) )
	{
		return FollowAction::Type::NoAction;
	}
	return static_cast<FollowAction::Type>( value );
}

inline QString elementToString( const QDomElement& element )
{
	QString out;
	QTextStream stream( &out );
	element.save( stream, 2 );
	stream.flush();
	return out;
}

//! Grid clamp bounds for a section read from a file, so a malformed or
//! hostile project cannot make the loader allocate an unbounded grid.
//! Moved here from SessionModel.cpp's anonymous namespace so the <z:scenes>
//! claim helpers below (ARCH-4 S8) can share them; only SessionModel.cpp
//! and SessionClip.cpp include this header, so the constants stay TU-private.
constexpr int MaxTracks = 256;
constexpr int MaxScenes = 512;

//! ARCH-4 S8 claim-shape check for a top-level <z:scenes> section: the
//! version this build writes and both dimension attributes, each within the
//! grid clamp (the unsigned compare also rejects negatives). Anything else
//! declines, and Song::restoreNamedSection's walk preserves the element
//! verbatim as unclaimed instead of half-loading it.
inline bool scenesSectionDims( const QDomElement& section, int& tracks, int& scenes )
{
	// v2 (R5.2) is v1 plus scene Follow Action chains; this build reads both.
	const QString version = section.attribute( QStringLiteral( "v" ) );
	if( ( version != QLatin1String( "1" ) && version != QLatin1String( "2" ) )
		|| !section.hasAttribute( QStringLiteral( "tracks" ) )
		|| !section.hasAttribute( QStringLiteral( "scenes" ) ) )
	{
		return false;
	}
	bool ok = false;
	tracks = section.attribute( QStringLiteral( "tracks" ) ).toInt( &ok );
	if( !ok || static_cast<unsigned>( tracks ) > static_cast<unsigned>( MaxTracks ) )
	{
		return false;
	}
	scenes = section.attribute( QStringLiteral( "scenes" ) ).toInt( &ok );
	if( !ok || static_cast<unsigned>( scenes ) > static_cast<unsigned>( MaxScenes ) )
	{
		return false;
	}
	return true;
}

//! R5.2: "2" when any scene carries a Follow Action chain, else "1" (the v1 bytes).
inline QString scenesSectionVersion( const std::vector<Scene>& scenes )
{
	for( const Scene& scene : scenes )
	{
		if( !scene.followActions().empty() ) { return QStringLiteral( "2" ); }
	}
	return QStringLiteral( "1" );
}

//! A <z:scene> row: the index attribute this build writes, in range, then
//! Scene's own restoreState at the legacy reader's depth (upconverter
//! parity - the attribute vocabulary never moved). A duplicate index
//! declines the whole section (new-p10-385).
inline bool applySceneRow( const QDomElement& row, std::vector<Scene>& scenes )
{
	int index = -1;
	if( !intAttribute( row, QStringLiteral( "index" ), index ) ) { return false; }
	if( static_cast<unsigned>( index ) >= scenes.size() ) { return false; }
	return true;
}

//! A <z:cell>: the two coordinates of the unchanged `track * scenes + scene`
//! addressing rule (SPEC-ARCH-4 1.1), in range, then ClipSlot's own
//! restoreState at the legacy reader's depth. A missing or out-of-grid
//! coordinate declines the whole section.
inline bool applySceneCell( const QDomElement& cell, std::vector<ClipSlot>& slotList,
	int tracks, int scenes )
{
	// NOTE: the parameter is slotList, never `slots` - Qt defines slots as a
	// macro (Q_SLOTS) in every TU that pulls in qobjectdefs, and the macro
	// would eat the identifier here (cost one compile cycle in S8).
	if( !cell.hasAttribute( QStringLiteral( "track" ) )
		|| !cell.hasAttribute( QStringLiteral( "scene" ) ) ) { return false; }
	int track = -1;
	if( !intAttribute( cell, QStringLiteral( "track" ), track ) ) { return false; }
	if( static_cast<unsigned>( track ) >= static_cast<unsigned>( tracks ) ) { return false; }
	int scene = -1;
	if( !intAttribute( cell, QStringLiteral( "scene" ), scene ) ) { return false; }
	if( static_cast<unsigned>( scene ) >= static_cast<unsigned>( scenes ) ) { return false; }
	slotList[static_cast<std::size_t>( track ) * static_cast<std::size_t>( scenes )
		+ static_cast<std::size_t>( scene )].restoreState( cell );
	return true;
}

//! Duplicate check for a <z:cell> before any restore: in-range and not yet
//! seen in this section. A duplicate declines the whole section (new-p10-385).
inline bool cellIsFresh( const QDomElement& cell, int tracks, int scenes,
	std::vector<bool>& seenCells )
{
	int track = -1;
	if( !intAttribute( cell, QStringLiteral( "track" ), track ) ) { return false; }
	if( static_cast<unsigned>( track ) >= static_cast<unsigned>( tracks ) ) { return false; }
	int scene = -1;
	if( !intAttribute( cell, QStringLiteral( "scene" ), scene ) ) { return false; }
	if( static_cast<unsigned>( scene ) >= static_cast<unsigned>( scenes ) ) { return false; }
	const std::size_t slot = static_cast<std::size_t>( track )
		* static_cast<std::size_t>( scenes ) + static_cast<std::size_t>( scene );
	if( seenCells[slot] ) { return false; }
	seenCells[slot] = true;
	return true;
}

} // namespace sessionSerialization

} // namespace lmms

#endif // LMMS_SESSION_MODEL_PRIVATE_H
