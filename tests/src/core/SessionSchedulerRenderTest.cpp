/*
 * SessionSchedulerRenderTest.cpp - Session View behaviour-preservation proof
 *                                 (task #595)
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

//! Three renders of the same fixture song through the real export path
//! (ProjectRenderer, the code `lmms render` uses), each hashed and printed as
//! evidence:
//!
//!   1. nothing launched            -> byte-identical across runs, and
//!      byte-identical to the render of the same song with the feature off
//!      (the OFF build has no session code at all, so that is the same claim).
//!   2. a Trigger launch on track 0 -> MUST differ: the launched clip takes the
//!      track over (SPEC-zene-studio A1) and its arrangement content stops.
//!      "differs" is not enough on its own (BUG 9, cluster new-p14-306): a
//!      launch that only silences the arrangement track also differs, so one
//!      case gives the cell deterministic audio of its own and asserts that
//!      audio is IN the render.
//!   3. a Gate press+release        -> MUST be byte-identical to (1): the
//!      trigger was released before its grid line, so nothing ever launched.
//!      This is the control that shows (2) is caused by the *launch firing*,
//!      not by the mere fact that a request was made.
//!
//! Evidence format matches MixerAbRegressionTest: one AB_EVIDENCE line per
//! render on stdout, so the hashes can be pasted into the report.

#include <QtTest>

#include <QCryptographicHash>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <thread>
#include <type_traits>
#include <vector>

#include "AudioEngine.h"
#include "Engine.h"
#include "AllocationProbe.h"
#include "LinkRealtimeProbe.h"
#include "OutputSettings.h"
#include "ProjectRenderer.h"
#include "SampleBuffer.h"
#include "SampleClip.h"
#include "SampleFrame.h"
#include "SampleTrack.h"
#include "SessionAudioCells.h"
#include "SessionScheduler.h"
#include "Song.h"

using namespace lmms;

namespace
{

//! 1 second at the rate the fixture is built for; short enough to keep the
//! test quick, long enough to be a whole bar of song at the default tempo.
constexpr int kSampleRate = 44100;

//! Frames of the launched cell's audio the render is searched for. Long enough
//! that no other signal can carry the same sequence of signs by accident
//! (2^-64), short enough to survive a launch that fires late in the render.
constexpr std::size_t kMarkerFrames = 64;

QString sha256( const QByteArray& data )
{
	return QString::fromLatin1(
		QCryptographicHash::hash( data, QCryptographicHash::Sha256 ).toHex() );
}

void printEvidence( const char* label, const QByteArray& data )
{
	std::fprintf( stdout, "AB_EVIDENCE %s bytes=%d sha256=%s\n",
		label, static_cast<int>( data.size() ), qPrintable( sha256( data ) ) );
	std::fflush( stdout );
}

/*! The audio the launched SESSION CELL holds: deterministic +-0.25, one value
 *  per frame, from a fixed LCG. Only the ORDER OF SIGNS is used below, so the
 *  measurement survives any positive gain the mixer applies; the sequence is
 *  the cell's own, distinct from the arrangement clip's own pattern. */
std::vector<SampleFrame> cellAudio()
{
	constexpr unsigned kStep = 1103515245u;
	constexpr unsigned kIncrement = 12345u;
	std::vector<SampleFrame> frames( static_cast<std::size_t>( kSampleRate ) );
	unsigned state = 0x1234567u;
	for( SampleFrame& frame : frames )
	{
		state = state * kStep + kIncrement;  // unsigned: wraps the same way everywhere
		const float value = ( ( state >> 16 ) & 1u ) != 0 ? 0.25f : -0.25f;
		frame[0] = value;
		frame[1] = -value;
	}
	return frames;
}

//! The sign of the first @a count frames' LEFT channel: +1, -1, or 0.
std::vector<int> signsOf( const std::vector<SampleFrame>& frames, std::size_t count )
{
	const std::size_t end = std::min( count, frames.size() );
	std::vector<int> signs;
	signs.reserve( end );
	for( std::size_t f = 0; f < end; ++f )
	{
		signs.push_back( frames[f][0] > 0.0f ? 1 : ( frames[f][0] < 0.0f ? -1 : 0 ) );
	}
	return signs;
}

/*! The WAV's sample payload (the `data` chunk's bytes), or an empty array when
 *  there is none. Searched from offset 12, so the RIFF/WAVE preamble - which
 *  contains no `data` - cannot match.
 *
 *  The size type is taken from QByteArray::size() itself: Qt 5 returns int and
 *  takes int in mid() (qbytearray.h), Qt 6 returns and takes qsizetype. That
 *  keeps std::min's two arguments identical on both versions - the mixed
 *  qsizetype/int call did not deduce on Qt 5 (ci-compile) - and leaves mid()
 *  without a narrowing conversion on either. */
QByteArray pcmData( const QByteArray& wav )
{
	const int at = wav.indexOf( "data", 12 );
	if( at < 0 || at + 8 > wav.size() )
	{
		return QByteArray();
	}
	const auto* bytes = reinterpret_cast<const uchar*>( wav.constData() + at + 4 );
	const auto declared = static_cast<decltype( wav.size() )>( qFromLittleEndian<quint32>( bytes ) );
	const auto available = wav.size() - ( at + 8 );
	return wav.mid( at + 8, std::min( declared, available ) );
}

/*! True when the WAV holds no audio above zero.
 *
 *  Measured on the PAYLOAD, not the file: a silent render still carries a valid
 *  RIFF header, so comparing the whole file against zero bytes reports silence
 *  as sound. Same helper SessionPlaybackRenderTest and SessionTransitionsTest
 *  carry; it reuses this file's pcmData(), which bounds the payload by the
 *  data chunk's declared size. */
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

//! The sign of every frame's LEFT channel of the fixture's 16-bit stereo WAV:
//! +1, -1, or 0. The export is always Depth16Bit/Stereo (see render()). */
std::vector<int> leftSigns( const QByteArray& wav )
{
	const QByteArray pcm = pcmData( wav );
	const int frames = static_cast<int>( pcm.size() / 4 );  // 2 bytes per sample, 2 channels
	std::vector<int> signs;
	signs.reserve( static_cast<std::size_t>( frames ) );
	for( int f = 0; f < frames; ++f )
	{
		const auto* sample = reinterpret_cast<const uchar*>( pcm.constData() + f * 4 );
		const auto value = static_cast<qint16>( qFromLittleEndian<quint16>( sample ) );
		signs.push_back( value > 0 ? 1 : ( value < 0 ? -1 : 0 ) );
	}
	return signs;
}

//! Offset of the first frame at which @a file carries @a marker as consecutive
//! frames, or -1 when it does not.
long firstSignRun( const std::vector<int>& file, const std::vector<int>& marker )
{
	if( marker.empty() || file.size() < marker.size() )
	{
		return -1;
	}
	const auto at = std::search( file.begin(), file.end(), marker.begin(), marker.end() );
	return at == file.end() ? -1 : static_cast<long>( at - file.begin() );
}

} // namespace


class SessionSchedulerRenderTest : public QObject
{
	Q_OBJECT

private slots:
	void progressStorageIsAtomic()
	{
		QVERIFY(( std::is_same_v<decltype(ProjectRenderer::m_progress), std::atomic<int>> ));
	}

	void initTestCase()
	{
		Engine::init( true );
		// The dummy device thread renders in the background; this test drives
		// the export synchronously through ProjectRenderer, so stop it.
		Engine::audioEngine()->audioDev()->stopProcessing();
	}

	//! A stopped Song still reaches followLinkSession() once per real render
	//! period. Its first call must only read the follower pointer; the follower
	//! must have been constructed during main-thread Song setup.
	void stoppedPeriodDoesNotAllocateOnRenderThread()
	{
		Song* song = Engine::getSong();
		QVERIFY(!song->isPlaying());
		const std::thread::id mainThread = std::this_thread::get_id();
		std::thread::id renderThread;
		std::uint64_t allocations = 0;
		std::thread renderer([&] {
			renderThread = std::this_thread::get_id();
			allocations = test::link::allocationsDuring([&] {
				Engine::audioEngine()->renderNextPeriod();
			});
		});
		renderer.join();

		QVERIFY(renderThread != mainThread);
		qInfo("stopped render period allocations=%llu",
			static_cast<unsigned long long>(allocations));
		QCOMPARE(allocations, std::uint64_t{0});
	}

	void cleanupTestCase()
	{
		Engine::destroy();
	}

	//! Determinism and non-silence first: without those, the sensitivity
	//! control below would prove nothing.
	void renderWithNothingLaunchedIsByteIdenticalAcrossRuns()
	{
		buildFixture();
		const QByteArray first = render();
		const QByteArray second = render();

		QVERIFY2( !first.isEmpty(), "the export produced no file" );
		QVERIFY2( !isSilent( first ), "the render is silent" );
		QVERIFY2( first == second, "two renders of the same song differ" );

		printEvidence( "no-launch-run1", first );
		printEvidence( "no-launch-run2", second );
	}

	//! The control on the silence assertion above: an all-zero clip renders
	//! silence that still carries a valid WAV header, and the check has to say
	//! so. Comparing the whole file against zero bytes - what this file did
	//! before - cannot: the RIFF header is never zero.
	void silenceIsMeasuredOnTheAudioNotTheHeader()
	{
		buildFixture( false, /*silent=*/true ); // an all-zero clip: nothing sounds
		const QByteArray silent = render();
		const QByteArray pcm = pcmData( silent );

		QVERIFY2( !silent.isEmpty(), "the export produced no file" );
		QVERIFY2( !pcm.isEmpty(), "the export carries no data chunk" );
		qInfo( "silent render bytes=%d pcm=%d", static_cast<int>( silent.size() ),
			static_cast<int>( pcm.size() ) );
		QVERIFY2( isSilent( silent ), "an all-zero clip was reported as audio above zero" );
		QVERIFY2( silent != QByteArray( silent.size(), '\0' ),
			"the header alone makes a silent render differ from zero bytes, so the "
			"whole-file comparison this test replaced could never fail" );
	}

	//! The sensitivity control: launching a clip on the song's only track must
	//! change the render. If this passes while nothing changes, the engine is
	//! not connected to the audio path at all.
	void launchedClipChangesTheRender()
	{
		buildFixture();
		const QByteArray before = render();

		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );

		const QByteArray after = render();
		printEvidence( "launched-trigger", after );

		QVERIFY2( scheduler.completedLaunches() > 0,
			"the launch never reached the audio thread" );
		QVERIFY2( before != after,
			"a launched session clip did not change the render - the scheduler is "
			"not driving the audio path" );
	}

	//! BUG 9 (cluster new-p14-306): the launched cell HOLDS audio of its own,
	//! and that audio has to be in the render. "before != after" cannot say
	//! that: a launch that only takes the arrangement track over changes the
	//! bytes while the session clip renders nothing - the state
	//! SessionPlaybackRenderTest::aColumnTakenOverByAnEmptyCellStaysSilent
	//! measures as silence.
	void launchedCellAudioIsInTheRender()
	{
		buildFixture( /*withSessionAudio=*/true );
		const QByteArray before = render();

		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Trigger, LaunchQuantisation::Bar ) );

		const QByteArray after = render();
		printEvidence( "launched-cell-audio", after );

		const long at = cellAudioFrame( after );
		std::fprintf( stdout, "AB_EVIDENCE launched-cell-audio first_frame=%ld\n", at );
		std::fflush( stdout );

		QVERIFY2( scheduler.completedLaunches() > 0,
			"the launch never reached the audio thread" );
		QVERIFY2( cellAudioFrame( before ) < 0,
			"the never-launched render already carries the cell's audio, so finding "
			"it after a launch would prove nothing" );
		QVERIFY2( at >= 0,
			"the launched session cell's own audio is not in the render - the launch "
			"silenced the arrangement track without rendering the clip" );
		QVERIFY2( before != after,
			"a launched session clip did not change the render" );
	}

	//! The control on the control: a Gate trigger released before its grid line
	//! never starts, so the render must be exactly the one with no launch at
	//! all. This separates "the launch fired" from "a request was made".
	void gateReleasedBeforeTheBoundaryLeavesTheRenderUnchanged()
	{
		buildFixture();
		const QByteArray before = render();

		SessionScheduler& scheduler = Engine::getSong()->sessionScheduler();
		// Both commands are drained in the same audio period, so the release
		// cancels the pending launch before the clock reaches its grid line.
		QVERIFY( scheduler.requestLaunch( 0, 0, LaunchMode::Gate, LaunchQuantisation::Bar ) );
		QVERIFY( scheduler.requestRelease( 0, 0, LaunchMode::Gate, LaunchQuantisation::Bar ) );

		const QByteArray after = render();
		printEvidence( "gate-cancelled", after );

		QVERIFY2( scheduler.completedLaunches() == 0u,
			"a cancelled Gate launch started anyway" );
		QVERIFY2( before == after,
			"a cancelled launch changed the render - the track was taken over "
			"without the clip ever starting" );
	}

private:
	/*! One plugin-free arrangement: a sample track whose clip carries an
	 *  in-memory, deterministic stereo buffer. No instrument plugin, no file,
	 *  so the fixture cannot depend on what is loadable in the test
	 *  environment.
	 *
	 *  @a withSessionAudio also gives the launched session cell audio of its
	 *  own: the content a cell publishes (`publishSlotContent`, an AUDIO cell's
	 *  shape: patternId -1 WITH its clip) and the renderer such a column gets
	 *  on a sample track (sessionaudio::prepare's ensureHandle,
	 *  src/core/SessionAudioCells.cpp:241) - so a launch renders the clip
	 *  instead of only silencing the track. With @a silent the arrangement's
	 *  same buffer is all zero: a render that must not contain any audio. */
	void buildFixture( bool withSessionAudio = false, bool silent = false )
	{
		Song* song = Engine::getSong();
		song->clearProject();

		const std::size_t frames = static_cast<std::size_t>( kSampleRate );
		std::vector<SampleFrame> data( frames );
		for( std::size_t f = 0; f < frames; ++f )
		{
			// Integer-derived, so the bits are identical on every platform.
			const float value = silent ? 0.0f
				: static_cast<float>( ( f * 7 ) % 101 - 50 ) / 128.0f;
			data[f][0] = value;
			data[f][1] = -value;
		}
		auto buffer = std::make_shared<const SampleBuffer>( std::move( data ), kSampleRate );

		auto* track = new SampleTrack( song );
		track->setName( QStringLiteral( "SessionRenderFixture" ) );
		auto* clip = new SampleClip( track );
		clip->setSampleBuffer( buffer );
		clip->movePosition( TimePos( 0 ) );

		if( withSessionAudio )
		{
			addSessionCellAudio( *song, track );
		}

		song->updateLength();
	}

	//! Publishes the cell's audio and gives its column the renderer that plays
	//! it. Model thread, the same two steps publishSessionCell() takes.
	void addSessionCellAudio( Song& song, SampleTrack* track )
	{
		std::vector<SampleFrame> audio = cellAudio();
		m_cellSigns = signsOf( audio, kMarkerFrames );
		m_cell = std::make_shared<const SampleBuffer>( std::move( audio ), kSampleRate );
		QVERIFY( song.sessionScheduler().publishSlotContent(
			0, 0, -1, 0, false, 0, m_cell.get() ) );
		QVERIFY( Engine::audioEngine()->addPlayHandle( new SessionCellPlayHandle( track ) ) );
	}

	//! Where in @a wav the launched cell's own audio starts: the first offset
	//! at which the render carries the first kMarkerFrames frames' signs of its
	//! clip, in order, or -1 when the cell's audio is not in the render at all.
	long cellAudioFrame( const QByteArray& wav ) const
	{
		return firstSignRun( leftSigns( wav ), m_cellSigns );
	}

	//! Renders the current song through the real export path and returns the
	//! bytes of the written WAV file.
	QByteArray render()
	{
		const QString path = m_dir.filePath( QStringLiteral( "session-render.wav" ) );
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
	//! The launched cell's clip and the sign sequence the render is searched
	//! for. The clip outlives every fixture: the scheduler's content table and
	//! its renderer name it until the next clearProject() resets them.
	std::shared_ptr<const SampleBuffer> m_cell;
	std::vector<int> m_cellSigns;
};

QTEST_GUILESS_MAIN( SessionSchedulerRenderTest )
#include "SessionSchedulerRenderTest.moc"
