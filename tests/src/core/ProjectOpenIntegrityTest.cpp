/*
 * ProjectOpenIntegrityTest.cpp - save/load integrity defects that need a real
 * Song: the <session> block a build without the Session View reader used to
 * drop silently, the state a failed open left behind, the routing
 * elements this build round-trips for a reader that cannot, and the modulation
 * layer's restore through Song::loadProject (<modulation-layer>).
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

#include <QtTest>

#include <QDomDocument>
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

#include "ControlRegistry.h"
#include "DataFile.h"
#include "Engine.h"
#include "Mixer.h"
#include "ModulationLayer.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "Track.h"

using namespace lmms;

namespace
{

bool writeText( const QString& path, const QString& text )
{
	QFile file( path );
	if( !file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
	{
		return false;
	}
	return file.write( text.toUtf8() ) >= 0;
}


QString readText( const QString& path )
{
	QFile file( path );
	if( !file.open( QIODevice::ReadOnly ) )
	{
		return QString();
	}
	return QString::fromUtf8( file.readAll() );
}


//! The <session> ... </session> substring of a project file, for comparing one
//! save against the next (session blocks never nest).
QString sessionBlock( const QString& project )
{
	const int start = project.indexOf( QStringLiteral( "<session " ) );
	const int end = project.indexOf( QStringLiteral( "</session>" ) );
	if( start < 0 || end < 0 )
	{
		return QString();
	}
	return project.mid( start, end + 10 - start );
}


//! The <session> element of a saved project, or a null element.
QDomElement savedSession( const QString& project )
{
	QDomDocument parsed;
	if( !parsed.setContent( project.toUtf8() ) )
	{
		return QDomElement();
	}
	return parsed.documentElement()
		.firstChildElement( QStringLiteral( "song" ) )
		.firstChildElement( QStringLiteral( "session" ) );
}

//! The <z:scenes> ... </z:scenes> substring: the NATIVE scene-state form a
//! session-aware build writes since ARCH-4 S8 (the legacy helpers above stay
//! for the absence assertions here and for a session-blind build's verbatim
//! preservation).
QString scenesSectionText( const QString& project )
{
	const int start = project.indexOf( QStringLiteral( "<z:scenes " ) );
	const int end = project.indexOf( QStringLiteral( "</z:scenes>" ) );
	if( start < 0 || end < 0 )
	{
		return QString();
	}
	return project.mid( start, end + 11 - start );
}

//! The <z:scenes> element of a saved project, or a null element.
QDomElement savedScenesSection( const QString& project )
{
	QDomDocument parsed;
	if( !parsed.setContent( project.toUtf8() ) )
	{
		return QDomElement();
	}
	return parsed.documentElement()
		.firstChildElement( QStringLiteral( "song" ) )
		.firstChildElement( QStringLiteral( "z:scenes" ) );
}


//! A song project whose only interesting content is a version-1 <session>
//! block - the form every 0.3.x build wrote, and what no build may drop when
//! it opens and re-saves the file. Everything else is the minimal shape a
//! project needs to load. (Since ARCH-4 S8 a session-aware build re-saves
//! this data as <z:scenes>; a session-blind build still writes the block
//! back verbatim - both halves are asserted below.)
QString projectWithSessionBlock()
{
	DataFile fresh( DataFile::Type::SongProject );
	const QString version = fresh.documentElement().attribute( QStringLiteral( "version" ) );
	return QString(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"%1\" type=\"song\" creator=\"Zene Studio\">\n"
		"  <head/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"t\" muted=\"0\">\n"
		"        <instrumenttrack/>\n"
		"        <pattern type=\"0\" name=\"p\" muted=\"0\" steps=\"16\" pos=\"0\" len=\"192\" frozen=\"0\">\n"
		"          <midiclip steps=\"16\" name=\"c\" muted=\"0\" pos=\"0\" len=\"192\" type=\"0\">\n"
		"            <note key=\"60\" vol=\"100\" pan=\"0\" len=\"384\" pos=\"0\" type=\"0\"/>\n"
		"          </midiclip>\n"
		"        </pattern>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"    <session version=\"1\" tracks=\"2\" scenes=\"2\" launchquantisation=\"1\">\n"
		"      <scenes>\n"
		"        <scene index=\"0\" name=\"Verse\"/>\n"
		"      </scenes>\n"
		"      <clips>\n"
		"        <clip track=\"0\" scene=\"0\" type=\"1\" pattern=\"11\"/>\n"
		"      </clips>\n"
		"    </session>\n"
		"  </song>\n"
		"</lmms-project>\n" ).arg( version );
}

//! A minimal project whose mixer master volume is written in ELEMENT form -
//! `<volume value="0.5"/>` rather than the volume="0.5" attribute. That is how a
//! save writes an automatable model that carries a journal id or a scale type
//! (the tree's own demo songs contain them), and reading one calls
//! AutomatableModel::setValue() - the same call an edit makes. A load that runs
//! with journalling ON therefore records an undo step for the document it is
//! loading; a load that keeps the journalling its own entry point turned off
//! records none.
QString projectWithAnElementFormModelValue()
{
	DataFile fresh( DataFile::Type::SongProject );
	const QString version = fresh.documentElement().attribute( QStringLiteral( "version" ) );
	return QString(
		"<?xml version=\"1.0\"?>\n"
		"<lmms-project version=\"%1\" type=\"song\" creator=\"Zene Studio\">\n"
		"  <head bpm=\"140\" mastervol=\"100\" timesig_numerator=\"4\" "
		"timesig_denominator=\"4\" masterpitch=\"0\"/>\n"
		"  <song>\n"
		"    <trackcontainer type=\"song\">\n"
		"      <track type=\"0\" name=\"t\" muted=\"0\">\n"
		"        <instrumenttrack/>\n"
		"      </track>\n"
		"    </trackcontainer>\n"
		"    <mixer>\n"
		"      <mixerchannel num=\"0\" name=\"Master\" muted=\"0\" soloed=\"0\">\n"
		"        <fxchain numofeffects=\"0\" enabled=\"0\"/>\n"
		"        <volume value=\"0.5\"/>\n"
		"      </mixerchannel>\n"
		"    </mixer>\n"
		"  </song>\n"
		"</lmms-project>\n" ).arg( version );
}

//! The modulation layer as the PROJECT WRITER writes it: a fresh document's
//! root holding exactly the <modulation-layer> element saveSettings produces,
//! serialised through the DOCUMENT (QDomDocument::toString, which every Qt this
//! tree builds against has). Comparing two of these compares the layer the way
//! the file format sees it. Empty for an empty layer (saveSettings writes
//! nothing).
QString layerXml( const ModulationLayer& layer )
{
	QDomDocument document;
	QDomElement root = document.createElement( QStringLiteral( "root" ) );
	document.appendChild( root );
	if( !layer.saveSettings( document, root ) )
	{
		return QString();
	}
	return document.toString();
}

ControlResult run( const QString& id, const QJsonObject& args = {} )
{
	return ControlRegistry::instance()->invoke( id, args );
}

//! What a project IS, for comparing two sessions: tempo, the mixer channel
//! count, master volume, and each track's type, name and mute flag in order.
//! Read off the live song, so it measures the loaded state.
QStringList stateOf()
{
	Song* song = Engine::getSong();
	QStringList state;
	state << QStringLiteral( "tempo=%1" ).arg( song->getTempo() );
	state << QStringLiteral( "mixer-channels=%1" ).arg( run( QStringLiteral( "mixer.get_state" ) ).result
		.value( QStringLiteral( "channels" ) ).toArray().size() );
	state << QStringLiteral( "master-volume=%1" ).arg( song->masterVolumeModel().value() );
	for( const Track* track : song->tracks() )
	{
		state << QStringLiteral( "%1|%2|%3" ).arg( static_cast<int>( track->type() ) )
			.arg( track->name() ).arg( track->isMuted() );
	}
	return state;
}

//! What the clips hold: each clip's name and, under it, its notes in the order
//! the roll reports them. Clip ids are left out - a reopened project may number
//! them differently.
QStringList contentOf()
{
	QStringList content;
	const QJsonArray clips = run( QStringLiteral( "clip.list" ) ).result.value( QStringLiteral( "clips" ) ).toArray();
	for( const QJsonValue& value : clips )
	{
		const QJsonObject clip = value.toObject();
		content << QStringLiteral( "clip|%1" ).arg( clip.value( QStringLiteral( "name" ) ).toString() );
		const QJsonArray notes = run( QStringLiteral( "roll.get_state" ),
			{{ QStringLiteral( "clip" ), clip.value( QStringLiteral( "clip" ) ).toString() }} ).result.value( QStringLiteral( "notes" ) ).toArray();
		for( const QJsonValue& noteValue : notes )
		{
			const QJsonObject note = noteValue.toObject();
			content << QStringLiteral( "note|%1|%2|%3|%4" ).arg( note.value( QStringLiteral( "key" ) ).toInt() )
				.arg( note.value( QStringLiteral( "position" ) ).toInt() ).arg( note.value( QStringLiteral( "length" ) ).toInt() )
				.arg( note.value( QStringLiteral( "velocity" ) ).toInt() );
		}
	}
	return content;
}

//! A fresh session with a tempo and three named sample tracks.
void buildSession()
{
	Song* song = Engine::getSong();
	song->clearProject();
	song->setLoadOnLaunch( false );
	QVERIFY2( run( QStringLiteral( "transport.set_tempo" ), {{ QStringLiteral( "bpm" ), 133 }} ).ok, "set tempo" );
	for( const char* name : { "Drums", "Loops", "Vox" } )
	{
		QVERIFY2( run( QStringLiteral( "track.add" ), {{ QStringLiteral( "type" ), QStringLiteral( "sample" ) },
			{ QStringLiteral( "name" ), QString::fromLatin1( name ) }} ).ok, "add track" );
	}
}

} // namespace


class ProjectOpenIntegrityTest : public QObject
{
	Q_OBJECT
private slots:
	void initTestCase()
	{
		Engine::init( true );
		ControlRegistry::setReady( true );
	}

	void cleanupTestCase()
	{
		ControlRegistry::setReady( false );
		Engine::destroy();
	}

	//! The deliverable: a project carrying scene state must not lose it when a
	//! build opens and re-saves it. The build UPCONVERTS the legacy
	//! <session> block into the native <z:scenes> section - same data, new
	//! form (ARCH-4 S8, migration row :403). This test's original claim -
	//! no data is lost by an open -> save round trip - is unchanged.
	void sessionBlockSurvivesALegacySessionRoundTrip()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		const QString project = dir.filePath( QStringLiteral( "with-session.mmp" ) );
		QVERIFY( writeText( project, projectWithSessionBlock() ) );

		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );
		song->loadProject( project );

		const QString firstSave = dir.filePath( QStringLiteral( "round1.mmp" ) );
		QVERIFY( song->saveProjectFile( firstSave ) );
		const QString firstText = readText( firstSave );

		// ARCH-4 S8: a session-aware build claims the legacy block through the
		// upconverter and re-saves the SAME data as the native <z:scenes>
		// section - the claim here is "no data is lost by opening and
		// saving", and the element names are the migration's to move. The
		// legacy block must NOT ride along: one authority for the state.
		QVERIFY2( savedSession( firstText ).isNull(),
			"the project writer must not emit the legacy <session> block any "
			"more - the block this file carried was the migration's input "
			"(ARCH-4 S8, SPEC-ARCH-4 migration row :403)" );
		QVERIFY( sessionBlock( firstText ).isEmpty() );
		const QDomElement firstScenes = savedScenesSection( firstText );
		QVERIFY2( !firstScenes.isNull(),
			"the scene state was dropped by a load -> save round trip: a "
			"session-aware build must carry the legacy block's data into the "
			"native <z:scenes> section (ARCH-4 S8)" );
		QCOMPARE( firstScenes.attribute( QStringLiteral( "v" ) ).toInt(), 1 );
		QCOMPARE( firstScenes.attribute( QStringLiteral( "tracks" ) ).toInt(), 2 );
		QCOMPARE( firstScenes.attribute( QStringLiteral( "scenes" ) ).toInt(), 2 );

		const QDomNodeList nativeCells =
			firstScenes.elementsByTagName( QStringLiteral( "z:cell" ) );
		QCOMPARE( nativeCells.length(), 1 );
		QCOMPARE( nativeCells.at( 0 ).toElement().attribute( QStringLiteral( "pattern" ) ).toInt(), 11 );
		const QDomNodeList nativeRows =
			firstScenes.elementsByTagName( QStringLiteral( "z:scene" ) );
		QCOMPARE( nativeRows.length(), 1 );
		QCOMPARE( nativeRows.at( 0 ).toElement().attribute( QStringLiteral( "name" ) ),
			QStringLiteral( "Verse" ) );

		// ...and it is stable: the second round trip is byte-identical to the
		// first, so repeated opening and saving cannot degrade the state -
		// compared in THIS build's form, whichever that is.
		song->loadProject( firstSave );
		const QString secondSave = dir.filePath( QStringLiteral( "round2.mmp" ) );
		QVERIFY( song->saveProjectFile( secondSave ) );
		QCOMPARE( scenesSectionText( readText( secondSave ) ), scenesSectionText( firstText ) );
	}

	//! Behaviour preservation: a project that never used the session view is
	//! untouched by the fix - load and save leave the file byte-identical.
	//! (The same guarantee is held by
	//! SessionModelTest::preSessionProjectLoadsAndSavesUnchanged.)
	void projectWithoutASessionBlockIsUnchanged()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );

		const QString firstSave = dir.filePath( QStringLiteral( "plain1.mmp" ) );
		QVERIFY( song->saveProjectFile( firstSave ) );
		const QString firstText = readText( firstSave );
		QVERIFY( !firstText.isEmpty() );
		QVERIFY( !firstText.contains( QStringLiteral( "session" ) ) );

		song->loadProject( firstSave );
		const QString secondSave = dir.filePath( QStringLiteral( "plain2.mmp" ) );
		QVERIFY( song->saveProjectFile( secondSave ) );
		QVERIFY( !readText( secondSave ).contains( QStringLiteral( "session" ) ) );
		QCOMPARE( readText( secondSave ), firstText );
	}

	//! D2: a failed open used to return before the success path re-enabled
	//! them, leaving modified-tracking, undo journalling and autosave off for
	//! the rest of the session. The user who opened one bad file and carried
	//! on had no autosave and no undo, with nothing said.
	void failedOpenLeavesTheDocumentUsable()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		Song* song = Engine::getSong();
		song->clearProject();
		// The defect is on the path taken when a file is opened while the
		// application is already running; with m_loadOnLaunch set,
		// createNewProject() happens to reset both flags and hides it.
		song->setLoadOnLaunch( false );

		const QString bad = dir.filePath( QStringLiteral( "not-a-project.mmp" ) );
		QVERIFY( writeText( bad, QStringLiteral( "this is not a project file\n" ) ) );
		song->loadProject( bad );

		QVERIFY2( !song->isLoadingProject(),
			"a failed open left the loading flag set: MainWindow::autoSave() refuses "
			"to run while it is, so autosave stayed off until a restart" );
		QVERIFY2( Engine::projectJournal()->isJournalling(),
			"a failed open left undo journalling off for the rest of the session" );
		QVERIFY( !song->isExporting() );

		// Song::setModified(bool) is private, and it is a no-op while the
		// loading flag is set (Song.cpp:457). The document is unmodified at
		// this point (the previous load ended with setModified(false)), so the
		// public setModified() slot is the assertion that pins the defect:
		// before the fix it did nothing at all and the document could never
		// become modified again.
		QVERIFY( !song->isModified() );
		song->setModified();
		QVERIFY2( song->isModified(), "modified-tracking is disabled after a failed open" );

		// The documented advice after a failed open is "save and restart"; the
		// save has to work.
		const QString after = dir.filePath( QStringLiteral( "after-failed-open.mmp" ) );
		QVERIFY( song->saveProjectFile( after ) );
		QVERIFY( QFile::exists( after ) );
	}

	//! gui-1112 (Luna 050/m0-train-27): loading a fresh project left a spurious
	//! undo step, so Edit > Undo was enabled with nothing edited and Undo
	//! History reported one step.
	//!
	//! The load's own contract is that it reads the document with journalling
	//! OFF: Song::loadProject() disables it before the walk (Song.cpp:2031) and
	//! re-enables it once the load is complete (Song.cpp:2340). clearProject()
	//! runs INSIDE that window and used to re-enable journalling unconditionally
	//! at its end, so every reader after it - the mixer's volume load here, the
	//! GUI's keymap readers in the sweep's startup path - recorded a step for a
	//! change the user never made. It now saves the state it found and restores
	//! it (Song.cpp:1745-1746, Song.cpp:1884-1885).
	//!
	//! The fixture writes the master volume in ELEMENT form (`<volume
	//! value="0.5"/>`), the shape a save writes for an automatable model that
	//! carries a journal id (the tree's demo songs contain them). Reading it
	//! calls AutomatableModel::setValue(), which is exactly what pushes a
	//! checkpoint - so this measures the load's journalling state, not a
	//! special case in the mixer reader. The value itself is asserted too: a
	//! reader that never ran would leave the depth at zero for the wrong reason.
	void aFreshProjectLoadRecordsNoUndoStep()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		const QString project = dir.filePath( QStringLiteral( "element-form-volume.mmp" ) );
		QVERIFY( writeText( project, projectWithAnElementFormModelValue() ) );

		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );
		ProjectJournal* journal = Engine::projectJournal();
		journal->clearJournal();
		QCOMPARE( journal->undoDepth(), 0 );

		song->loadProject( project );
		QVERIFY2( song->loadRefusal().isEmpty(), qPrintable( song->loadRefusal() ) );

		// The reader ran: the element-form volume reached the model.
		QCOMPARE( Engine::mixer()->mixerChannel( 0 )->m_volumeModel.value(), 0.5f );
		QVERIFY2( journal->undoDepth() == 0,
			qPrintable( QStringLiteral( "loading the project recorded %1 undo step(s): a fresh "
				"load must leave nothing to undo" ).arg( journal->undoDepth() ) ) );
		QVERIFY2( !journal->canUndo(), "Undo was enabled after a load with no user edit" );

		// The control: the load must RETURN with journalling on, or the empty
		// stack above would only mean journalling was left off.
		QVERIFY2( journal->isJournalling(), "the load left undo journalling off" );
		Engine::mixer()->mixerChannel( 0 )->m_volumeModel.setValue( 0.25f );
		QCOMPARE( journal->undoDepth(), 1 );
		journal->undo();
		QCOMPARE( Engine::mixer()->mixerChannel( 0 )->m_volumeModel.value(), 0.5f );
		QCOMPARE( journal->undoDepth(), 0 );
	}

	//! gui-1129 (B17): a project made from a template was clean when loadProject
	//! returned, but createNewProjectFromTemplate() then cleared the file name
	//! and returned without draining posted events, so deferred work queued by
	//! the load (here a queued reaction to the file-name change) ran afterwards
	//! and marked the NEW project modified: Ctrl+N then Ctrl+O prompted to save
	//! an untouched project. The fallback path in createNewProject() drains
	//! posted events and then resets the flag; the template path must do the same.
	void newProjectFromTemplateIsNotModifiedAfterDeferredWork()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );
		const QString templ = dir.filePath( QStringLiteral( "template.mpt" ) );
		QVERIFY( writeText( templ, projectWithAnElementFormModelValue() ) );

		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );

		QObject context;
		QObject::connect( song, &Song::projectFileNameChanged, &context,
			[song]() { song->setModified(); }, Qt::QueuedConnection );

		song->createNewProjectFromTemplate( templ );
		QVERIFY2( song->loadRefusal().isEmpty(), qPrintable( song->loadRefusal() ) );

		// What the event loop does before the user's next click.
		QCoreApplication::sendPostedEvents();
		QVERIFY2( !song->isModified(),
			"deferred work after a template-based new project left it marked modified" );
		QVERIFY( song->projectFileName().isEmpty() );
	}

	//! D6, the half that is this build's to keep: the elements an older build
	//! silently drops are written and read back losslessly here. The loss
	//! happens in the older reader, which no change in this tree can reach;
	//! the slide-note half is pinned by SlideNotesTest.
	//! See docs/SAVELOAD-INTEGRITY.md.
	void currentBuildRoundTripsBusSidechainAndPrefaderSends()
	{
		Mixer* mixer = Engine::mixer();
		QVERIFY( mixer != nullptr );
		mixer->clear();
		while( mixer->numChannels() < 3 )
		{
			mixer->createChannel();
		}
		const int bus = mixer->createBusChannel();
		mixer->deleteChannelSend( 1, 0 );
		mixer->createChannelSend( 1, bus, 0.8f, true ); // pre-fader send
		mixer->createSidechainSend( bus, 1, 1.0f, SidechainTapPoint::PreFader );

		QDomDocument saved;
		QDomElement savedRoot = saved.createElement( QStringLiteral( "root" ) );
		saved.appendChild( savedRoot );
		mixer->saveSettings( saved, savedRoot );
		const QString savedXml = saved.toString();

		QVERIFY2( savedXml.contains( QStringLiteral( "<bus" ) ),
			"this build did not write the parallel-bus marker" );
		QVERIFY2( savedXml.contains( QStringLiteral( "sidechain-send" ) ),
			"this build did not write the sidechain send" );
		QVERIFY2( savedXml.contains( QStringLiteral( "prefader=\"1\"" ) ),
			"this build did not write the pre-fader flag" );

		QDomDocument reloaded;
		QVERIFY( reloaded.setContent( savedXml.toUtf8() ) );
		mixer->loadSettings( reloaded.documentElement() );

		QVERIFY2( mixer->mixerChannel( bus )->isBus(),
			"the bus flag did not survive this build's own round trip" );
		QVERIFY2( mixer->channelSidechainSend( bus, 1 ) != nullptr,
			"the sidechain send did not survive this build's own round trip" );
	}

	//! The modulation layer (#602, docs/MODULATION.md) restores through the path
	//! a user's File > Open takes. ModulationLayerTest calls loadSettings on an
	//! element it built itself, so the half a loadProject-only defect would break
	//! - the walk over the <song> element's children in Song::loadProject, which
	//! is where the layer's element lives (DataFile::content() is <song>), and the
	//! rebuild of the published runtime that goes with it - is exercised nowhere
	//! else. The fixture is tests/data/modulation-layer-fixture.mmp, the only
	//! project in that directory that carries the element.
	//!
	//! The assertions are the fixture's DECLARED values, one by one, so the
	//! fixture itself is verified rather than echoed back: a reader that dropped
	//! an attribute, guessed a shape or lost a route fails here.
	void modulationLayerIsRestoredByOpeningTheFixtureProject()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );
		QVERIFY2( song->modulationLayer().layer().modulatorCount() == 0,
			"the layer did not start empty, so the open below could not prove anything" );

		song->loadProject( QStringLiteral( LMMS_TEST_DATA_DIR "/modulation-layer-fixture.mmp" ) );

		const ModulationLayer& layer = song->modulationLayer().layer();
		QCOMPARE( layer.modulatorCount(), 2 );

		const Modulator* wobble = layer.modulator( 0 );
		QVERIFY( wobble != nullptr );
		QCOMPARE( wobble->name, QStringLiteral( "Wobble" ) );
		QCOMPARE( wobble->source.shape, ModulationShape::Sine );
		QCOMPARE( wobble->source.rateHz, 2.5f );
		QCOMPARE( wobble->source.phase, 0.125f );
		QCOMPARE( wobble->source.unipolar, false );
		QCOMPARE( wobble->source.active, true );
		QCOMPARE( wobble->routeCount(), 2 );
		QCOMPARE( wobble->routes[0].parameter, QStringLiteral( "Gain" ) );
		QCOMPARE( wobble->routes[0].channel, 0 );
		QCOMPARE( wobble->routes[0].chain, 0 );
		QCOMPARE( wobble->routes[0].depth, 0.75f );
		QCOMPARE( wobble->routes[1].parameter, QStringLiteral( "Panning" ) );
		QCOMPARE( wobble->routes[1].channel, 1 );
		QCOMPARE( wobble->routes[1].depth, -0.5f );

		const Modulator* ramp = layer.modulator( 1 );
		QVERIFY( ramp != nullptr );
		QCOMPARE( ramp->name, QStringLiteral( "Ramp" ) );
		QCOMPARE( ramp->source.shape, ModulationShape::Saw );
		QCOMPARE( ramp->source.rateHz, 0.25f );
		QCOMPARE( ramp->source.phase, 0.5f );
		QCOMPARE( ramp->source.unipolar, true );
		QCOMPARE( ramp->source.active, true );
		QCOMPARE( ramp->routeCount(), 1 );
		QCOMPARE( ramp->routes[0].parameter, QStringLiteral( "Gain" ) );
		QCOMPARE( ramp->routes[0].chain, 1 );
		QCOMPARE( ramp->routes[0].effect, 1 );
		QCOMPARE( ramp->routes[0].depth, 0.25f );
	}

	//! ...and the layer that open produced survives being written and opened
	//! again, byte-identically as the file format sees it, while a project with
	//! no element does not inherit the layer it replaced. Two projects in one
	//! instance is the case a live round trip over the socket cannot ask about.
	void theOpenedModulationLayerResavesAndReopensIdentically()
	{
		QTemporaryDir dir;
		QVERIFY( dir.isValid() );

		Song* song = Engine::getSong();
		song->clearProject();
		song->setLoadOnLaunch( false );
		song->loadProject( QStringLiteral( LMMS_TEST_DATA_DIR "/modulation-layer-fixture.mmp" ) );

		const QString firstXml = layerXml( song->modulationLayer().layer() );
		QVERIFY2( !firstXml.isEmpty(),
			"the layer the fixture declared did not serialise at all" );

		const QString saved = dir.filePath( QStringLiteral( "with-modulation.mmp" ) );
		QVERIFY( song->saveProjectFile( saved ) );
		QVERIFY2( readText( saved ).contains( QStringLiteral( "<modulation-layer" ) ),
			"the opened layer did not reach the saved project: it would be dropped "
			"by any later save-and-close" );

		song->loadProject( saved );
		const ModulationLayer& reloaded = song->modulationLayer().layer();
		QCOMPARE( reloaded.modulatorCount(), 2 );
		QVERIFY( reloaded.modulator( 0 ) != nullptr );
		QCOMPARE( reloaded.modulator( 0 )->name, QStringLiteral( "Wobble" ) );
		QCOMPARE( layerXml( reloaded ), firstXml );

		// The reverse direction: a project with no <modulation-layer> element
		// loads as the EMPTY layer, so one project's modulators cannot keep
		// driving the next one's parameters.
		const QString plain = dir.filePath( QStringLiteral( "without-modulation.mmp" ) );
		song->clearProject();
		QVERIFY( song->saveProjectFile( plain ) );
		QVERIFY2( !readText( plain ).contains( QStringLiteral( "modulation-layer" ) ),
			"an empty layer wrote an element: a project that never used a modulator "
			"must re-save without one" );

		song->loadProject( plain );
		QCOMPARE( song->modulationLayer().layer().modulatorCount(), 0 );
	}

	//! The owner's workflow at the command level (gui-1030): save a session with
	//! a tracked instrument, its clip and its notes; start a new project; reopen
	//! the saved file. The reopened session has the same tracks, notes and clips,
	//! in both the legacy blob and the v2 container, and the new project carries
	//! none of the saved content.
	void saveStartNewAndReopenKeepsTracksNotesAndClips()
	{
		for( const QString& format : { QStringLiteral( "legacy" ), QStringLiteral( "v2" ) } )
		{
			QTemporaryDir dir;
			QVERIFY( dir.isValid() );
			buildSession();
			const ControlResult keys = run( QStringLiteral( "track.add" ),
				{{ QStringLiteral( "type" ), QStringLiteral( "instrument" ) }, { QStringLiteral( "name" ), QStringLiteral( "Keys" ) }} );
			QVERIFY2( keys.ok, qPrintable( keys.errorMessage ) );
			const ControlResult clip = run( QStringLiteral( "clip.add" ),
				{{ QStringLiteral( "track" ), keys.result.value( QStringLiteral( "track" ) ) }, { QStringLiteral( "position" ), 0 }} );
			QVERIFY2( clip.ok, qPrintable( clip.errorMessage ) );
			const QString clipId = clip.result.value( QStringLiteral( "clip" ) ).toString();
			for( const int key : { 60, 64, 67 } )
			{
				QVERIFY2( run( QStringLiteral( "note.add" ), {{ QStringLiteral( "clip" ), clipId }, { QStringLiteral( "key" ), key },
					{ QStringLiteral( "position" ), 0 }, { QStringLiteral( "length" ), 96 }, { QStringLiteral( "velocity" ), 100 } } ).ok,
					"add note" );
			}
			const QStringList before = stateOf() + contentOf();
			QVERIFY( contentOf().size() > 3 );

			const QString path = dir.filePath( QStringLiteral( "terra-session.mmpz" ) );
			QVERIFY2( run( QStringLiteral( "project.save" ),
				{{ QStringLiteral( "path" ), path }, { QStringLiteral( "format" ), format }} ).ok, qPrintable( format ) );
			QVERIFY( run( QStringLiteral( "project.new" ) ).ok );
			// The new project is the default one: none of the saved tracks, clips or notes come along.
			const QStringList savedTrackNames{ QStringLiteral( "Drums" ), QStringLiteral( "Loops" ), QStringLiteral( "Vox" ),
				QStringLiteral( "Keys" ) };
			for( const Track* track : Engine::getSong()->tracks() )
			{
				QVERIFY( !savedTrackNames.contains( track->name() ) );
			}
			QVERIFY( contentOf().isEmpty() );

			const ControlResult reopened = run( QStringLiteral( "project.open" ), {{ QStringLiteral( "path" ), path }} );
			QVERIFY2( reopened.ok, qPrintable( reopened.errorMessage ) );
			const QStringList after = stateOf() + contentOf();
			QVERIFY2( after == before, qPrintable( format + ": " + after.join( QLatin1Char( ';' ) ) ) );
		}
	}
};

QTEST_GUILESS_MAIN( ProjectOpenIntegrityTest )
#include "ProjectOpenIntegrityTest.moc"
