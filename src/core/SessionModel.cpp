/*
 * SessionModel.cpp - Session View data layer (clip slots, scenes)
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


#include "SessionModelPrivate.h"

#include <algorithm>
#include <array>

#include <QDomDocument>
#include <QDomElement>
#include <QString>
#include <QStringList>
#include <QStringView>

#include "DocumentIndex.h"

namespace lmms
{

namespace
{
using namespace sessionSerialization;

// MaxTracks/MaxScenes moved to SessionModelPrivate.h with the <z:scenes>
// claim helpers (ARCH-4 S8) - one spelling, still TU-private through this
// header's include.

//! Reads the launch quantisation a <session> or <z:scenes> element persists. A
//! value that does not parse as an integer is not a grid, so it takes the
//! default, the fallback launchQuantisationFromInt() gives any non-grid integer.
//! QString::toInt() reports a failed conversion as 0, which is the None grid,
//! so the failure must not reach that function as 0.
LaunchQuantisation restoreGlobalLaunchQuantisation( const QDomElement& element )
{
	bool ok = false;
	const int value = element.attribute( QStringLiteral( "launchquantisation" ),
		QString::number( static_cast<int>( SessionModel::DefaultLaunchQuantisation ) ) ).toInt( &ok );
	return ok ? launchQuantisationFromInt( value, false ) : SessionModel::DefaultLaunchQuantisation;
}


//! Reads the grid size a <session> block declares. An attribute that does not parse, or is over its clamp, refuses the block.
bool restoreGridSize( const QDomElement& element, int& tracks, int& scenes )
{
	bool ok = false;
	tracks = element.attribute( QStringLiteral( "tracks" ),
		QStringLiteral( "0" ) ).toInt( &ok );
	if( !ok || static_cast<unsigned>( tracks ) > static_cast<unsigned>( MaxTracks ) )
	{
		return false;
	}
	scenes = element.attribute( QStringLiteral( "scenes" ),
		QStringLiteral( "0" ) ).toInt( &ok );
	if( !ok || static_cast<unsigned>( scenes ) > static_cast<unsigned>( MaxScenes ) )
	{
		return false;
	}
	return true;
}


//! Restores every <scene> child of a <session> block. A row whose index is
//! not a number is REFUSED like an out-of-grid one: QString::toInt() answers
//! 0 for a value it cannot convert, and 0 is a valid row - so an unreadable
//! index would have put the row's data on the FIRST scene.
bool restoreScenes( const QDomElement& scenesElement, std::vector<Scene>& scenes )
{
	for( QDomElement sceneElement = scenesElement.firstChildElement( QStringLiteral( "scene" ) );
		!sceneElement.isNull();
		sceneElement = sceneElement.nextSiblingElement( QStringLiteral( "scene" ) ) )
	{
		int index = -1;
		if( !intAttribute( sceneElement, QStringLiteral( "index" ), index ) ) { return false; }
		if( index < 0 || index >= static_cast<int>( scenes.size() ) ) { return false; }
		scenes[static_cast<std::size_t>( index )].restoreState( sceneElement );
	}
	return true;
}


//! 0.5.0 WF-064: the sub-scenes as a <subscenes> child of the <session> block - only when there is one, so a block
//! without sub-scenes keeps its bytes.
void saveSubScenes( QDomDocument& doc, QDomElement& session, const std::vector<SubScene>& subScenes )
{
	if( subScenes.empty() ) { return; }
	QDomElement list = doc.createElement( QStringLiteral( "subscenes" ) );
	session.appendChild( list );
	for( const SubScene& subScene : subScenes )
	{
		QDomElement element = doc.createElement( QStringLiteral( "subscene" ) );
		subScene.saveState( element );
		list.appendChild( element );
	}
}


//! Reads the <subscenes> child back; one that does not parse is left out rather than half-read. A list with more
//! valid rows than SubScene::MaxCount is refused as a whole (false): the first MaxCount alone would save a shorter list.
bool restoreSubScenes( const QDomElement& session, std::vector<SubScene>& subScenes )
{
	const QDomElement list = session.firstChildElement( QStringLiteral( "subscenes" ) );
	for( QDomElement element = list.firstChildElement( QStringLiteral( "subscene" ) );
		!element.isNull();
		element = element.nextSiblingElement( QStringLiteral( "subscene" ) ) )
	{
		SubScene subScene;
		if( !subScene.restoreState( element ) ) { continue; }
		if( static_cast<int>( subScenes.size() ) >= SubScene::MaxCount ) { return false; }
		subScenes.push_back( std::move( subScene ) );
	}
	return true;
}


//! Restores every <clip> child of a <session> block. Slots pointing outside
//! the grid are dropped (the block is malformed or truncated), and so are
//! coordinates that are not numbers at all: QString::toInt() answers 0 for a
//! value it cannot convert, and 0 is a valid track and a valid scene - an
//! unreadable coordinate would have restored the clip over the FIRST cell.
bool restoreClips( const QDomElement& clipsElement, SessionModel& model )
{
	for( QDomElement clipElement = clipsElement.firstChildElement( QStringLiteral( "clip" ) );
		!clipElement.isNull();
		clipElement = clipElement.nextSiblingElement( QStringLiteral( "clip" ) ) )
	{
		int track = -1;
		if( !intAttribute( clipElement, QStringLiteral( "track" ), track ) ) { return false; }
		int scene = -1;
		if( !intAttribute( clipElement, QStringLiteral( "scene" ), scene ) ) { return false; }
		if( track < 0 || track >= model.trackCount() || scene < 0 || scene >= model.sceneCount() )
		{
			return false;
		}
		model.slot( track, scene ).restoreState( clipElement );
	}
	return true;
}
}


// ---------------------------------------------------------------------------
// SubScene (0.5.0 WF-064)
// ---------------------------------------------------------------------------

std::vector<int> SubScene::normalised( std::vector<int> columns )
{
	columns.erase( std::remove_if( columns.begin(), columns.end(), []( int column ) { return column < 0; } ), columns.end() );
	std::sort( columns.begin(), columns.end() );
	columns.erase( std::unique( columns.begin(), columns.end() ), columns.end() );
	return columns;
}


void SubScene::saveState( QDomElement& element ) const
{
	QStringList columns;
	for( const int track : tracks ) { columns << QString::number( track ); }
	element.setAttribute( QStringLiteral( "name" ), name );
	element.setAttribute( QStringLiteral( "scene" ), scene );
	element.setAttribute( QStringLiteral( "tracks" ), columns.join( QLatin1Char( ',' ) ) );
}


//! new-p10-389: the `tracks` attribute as the columns it names, each once, in the order they appear - walked in
//! place, so the answer is at most MaxTracks entries whatever the attribute's length. It used to be split() into a
//! QString per name and pushed as a vector entry per name before normalised() dropped the repeats, so an attribute
//! naming one column a thousand times cost a thousand strings for a sub-scene that resolves to one column. A column
//! is range-checked against MaxTracks, so one flag per column and this vector are all the parse needs. False (and
//! @a columns untouched) when a name is not a column inside the clamp, or when there is no name at all.
namespace
{

bool readTrackColumns( const QString& tracksText, std::vector<int>* columns )
{
	const QStringView input{ tracksText };
	std::array<bool, MaxTracks> named{};  // the columns already taken, one flag each - no allocation per name
	std::vector<int> read;
	qsizetype start = 0;
	while( start < input.size() )
	{
		const qsizetype separator = input.indexOf( QLatin1Char( ',' ), start );
		const qsizetype end = separator < 0 ? input.size() : separator;
		if( end > start )  // an empty part is skipped, as Qt::SkipEmptyParts skipped it
		{
			bool ok = false;
			const int column = input.mid( start, end - start ).toInt( &ok );
			if( !ok || static_cast<unsigned>( column ) >= static_cast<unsigned>( MaxTracks ) ) { return false; }
			const auto index = static_cast<std::size_t>( column );
			if( !named[index] )
			{
				named[index] = true;
				read.push_back( column );
			}
		}
		if( separator < 0 ) { break; }
		start = separator + 1;
	}
	if( read.empty() ) { return false; }
	*columns = std::move( read );
	return true;
}

} // namespace


bool SubScene::restoreState( const QDomElement& element )
{
	bool ok = false;
	const int row = element.attribute( QStringLiteral( "scene" ) ).toInt( &ok );
	if( !ok || static_cast<unsigned>( row ) >= static_cast<unsigned>( MaxScenes ) ) { return false; }
	std::vector<int> columns;
	if( !readTrackColumns( element.attribute( QStringLiteral( "tracks" ) ), &columns ) ) { return false; }
	name = element.attribute( QStringLiteral( "name" ) );
	scene = row;
	tracks = normalised( std::move( columns ) );
	return true;
}


// ---------------------------------------------------------------------------
// SessionModel
// ---------------------------------------------------------------------------

void SessionModel::setTrackCount( int tracks )
{
	resize( tracks, m_sceneCount );
}


void SessionModel::setSceneCount( int scenes )
{
	resize( m_trackCount, scenes );
}


void SessionModel::resize( int tracks, int scenes )
{
	tracks = std::clamp( tracks, 0, MaxTracks );
	scenes = std::clamp( scenes, 0, MaxScenes );
	if( tracks == m_trackCount && scenes == m_sceneCount )
	{
		return;
	}

	const std::size_t slotCount = static_cast<std::size_t>( tracks ) * static_cast<std::size_t>( scenes );
	// NOTE: the local must not be called "slots" - Qt defines that as a
	// keyword macro (Q_SLOTS), which would erase the declarator.
	std::vector<ClipSlot> newSlots;
	newSlots.resize( slotCount );
	const int copyTracks = std::min( tracks, m_trackCount );
	const int copyScenes = std::min( scenes, m_sceneCount );
	for( int track = 0; track < copyTracks; ++track )
	{
		for( int scene = 0; scene < copyScenes; ++scene )
		{
			const std::size_t oldIndex = static_cast<std::size_t>( track ) * m_sceneCount + scene;
			const std::size_t newIndex = static_cast<std::size_t>( track ) * scenes + scene;
			newSlots[newIndex] = m_slots[oldIndex];
		}
	}

	m_slots = std::move( newSlots );
	m_trackCount = tracks;
	m_sceneCount = scenes;
	m_scenes.resize( static_cast<std::size_t>( scenes ) );
}


const ClipSlot& SessionModel::slot( int track, int scene ) const
{
	// Out-of-range reads return a shared empty slot instead of crashing; the
	// grid is only valid for [0, trackCount) x [0, sceneCount).
	static const ClipSlot empty;
	if( track < 0 || track >= m_trackCount || scene < 0 || scene >= m_sceneCount )
	{
		return empty;
	}
	return m_slots[static_cast<std::size_t>( track ) * m_sceneCount + scene];
}


ClipSlot& SessionModel::slot( int track, int scene )
{
	// Same contract as the const overload; an out-of-range write is a caller
	// bug and lands in a throwaway slot rather than corrupting the grid.
	static ClipSlot scratch;
	if( track < 0 || track >= m_trackCount || scene < 0 || scene >= m_sceneCount )
	{
		scratch.clear();
		return scratch;
	}
	return m_slots[static_cast<std::size_t>( track ) * m_sceneCount + scene];
}


const Scene& SessionModel::scene( int scene ) const
{
	static const Scene empty;
	if( scene < 0 || scene >= m_sceneCount )
	{
		return empty;
	}
	return m_scenes[static_cast<std::size_t>( scene )];
}


Scene& SessionModel::scene( int scene )
{
	static Scene scratch;
	if( scene < 0 || scene >= m_sceneCount )
	{
		scratch = Scene();
		return scratch;
	}
	return m_scenes[static_cast<std::size_t>( scene )];
}


bool SessionModel::isEmpty() const
{
	if( m_trackCount > 0 || m_sceneCount > 0 )
	{
		return false;
	}
	if( m_globalLaunchQuantisation != DefaultLaunchQuantisation || !m_subScenes.empty() )
	{
		return false;
	}
	for( const Scene& scene : m_scenes )
	{
		if( scene.isModified() )
		{
			return false;
		}
	}
	for( const ClipSlot& slot : m_slots )
	{
		if( !slot.isEmpty() )
		{
			return false;
		}
	}
	return true;
}


void SessionModel::clear()
{
	m_trackCount = 0;
	m_sceneCount = 0;
	m_slots.clear();
	m_scenes.clear();
	m_globalLaunchQuantisation = DefaultLaunchQuantisation;
	m_hadSessionBlock = false;
	m_preservedUnknownXml.clear();
	m_subScenes.clear();
}


QDomElement SessionModel::saveState( QDomDocument& doc, QDomElement& parent ) const
{
	// A block written by a newer build is opaque to us: re-emit it verbatim
	// instead of regenerating it from the (empty) parsed model. See the
	// version policy in restoreState().
	if( !m_preservedUnknownXml.isEmpty() )
	{
		QDomDocument preserved;
		if( preserved.setContent( m_preservedUnknownXml, false ) )
		{
			const QDomElement preservedRoot = preserved.documentElement();
			if( !preservedRoot.isNull() )
			{
				QDomElement imported = doc.importNode( preservedRoot, true ).toElement();
				parent.appendChild( imported );
				return imported;
			}
		}
	}

	QDomElement session = doc.createElement( QStringLiteral( "session" ) );
	parent.appendChild( session );
	session.setAttribute( QStringLiteral( "version" ), CurrentVersion );
	session.setAttribute( QStringLiteral( "tracks" ), m_trackCount );
	session.setAttribute( QStringLiteral( "scenes" ), m_sceneCount );
	session.setAttribute( QStringLiteral( "launchquantisation" ),
		static_cast<int>( m_globalLaunchQuantisation ) );

	QDomElement scenesElement = doc.createElement( QStringLiteral( "scenes" ) );
	session.appendChild( scenesElement );
	for( int scene = 0; scene < m_sceneCount; ++scene )
	{
		const Scene& sceneModel = m_scenes[static_cast<std::size_t>( scene )];
		if( !sceneModel.isModified() )
		{
			continue;
		}
		QDomElement sceneElement = doc.createElement( QStringLiteral( "scene" ) );
		sceneElement.setAttribute( QStringLiteral( "index" ), scene );
		sceneModel.saveState( doc, sceneElement );
		scenesElement.appendChild( sceneElement );
	}

	QDomElement clipsElement = doc.createElement( QStringLiteral( "clips" ) );
	session.appendChild( clipsElement );
	for( int track = 0; track < m_trackCount; ++track )
	{
		for( int scene = 0; scene < m_sceneCount; ++scene )
		{
			const ClipSlot& clipSlot = slot( track, scene );
			if( clipSlot.isEmpty() )
			{
				continue;
			}
			QDomElement clipElement = doc.createElement( QStringLiteral( "clip" ) );
			clipElement.setAttribute( QStringLiteral( "track" ), track );
			clipElement.setAttribute( QStringLiteral( "scene" ), scene );
			clipSlot.saveState( doc, clipElement );
			clipsElement.appendChild( clipElement );
		}
	}
	saveSubScenes( doc, session, m_subScenes );

	return session;
}


bool SessionModel::restoreState( const QDomElement& element )
{
	clear();

	if( element.isNull() || element.tagName() != QStringLiteral( "session" ) )
	{
		return false;
	}

	// A <session> block without a version attribute can only come from this
	// feature's first version, so it is read as version 1. A version that does
	// not read as one this build knows is NOT version 1
	// (sessionVersionIsReadable, SessionModelPrivate.h).
	if( !sessionVersionIsReadable( element ) )
	{
		// Version policy: a block from a newer build is IGNORED, never
		// interpreted with guessed semantics - but it is kept verbatim so
		// that saving through this build does not silently drop data the
		// newer build wrote. A block whose version does not read as a version
		// at all takes the same path: the unchecked read turned it into
		// version 1, which accepted the block and rewrote it in the current
		// format, dropping the fields this build does not understand. This
		// matches DataFile's policy of never refusing a project whose version
		// is above the known upgrade chain (DataFile::upgrade() clamps
		// instead of rejecting), and is stricter about content preservation.
		m_hadSessionBlock = true;
		m_preservedUnknownXml = elementToString( element );
		return false;
	}

	int tracks = 0;
	int scenes = 0;
	if( !restoreGridSize( element, tracks, scenes ) )
	{
		return false;
	}

	m_hadSessionBlock = true;
	resize( tracks, scenes );

	m_globalLaunchQuantisation = restoreGlobalLaunchQuantisation( element );

	if( !restoreScenes( element.firstChildElement( QStringLiteral( "scenes" ) ), m_scenes )
		|| !restoreClips( element.firstChildElement( QStringLiteral( "clips" ) ), *this ) )
	{
		clear();
		return false;
	}
	std::vector<SubScene> subScenes;
	if( !restoreSubScenes( element, subScenes ) )
	{
		clear();
		return false;
	}
	m_subScenes = std::move( subScenes );

	return true;
}


// ---------------------------------------------------------------------------
// ARCH-4 S8 (SPEC-ARCH-4 5.1 row S8): the native <z:scenes> section - one
// top-level namespaced section, written only when shouldPersist() says the
// model holds state (Song::saveProjectFile), claimed only in the exact shape
// produced here (Song::restoreNamedSection). The <session> reader beside it
// stays the UPCONVERTER for the legacy form (migration row :403); the claim
// helpers live in SessionModelPrivate.h's sessionSerialization so this file
// stays inside its file-length anchor.
// ---------------------------------------------------------------------------

QDomElement SessionModel::saveScenesSection( QDomDocument& doc, QDomElement& parent ) const
{
	// A <session> block written by a newer build stays opaque: re-emit it
	// verbatim rather than downgrade it (restoreState's policy, unchanged by
	// the form migration - the legacy block is still what this build cannot
	// parse).
	if( !m_preservedUnknownXml.isEmpty() )
	{
		QDomDocument preserved;
		if( preserved.setContent( m_preservedUnknownXml, false )
			&& !preserved.documentElement().isNull() )
		{
			QDomElement imported = doc.importNode( preserved.documentElement(), true ).toElement();
			parent.appendChild( imported );
			return imported;
		}
	}

	// ONE spelling of the `z` binding (DocumentIndex.h): the same attribute
	// and URI writeLanesSection and <z:provenance> set; setAttribute through
	// the document handle is idempotent, so several z: sections bind it once
	// and bytes do not depend on write order.
	const QDomElement root = doc.documentElement();
	if( !root.isNull() )
	{
		QDomElement mutableRoot = root;
		mutableRoot.setAttribute( documentIndexNamespaceAttribute(), documentIndexNamespaceUri() );
	}

	QDomElement section = doc.createElement( QStringLiteral( "z:scenes" ) );
	parent.appendChild( section );
	// R5.2: v="2" exactly when a scene carries a Follow Action chain. A v1 reader would
	// load such a section and drop the chain on its next save; it declines v="2" and
	// preserves the section verbatim instead. Every section without one stays v="1",
	// byte for byte what this build wrote before scene chains existed.
	section.setAttribute( QStringLiteral( "v" ), sessionSerialization::scenesSectionVersion( m_scenes ) );
	section.setAttribute( QStringLiteral( "tracks" ), m_trackCount );
	section.setAttribute( QStringLiteral( "scenes" ), m_sceneCount );
	section.setAttribute( QStringLiteral( "launchquantisation" ),
		static_cast<int>( m_globalLaunchQuantisation ) );

	// Scene rows first, then cells: two fixed document-order passes, so
	// save/load/save is byte-stable; the sparse rule rides along (an
	// unmodified scene and an empty slot are not written, as in the legacy
	// block). Each cell keeps the unchanged (track, scene) coordinates - the
	// addressing rule the 17 session.* handlers use, so no id or schema moved.
	for( int scene = 0; scene < m_sceneCount; ++scene )
	{
		const Scene& sceneModel = m_scenes[static_cast<std::size_t>( scene )];
		if( !sceneModel.isModified() ) { continue; }
		QDomElement sceneElement = doc.createElement( QStringLiteral( "z:scene" ) );
		sceneElement.setAttribute( QStringLiteral( "index" ), scene );
		sceneModel.saveState( doc, sceneElement );
		section.appendChild( sceneElement );
	}
	for( int track = 0; track < m_trackCount; ++track )
	{
		for( int scene = 0; scene < m_sceneCount; ++scene )
		{
			const ClipSlot& clipSlot = slot( track, scene );
			if( clipSlot.isEmpty() ) { continue; }
			QDomElement cell = doc.createElement( QStringLiteral( "z:cell" ) );
			cell.setAttribute( QStringLiteral( "track" ), track );
			cell.setAttribute( QStringLiteral( "scene" ), scene );
			clipSlot.saveState( doc, cell );
			section.appendChild( cell );
		}
	}
	return section;
}


bool SessionModel::restoreScenesSection( const QDomElement& section )
{
	// Claim-or-preserve, validated into a CANDIDATE first: a section failing
	// at any point leaves this model as it arrived, so the walk keeps the
	// element verbatim as unclaimed rather than a half-load (S7's <z:lanes>
	// branch contract). Version, dimensions and coordinates are the claim;
	// a foreign child element answers false too.
	int tracks = 0;
	int scenes = 0;
	if( !scenesSectionDims( section, tracks, scenes ) ) { return false; }

	SessionModel candidate;
	candidate.resize( tracks, scenes );
	candidate.m_globalLaunchQuantisation = restoreGlobalLaunchQuantisation( section );

	// new-p10-385: duplicate scene indices or cell coordinates decline the
	// whole section. Bounded tracking: one flag per scene row and one per
	// grid cell (never a per-record hash), so hostile input cannot grow it.
	std::vector<bool> seenScenes( static_cast<std::size_t>( scenes ), false );
	std::vector<bool> seenCells( static_cast<std::size_t>( tracks ) * static_cast<std::size_t>( scenes ), false );

	for( QDomNode node = section.firstChild(); !node.isNull(); node = node.nextSibling() )
	{
		if( !node.isElement() ) { continue; }  // non-elements carry no state
		const QDomElement child = node.toElement();
		const QString name = node.nodeName();
		if( name == QLatin1String( "z:scene" ) )
		{
			int index = -1;
			if( !intAttribute( child, QStringLiteral( "index" ), index ) ) { return false; }
			if( static_cast<unsigned>( index ) >= static_cast<unsigned>( scenes ) ) { return false; }
			if( seenScenes[static_cast<std::size_t>( index )] ) { return false; }
			seenScenes[static_cast<std::size_t>( index )] = true;
			candidate.m_scenes[static_cast<std::size_t>( index )].restoreState( child );
		}
		else if( name == QLatin1String( "z:cell" ) )
		{
			if( !cellIsFresh( child, tracks, scenes, seenCells ) ) { return false; }
			(void)applySceneCell( child, candidate.m_slots, tracks, scenes );
		}
		else { return false; }
	}

	candidate.m_hadSessionBlock = true;
	// 0.5.0 WF-064: the sub-scenes travel in their own section (<z:subscenes>), which a load may have read first.
	candidate.m_subScenes = std::move( m_subScenes );
	*this = std::move( candidate );
	return true;
}

} // namespace lmms
