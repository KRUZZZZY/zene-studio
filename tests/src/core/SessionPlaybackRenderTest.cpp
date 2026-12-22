/*
 * SessionPlaybackRenderTest.cpp - the RENDER proof of board card #597.
 *
 * The claim: a launched session slot whose cell holds a MIDI pattern produces
 * AUDIBLE output in a song whose arrangement is silent. SessionPlaybackTest
 * proves the hand-off (content reaches the render path); this proves the sound.
 *
 * The fixture is built so the claim cannot be satisfied accidentally: the song's
 * only arrangement clip carries an all-zero buffer, so with nothing launched the
 * export is digital silence for its whole length. So "the render became
 * non-silent" can only have come from the session clip.
 *
 * WHY ITS OWN FILE: SessionSchedulerRenderTest.cpp's fixture is deliberately
 * plugin-free, and this proof needs a sounding instrument. It guards on the
 * instrument being loadable and SKIPS - never passes - when it is not.
 *
 * THREE ENVIRONMENT REQUIREMENTS this file documents, each measured rather than
 * guessed, and each one a trap for the next person:
 *   1. NotePlayHandleManager::init() - called ONLY from src/core/main.cpp:579, so
 *      a test binary that plays a NOTE must call it or acquire() dereferences a
 *      null pool (SIGSEGV in NotePlayHandle.cpp:736). MpePlaybackTest,
 *      MpeInputPathTest and SessionTuningTest all call it for the same reason.
 *   2. ControlRegistry::setReady(true) - the control surface refuses engine
 *      commands until startup is declared finished; without it session.set_grid
 *      answers "engine_starting".
 *   3. MidiClip::addNote must be called with quant_pos = FALSE: with the default
 *      it evaluates gui::getGUI()->pianoRoll() unguarded (src/tracks/MidiClip.cpp
 *      :184) and segfaults headless. The agent surface passes false too
 *      (src/core/ControlCommandsNotes.cpp:126).
 *
 * The launch goes through the AGENT SURFACE (session.launch_slot), not through
 * SessionScheduler::requestLaunch(): the command is what publishes the cell's
 * content, and SPEC section 5 requires a capability be proved through the agent
 * surface rather than through internal APIs.
 */
#include <QtTest>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QTemporaryDir>

#include <cstdio>
#include <memory>
#include <vector>

#include "ControlRegistry.h"
#include "DummyInstrument.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "OutputSettings.h"
#include "PatternStore.h"
#include "ProjectRenderer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "SessionScheduler.h"
#include "Song.h"

using namespace lmms;

namespace
{

constexpr int kSampleRate = 44100;

//! Invoke a command through the registry, exactly as the socket does.
ControlResult run( const QString& id, const QJsonObject& args = QJsonObject() )
{
	return ControlRegistry::instance()->invoke( id, args );
}

/*! The WAV's sample payload, or an empty array when there is no `data` chunk.
 *  Searched from offset 12, so the RIFF/WAVE preamble cannot match. */
QByteArray pcmData( const QByteArray& wav )
{
	const int at = wav.indexOf( "data", 12 );
	if( at < 0 || at + 8 > wav.size() )
	{
		return QByteArray();
	}
	return wav.mid( at + 8 );
}

/*! True when every sample byte is zero.
 *
 *  Measured on the PAYLOAD, not the file: a WAV header is never all-zero bytes,
 *  so a whole-file comparison would report silence as sound. */
bool isSilent( const QByteArray& wav )
{
	const QByteArray pcm = pcmData( wav );
	if( pcm.isEmpty() )
	{
		return true;
	}
	for( const char byte : pcm )
	{
		if( byte != '\0' )
		{
			return false;
		}
	}
	return true;
}

} // namespace


class SessionPlaybackRenderTest : public QObject
{
	Q_OBJECT

private slots:
	void initTestCase()
	{
#ifdef LMMS_TEST_PLUGIN_DIR
		// The fixture needs a REAL instrument (tripleoscillator). tests/CMakeLists.txt hands this target the
		// build's plugin directory; without pointing PluginFactory at it before Engine::init scans, the
		// instrument is never found unless the caller happened to export LMMS_PLUGIN_DIR - and both render
		// cases then skipped for want of an instrument, which left most of this file unexecuted.
		qputenv( "LMMS_PLUGIN_DIR", LMMS_TEST_PLUGIN_DIR );
#endif
		Engine::init( true );
		// 1. The play-handle pool exists only if main() built it; a test binary
		//    that plays a note must build it itself.
		NotePlayHandleManager::init();
		// 2. Commands need the surface told that startup finished.
		ControlRegistry::setReady( true );
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! THE PROOF: a launched session slot renders audio where the arrangement is
	//! silent.
	void aLaunchedSlotWithContentRendersAudio()
	{
		QVERIFY2( buildFixture( /*withContent=*/true ),
			"the sounding instrument (tripleoscillator, built with this test) did not load: a failure, not a skip" );

		const QByteArray silent = render();
		QVERIFY2( !silent.isEmpty(), "the export produced no file" );
		QVERIFY2( isSilent( silent ),
			"the fixture's arrangement is not silent, so a launch cannot be what makes it sound" );

		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		const ControlResult launch = run( QStringLiteral( "session.launch_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0}} );
		QVERIFY2( launch.ok, qPrintable( launch.errorMessage ) );

		const QByteArray launched = render();

		const SessionModel& model = Engine::getSong()->sessionModel();
		const SessionSlotPlayback view = scheduler.playbackForColumn( 0 );
		std::fprintf( stderr,
			"DIAG: grid=%dx%d cell.patternId=%d empty=%d | playing=%d patternId=%d pos=%d | active=%d | patternLen=%d\n",
			model.trackCount(), model.sceneCount(),
			model.slot( 0, 0 ).patternId(), int( model.slot( 0, 0 ).isEmpty() ),
			int( view.playing ), view.patternId, int( view.positionTicks ),
			int( scheduler.trackIsSessionActive( 0 ) ),
			static_cast<int>( Engine::patternStore()->lengthOfPattern( 0 ) ) );

		QVERIFY2( scheduler.completedLaunches() > 0,
			"the launch never reached the audio thread" );
		QVERIFY2( !isSilent( launched ),
			"a launched session slot holding a pattern rendered SILENCE - the content "
			"reached the scheduler but not the output" );

		std::fprintf( stdout, "AB_EVIDENCE session-slot-silent pcm_bytes=%d\n",
			static_cast<int>( pcmData( silent ).size() ) );
		std::fprintf( stdout, "AB_EVIDENCE session-slot-launched pcm_bytes=%d\n",
			static_cast<int>( pcmData( launched ).size() ) );
		std::fflush( stdout );
	}

	//! Every quantisation name the surface accepts must survive a set/get round
	//! trip. The parser maps a name through the vocabulary list, and that list is
	//! NOT ordered by the enum's value (`four_bars` is 4 but sits third), so an
	//! index-as-value parser returns an unrelated value: "four_bars" would come
	//! back as something else entirely, and any clip set to it would silently
	//! quantise on a different grid. Proved through the surface, which is what an
	//! agent actually calls.
	void everyQuantisationNameSurvivesASetGetRoundTrip()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		QVERIFY(Track::create(Track::Type::Pattern, song) != nullptr);
		QVERIFY2( run( QStringLiteral( "session.set_grid" ),
			{{QStringLiteral( "tracks" ), 1}, {QStringLiteral( "scenes" ), 1}} ).ok,
			"session.set_grid refused" );

		const QStringList names = {QStringLiteral( "none" ),
			QStringLiteral( "1/16" ), QStringLiteral( "1/8" ),
			QStringLiteral( "1/4" ), QStringLiteral( "1/2" ),
			QStringLiteral( "bar" ), QStringLiteral( "two_bars" ),
			QStringLiteral( "four_bars" ), QStringLiteral( "8_bars" )};

		for ( const QString& name : names )
		{
			const ControlResult slot = run( QStringLiteral( "session.set_slot" ),
				{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0},
				 {QStringLiteral( "type" ), QStringLiteral( "midi" )},
				 {QStringLiteral( "pattern" ), 0},
				 {QStringLiteral( "quantisation" ), name}} );
			QVERIFY2( slot.ok, qPrintable( slot.errorMessage ) );

			const ControlResult state = run( QStringLiteral( "session.get_state" ) );
			QVERIFY( state.ok );
			QString readBack;
			for ( const QJsonValue& cell : state.result.value( QStringLiteral( "slots" ) ).toArray() )
			{
				const QJsonObject entry = cell.toObject();
				if ( entry.value( QStringLiteral( "track" ) ).toInt() == 0
					&& entry.value( QStringLiteral( "scene" ) ).toInt() == 0 )
				{
					readBack = entry.value( QStringLiteral( "quantisation" ) ).toString();
				}
			}
			QVERIFY2( readBack == name,
				qPrintable( QStringLiteral( "quantisation '%1' read back as '%2'")
					.arg( name ).arg( readBack ) ) );
		}
	}

	//! 4927: a launch whose content cannot all be queued is REFUSED, with nothing queued, instead of
	//! launching against stale or missing cell content. The queue is filled to the brim (no audio
	//! thread drains it here), the launch must say Busy and drop nothing; once drained it works.
	void aLaunchIsRefusedWhenTheQueueCannotTakeItsContent()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		QVERIFY( Track::create( Track::Type::Pattern, song ) != nullptr );
		QVERIFY( run( QStringLiteral( "session.set_grid" ),
			{{QStringLiteral( "tracks" ), 1}, {QStringLiteral( "scenes" ), 1}} ).ok );
		QVERIFY( run( QStringLiteral( "session.set_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0},
			 {QStringLiteral( "type" ), QStringLiteral( "midi" )}, {QStringLiteral( "pattern" ), 0}} ).ok );

		SessionScheduler& scheduler = song->sessionScheduler();
		SessionClockContext ctx;
		ctx.ticksPerBar = 192;
		ctx.framesPerTick = 4.0f;
		ctx.transportRunning = true;
		scheduler.processAudio( ctx, 16 );  // drain what the edits queued
		while( scheduler.commandQueueSpace() > 0 )
		{
			QVERIFY( scheduler.requestJump( 0, 0, 0 ) );
		}
		const std::uint64_t dropped = scheduler.droppedCommands();

		const ControlResult refused = run( QStringLiteral( "session.launch_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0}} );
		QVERIFY2( !refused.ok, "a launch that could not queue its content reported success" );
		QCOMPARE( refused.errorKind, ControlErrorKind::Busy );
		QCOMPARE( scheduler.droppedCommands(), dropped );

		scheduler.processAudio( ctx, 16 );
		const ControlResult accepted = run( QStringLiteral( "session.launch_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0}} );
		QVERIFY2( accepted.ok, qPrintable( accepted.errorMessage ) );
	}

	//! 4927 (review): a scene launch is checked against the requests it ISSUES - the clips it launches plus the scene
	//! marker - not against every column offered. A 60-column grid on a 40-track song with ONE clip needs three entries
	//! (its content, its press, the marker), and is refused with two free; the 18 skipped columns queue nothing.
	void aSparseSceneLaunchIsCountedByTheRequestsItIssues()
	{
		buildSparseGrid();
		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		const std::uint64_t dropped = scheduler.droppedCommands();

		fillQueueLeaving( scheduler, 2 );
		const ControlResult refused = run( QStringLiteral( "session.launch_scene" ), {{QStringLiteral( "scene" ), 0}} );
		QCOMPARE( refused.errorKind, ControlErrorKind::Busy );
		QCOMPARE( int( scheduler.commandQueueSpace() ), 2 );  // refused before anything was queued
		QCOMPARE( scheduler.droppedCommands(), dropped );

		drain( scheduler );
		fillQueueLeaving( scheduler, 3 );
		const ControlResult launched = run( QStringLiteral( "session.launch_scene" ), {{QStringLiteral( "scene" ), 0}} );
		QVERIFY2( launched.ok, qPrintable( launched.errorMessage ) );
		QCOMPARE( launched.result.value( QStringLiteral( "clips" ) ).toInt(), 1 );
		QCOMPARE( int( scheduler.commandQueueSpace() ), 0 );  // exactly the three entries it needed
		QCOMPARE( scheduler.droppedCommands(), dropped );
	}

	//! The same for a sub-scene: its empty columns and the column past the song's tracks queue nothing, and there is
	//! no scene marker. One clip needs two entries (content and press) although the sub-scene names three columns.
	void aSparseSubSceneLaunchIsCountedByTheRequestsItIssues()
	{
		buildSparseGrid();
		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		QVERIFY( run( QStringLiteral( "session.subscene_create" ),
			{{QStringLiteral( "scene" ), 0}, {QStringLiteral( "tracks" ), QJsonArray{0, 1, 50}}} ).ok );
		drain( scheduler );
		const std::uint64_t dropped = scheduler.droppedCommands();

		fillQueueLeaving( scheduler, 1 );
		QCOMPARE( run( QStringLiteral( "session.subscene_launch" ), {{QStringLiteral( "subscene" ), 0}} ).errorKind,
			ControlErrorKind::Busy );
		QCOMPARE( int( scheduler.commandQueueSpace() ), 1 );
		QCOMPARE( scheduler.droppedCommands(), dropped );

		drain( scheduler );
		fillQueueLeaving( scheduler, 2 );
		const ControlResult launched = run( QStringLiteral( "session.subscene_launch" ), {{QStringLiteral( "subscene" ), 0}} );
		QVERIFY2( launched.ok, qPrintable( launched.errorMessage ) );
		QCOMPARE( launched.result.value( QStringLiteral( "clips" ) ).toInt(), 1 );
		QCOMPARE( int( scheduler.commandQueueSpace() ), 0 );
		QCOMPARE( scheduler.droppedCommands(), dropped );
	}

	//! 4928: a stop whose press cannot be queued is REFUSED, not reported as stop_requested.
	//! The queue is filled to the brim (nothing drains it here); session.stop_slot must say so
	//! (Busy, like the 4927 launch refusal and session.record_slot's refused stop) instead of
	//! claiming a stop the scheduler dropped - the clip would keep playing on a success reply.
	//! After one period drains the queue the same stop is accepted.
	void aStopSlotIsRefusedWhenTheQueueCannotTakeIt()
	{
		buildOneCellGrid();
		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		fillQueueLeaving( scheduler, 0 );
		const std::uint64_t dropped = scheduler.droppedCommands();

		const ControlResult refused = run( QStringLiteral( "session.stop_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0}} );
		QVERIFY2( !refused.ok, "a stop that could not queue reported success" );
		QCOMPARE( refused.errorKind, ControlErrorKind::Busy );
		QCOMPARE( int( scheduler.commandQueueSpace() ), 0 );  // nothing was queued
		QCOMPARE( scheduler.droppedCommands(), dropped + 1 );  // the refused push is counted

		drain( scheduler );
		const ControlResult accepted = run( QStringLiteral( "session.stop_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0}} );
		QVERIFY2( accepted.ok, qPrintable( accepted.errorMessage ) );
		QCOMPARE( accepted.result.value( QStringLiteral( "stop_requested" ) ).toBool(), true );
	}

	//! 4928 (control): session.stop_all queues nothing - it bumps the scheduler's reset
	//! generation in one atomic increment (SessionScheduler::reset) - so a full queue
	//! cannot refuse it and it must still report success.
	void aStopAllSucceedsWhenTheQueueIsFull()
	{
		buildOneCellGrid();
		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		fillQueueLeaving( scheduler, 0 );

		const ControlResult stopped = run( QStringLiteral( "session.stop_all" ) );
		QVERIFY2( stopped.ok, qPrintable( stopped.errorMessage ) );
		QCOMPARE( stopped.result.value( QStringLiteral( "reset_requested" ) ).toBool(), true );
		drain( scheduler );
	}

	//! The control: a column taken over by a cell that holds NOTHING produces no
	//! sound.
	//!
	//! Launched through the SCHEDULER, not the command, and that is the point:
	//! `session.launch_slot` REFUSES an empty cell ("there is no clip to launch;
	//! session.set_slot defines one") - measured - so the agent surface cannot
	//! reach this state at all. The state is still reachable from the engine
	//! (SessionSchedulerRenderTest drives it the same way), and the render path
	//! must be silent in it: the take-over is real and there is nothing to play.
	void aColumnTakenOverByAnEmptyCellStaysSilent()
	{
		QVERIFY2( buildFixture( /*withContent=*/false ),
			"the sounding instrument (tripleoscillator, built with this test) did not load: a failure, not a skip" );

		const QByteArray before = render();
		QVERIFY( isSilent( before ) );

		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );

		const QByteArray after = render();
		QVERIFY2( scheduler.completedLaunches() > 0, "the launch never fired" );
		QVERIFY2( isSilent( after ),
			"a column taken over by an EMPTY cell produced sound" );
	}

private:
	static SessionClockContext testClock()
	{
		SessionClockContext ctx;
		ctx.ticksPerBar = 192;
		ctx.framesPerTick = 4.0f;
		ctx.transportRunning = true;
		return ctx;
	}

	//! The audio thread's next period, driven by hand: what the model thread queued is applied and the queue empties.
	static void drain( SessionScheduler& scheduler ) { scheduler.processAudio( testClock(), 16 ); }

	//! Fills the queue with jumps until exactly @a space entries are free (nothing drains it between the model's calls).
	static void fillQueueLeaving( SessionScheduler& scheduler, std::size_t space )
	{
		while( scheduler.commandQueueSpace() > space ) { QVERIFY( scheduler.requestJump( 0, 0, 0 ) ); }
		QCOMPARE( scheduler.commandQueueSpace(), space );
	}

	//! A 1 x 1 grid whose only cell holds pattern 0, on one pattern track. The queue is empty on return.
	static void buildOneCellGrid()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		QVERIFY( Track::create( Track::Type::Pattern, song ) != nullptr );
		QVERIFY( run( QStringLiteral( "session.set_grid" ),
			{{QStringLiteral( "tracks" ), 1}, {QStringLiteral( "scenes" ), 1}} ).ok );
		QVERIFY( run( QStringLiteral( "session.set_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0},
			 {QStringLiteral( "type" ), QStringLiteral( "midi" )}, {QStringLiteral( "pattern" ), 0}} ).ok );
		drain( song->sessionScheduler() );
	}

	//! 40 pattern tracks under a 60 x 1 grid whose only clip is column 0: the 40 columns a launch can take over, 20
	//! the song has no track for, 39 empty cells. The queue is empty on return.
	static void buildSparseGrid()
	{
		Song* song = Engine::getSong();
		song->clearProject();
		for( int i = 0; i < 40; ++i ) { QVERIFY2( Track::create( Track::Type::Pattern, song ) != nullptr, "no pattern track" ); }
		QVERIFY( run( QStringLiteral( "session.set_grid" ), {{QStringLiteral( "tracks" ), 60}, {QStringLiteral( "scenes" ), 1}} ).ok );
		QVERIFY( run( QStringLiteral( "session.set_slot" ),
			{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0},
			 {QStringLiteral( "type" ), QStringLiteral( "midi" )}, {QStringLiteral( "pattern" ), 0}} ).ok );
		drain( song->sessionScheduler() );
	}

	/*! A silent arrangement plus a pattern that does sound.
	 *
	 *  \a withContent false leaves the session cell EMPTY while still building the
	 *  sounding pattern, so the control differs from the proof in one variable.
	 *  False when no sounding instrument could be loaded. */
	bool buildFixture( bool withContent )
	{
		Song* song = Engine::getSong();
		song->clearProject();

		// 1. A silent 1-second arrangement clip: the export needs a length, and
		//    nothing else may make a sound. Integer-derived samples: all zero.
		const std::size_t frames = static_cast<std::size_t>( kSampleRate );
		std::vector<SampleFrame> data( frames );
		auto buffer = std::make_shared<const SampleBuffer>( std::move( data ), kSampleRate );

		auto* track = new SampleTrack( song );
		track->setName( QStringLiteral( "SilentArrangement" ) );
		auto* clip = new SampleClip( track );
		clip->setSampleBuffer( buffer );
		clip->movePosition( TimePos( 0 ) );
		song->updateLength();

		// 2. The pattern store's own INSTRUMENT track holds the notes, and it is
		//    what PatternStore::play() walks. (A PatternTrack is a different
		//    thing: a PatternTrack : Track in the SONG that references a pattern;
		//    it carries no instrument and no notes.)
		auto* patternTrack = dynamic_cast<InstrumentTrack*>(
			Track::create( Track::Type::Instrument, Engine::patternStore() ) );
		if( patternTrack == nullptr )
		{
			return false;
		}
		Instrument* instrument = patternTrack->loadInstrument( QStringLiteral( "tripleoscillator" ) );
		if( instrument == nullptr || dynamic_cast<DummyInstrument*>( instrument ) != nullptr )
		{
			// A missing plugin becomes a DummyInstrument, which renders silence -
			// so a silent render would prove nothing. Skip rather than pass.
			return false;
		}

		const int pattern = 0;
		Engine::patternStore()->createClipsForPattern( pattern );

		auto* patternClip = dynamic_cast<MidiClip*>( patternTrack->getClip( 0 ) );
		if( patternClip == nullptr )
		{
			return false;
		}
		// A held note over the whole bar. quant_pos FALSE - see the header note.
		patternClip->addNote( Note( TimePos( 190 ), TimePos( 0 ), 60, 100 ), false );

		// 3. The grid and the cell, through the product's own commands, so the
		//    fixture cannot set a cell the real surface would have refused.
		const ControlResult grid = run( QStringLiteral( "session.set_grid" ),
			{{QStringLiteral( "tracks" ), 1}, {QStringLiteral( "scenes" ), 1}} );
		if( !grid.ok )
		{
			std::fprintf( stderr, "session.set_grid refused: %s\n",
				qPrintable( grid.errorMessage ) );
			return false;
		}
		if( withContent )
		{
			const ControlResult slot = run( QStringLiteral( "session.set_slot" ),
				{{QStringLiteral( "track" ), 0}, {QStringLiteral( "scene" ), 0},
				 {QStringLiteral( "type" ), QStringLiteral( "midi" )},
				 {QStringLiteral( "pattern" ), pattern}} );
			if( !slot.ok )
			{
				std::fprintf( stderr, "session.set_slot refused: %s\n",
					qPrintable( slot.errorMessage ) );
				return false;
			}
		}
		return true;
	}

	//! Renders through the real export path and returns the WAV bytes.
	QByteArray render()
	{
		const QString path = m_dir.filePath( QStringLiteral( "session-playback.wav" ) );
		QFile::remove( path );

		const OutputSettings settings( kSampleRate, 192,
			OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::Stereo );
		ProjectRenderer renderer( settings, ProjectRenderer::ExportFileFormat::Wave, path );
		if( !renderer.isReady() )
		{
			return QByteArray();
		}
		renderer.startProcessing();
		renderer.wait();

		QFile file( path );
		if( !file.open( QIODevice::ReadOnly ) )
		{
			return QByteArray();
		}
		const QByteArray bytes = file.readAll();
		file.close();
		return bytes;
	}

	QTemporaryDir m_dir;
};

QTEST_GUILESS_MAIN( SessionPlaybackRenderTest )
#include "SessionPlaybackRenderTest.moc"
