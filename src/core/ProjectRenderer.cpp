/*
 * ProjectRenderer.cpp - ProjectRenderer-class for easily rendering projects
 *
 * Copyright (c) 2009 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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


#include <QFile>

#include <algorithm>
#include <atomic>

#include "ProjectRenderer.h"
#include "Song.h"
#include "PerfLog.h"
#include "LoudnessReport.h"
#include "OfflineRenderBarrier.h"

#include "AudioEngineWorkerThread.h"
#include "CrashReporter.h"
#include "AudioFileWave.h"
#include "AudioFileOgg.h"
#include "AudioFileMP3.h"
#include "AudioFileFlac.h"
#include "SurroundExport.h"


namespace lmms
{

namespace
{

//! Renders started in this process. Atomic because a render runs on its own
//! QThread while the caller may already be setting up the next one.
std::atomic<int> s_renderCount{0};

} // namespace


int ProjectRenderer::renderCount()
{
	return s_renderCount.load();
}


void ProjectRenderer::resetRenderCount()
{
	s_renderCount.store(0);
}


namespace
{

/*! Render this export's audio periods on this one thread.
 *
 * The engine hands each period's play-handles, bus effects and mixer channels to a
 * worker pool sized by QThread::idealThreadCount() - 1, so which thread runs which job
 * is a scheduling decision that varies run to run. For live playback that is the right
 * trade; for an export it is not, because a file that renders differently every time
 * cannot be mastered, delivered, or used as a behaviour-preservation reference.
 *
 * Measured on data/projects/shorties/DirtyLove.mmpz (15 LADSPA effects): three runs of
 * the pooled renderer gave three different files, while a single-threaded render of the
 * same project gave the same bytes four times out of four. See
 * docs/RENDER-DETERMINISM.md for the measurements and for the projects that are
 * unaffected either way.
 *
 * Scope: exactly the render thread's own periods. Live playback never sets this, and
 * the flag is restored even when the export aborts.
 */
class DeterministicRenderScope
{
public:
	DeterministicRenderScope()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(true);
	}

	~DeterministicRenderScope()
	{
		AudioEngineWorkerThread::setDeterministicProcessing(false);
	}

	DeterministicRenderScope(const DeterministicRenderScope&) = delete;
	DeterministicRenderScope& operator=(const DeterministicRenderScope&) = delete;
};

} // namespace


const std::array<ProjectRenderer::FileEncodeDevice, 5> ProjectRenderer::fileEncodeDevices
{

	FileEncodeDevice{ ProjectRenderer::ExportFileFormat::Wave,
		QT_TRANSLATE_NOOP( "ProjectRenderer", "WAV (*.wav)" ),
					".wav", &AudioFileWave::getInst },
	FileEncodeDevice{ ProjectRenderer::ExportFileFormat::Flac,
		QT_TRANSLATE_NOOP("ProjectRenderer", "FLAC (*.flac)"),
		".flac",
		&AudioFileFlac::getInst
	},
	FileEncodeDevice{ ProjectRenderer::ExportFileFormat::Ogg,
		QT_TRANSLATE_NOOP( "ProjectRenderer", "OGG (*.ogg)" ),
					".ogg",
#ifdef LMMS_HAVE_OGGVORBIS
					&AudioFileOgg::getInst
#else
					nullptr
#endif
									},
	FileEncodeDevice{ ProjectRenderer::ExportFileFormat::MP3,
		QT_TRANSLATE_NOOP( "ProjectRenderer", "MP3 (*.mp3)" ),
					".mp3",
#ifdef LMMS_HAVE_MP3LAME
					&AudioFileMP3::getInst
#else
					nullptr
#endif
									},
	// Insert your own file-encoder infos here.
	// Maybe one day the user can add own encoders inside the program.

	FileEncodeDevice{ ProjectRenderer::ExportFileFormat::Count, nullptr, nullptr, nullptr }

} ;

ProjectRenderer::ProjectRenderer(
	const OutputSettings& outputSettings, ExportFileFormat exportFileFormat, const QString& outputFilename)
	: QThread(Engine::audioEngine())
	, m_fileDev(nullptr)
	, m_progress(0)
	, m_abort(false)
	// The export choices this render was handed are authoritative for as long as
	// it lives: retiring the publication on destruction re-applies the newest
	// renderer that is still alive, or the pre-render selection when this was the
	// last one. Same reason as DeterministicRenderScope below: two renders of the
	// same project must not differ because of what ran in between.
	, m_renderSelection(ExportRenderSettings::publishRenderSelection(
		outputSettings.ditherMode(), outputSettings.srcQuality()))
{
	if (!m_renderSelection.srcQualityApplied)
	{
		m_refusal = QStringLiteral("The requested SRC converter could not be created.");
		return;
	}

	// 0.5.0 F7 (MX-060): a surround export the master or the format cannot carry is refused before a
	// file is opened. A stereo export is never refused, and is written with the two channels it was.
	m_refusal = surroundexport::refusal(outputSettings, exportFileFormat == ExportFileFormat::Wave);
	if (!m_refusal.isEmpty())
	{
		qWarning("Render refused: %s", qUtf8Printable(m_refusal));
		return;
	}
	m_channels = surroundexport::channelsFor(outputSettings);

	AudioFileDeviceInstantiaton audioEncoderFactory = fileEncodeDevices[static_cast<std::size_t>(exportFileFormat)].m_getDevInst;

	if (audioEncoderFactory)
	{
		bool successful = false;

		m_fileDev = audioEncoderFactory(
					outputFilename, outputSettings, static_cast<ch_cnt_t>(m_channels),
					Engine::audioEngine(), successful );
		if( !successful )
		{
			delete m_fileDev;
			m_fileDev = nullptr;
		}
	}

	if( m_channels > DEFAULT_CHANNELS && m_fileDev != nullptr )
	{
		// Allocated here, on this (control) thread, before the render: the period path only copies.
		const f_cnt_t frames = Engine::audioEngine()->framesPerPeriod();
		m_interleaved.assign(static_cast<std::size_t>(frames) * m_channels, 0.f);
		surroundexport::arm(frames);
	}

	// The loudness report is opt-in (OutputSettings::loudnessReport(), set by the
	// export dialog's checkbox or the CLI's --loudness-report). When it is off,
	// no meter is constructed and the render path is the one it always was.
	if( outputSettings.loudnessReport() && m_fileDev != nullptr )
	{
		// The frames the loop below sees are the frames the file device writes,
		// i.e. at the device's own rate (AudioFileDevice::setSampleRate()).
		m_loudnessReport = std::make_unique<LoudnessReport>(
			m_fileDev->sampleRate(), DEFAULT_CHANNELS );
	}
}




ProjectRenderer::~ProjectRenderer()
{
	// Retire this render's publication whatever route it leaves by (finish,
	// abort, or a file device that never opened). What is put back is the newest
	// renderer that is STILL ALIVE - or, when this was the last one, the selection
	// from before the first renderer published. Cluster 5239: this renderer's own
	// snapshot must not land under a renderer that outlives it.
	ExportRenderSettings::retireRenderSelection(m_renderSelection.token);
	// The render thread has finished (or never started) by now: the tap can go.
	if( !m_interleaved.empty() ) { surroundexport::disarm(); }
}




// Little help function for getting file format from a file extension
// (only for registered file-encoders).
ProjectRenderer::ExportFileFormat ProjectRenderer::getFileFormatFromExtension(
							const QString & _ext )
{
	int idx = 0;
	while( fileEncodeDevices[idx].m_fileFormat != ExportFileFormat::Count )
	{
		if( QString( fileEncodeDevices[idx].m_extension ) == _ext )
		{
			return( fileEncodeDevices[idx].m_fileFormat );
		}
		++idx;
	}

	return( ExportFileFormat::Wave ); // Default.
}




QString ProjectRenderer::getFileExtensionFromFormat(
		ExportFileFormat fmt )
{
	return fileEncodeDevices[static_cast<std::size_t>(fmt)].m_extension;
}




void ProjectRenderer::startProcessing()
{

	if( isReady() )
	{
		// Have to do audio engine stuff with GUI-thread affinity in order to
		// make slots connected to sampleRateChanged()-signals being called immediately.
		Engine::audioEngine()->setAudioDevice(m_fileDev, false);

		// Q050-484: tell the instruments on the main thread, before the render thread exists.
		Song* const song = Engine::getSong();
		emit song->exportPreparing();
		connect(this, &QThread::finished, song, &Song::exportFinished, Qt::UniqueConnection);

		start(
#ifndef LMMS_BUILD_WIN32
			QThread::HighPriority
#endif
						);

	}
}


void ProjectRenderer::run()
{
	crashreporter::installAlternateStackForCurrentThread();
	PerfLogTimer perfLog("Project Render");

	// Everything below renders on this thread alone; see DeterministicRenderScope.
	const DeterministicRenderScope deterministicRender;

	s_renderCount.fetch_add(1);
	m_renderRunCount.fetch_add(1, std::memory_order_relaxed);

	Engine::getSong()->startExport();
	// Skip first empty buffer.
	offlinerender::waitForAll();
	Engine::audioEngine()->renderNextPeriod();

	m_progress.store( 0, std::memory_order_relaxed );

	// Now start processing
	Engine::audioEngine()->startProcessing();

	bool writeFailed = false;

	// Continually track and emit progress percentage to listeners.
	while (!Engine::getSong()->isExportDone() && !m_abort)
	{
		// Q050-481.2: devices that render on threads of their own (VST2 through Carla) are waited for HERE,
		// between periods - an export has no realtime deadline, but the render period itself never waits.
		offlinerender::waitForAll();
		const auto buffer = Engine::audioEngine()->renderNextPeriod();

		// The loudness tap: measure the very block that is about to be written.
		// addBlock() only reads it (const SampleFrame*), so the bytes in the
		// file are the bytes the report measured, unaltered. Off by default.
		if (m_loudnessReport && !m_abort)
		{
			m_loudnessReport->addBlock(buffer.data(), static_cast<f_cnt_t>(buffer.size()));
		}

		const bool written = m_channels > DEFAULT_CHANNELS
			? writeSurround(buffer.data(), static_cast<f_cnt_t>(buffer.size()))
			: m_fileDev->writeBuffer(buffer.data(), buffer.size());
		if (!written)
		{
			// These bytes did not reach the file (a full disk, an unwritable path): no
			// amount of further rendering would fix that, so the render ends here and the
			// file is reported as failed - and removed - below, the way an abort is.
			writeFailed = true;
			break;
		}

		const int nprog = Engine::getSong()->getExportProgress();
		const int progress = m_progress.load( std::memory_order_relaxed );
		if (progress != nprog)
		{
			m_progress.store( nprog, std::memory_order_relaxed );
			emit progressChanged( nprog );
		}
	}

	// Notify the audio engine of the end of processing.
	Engine::audioEngine()->stopProcessing();

	Engine::getSong()->stopExport();

	perfLog.end();

	// Finalise here, on this thread, before anything reads the result: a close that
	// failed - or a header libsndfile could not write - makes the export a failed one,
	// not a finished one. (The file device's destructor would call this again later;
	// it is idempotent, and the verdict has already been taken over by writeFailed.)
	if (!m_fileDev->finishEncoding() || m_fileDev->hasWriteError()) { writeFailed = true; }
	m_writeFailed.store(writeFailed, std::memory_order_relaxed);

	// A file the export could not write completely has to be deleted: what is left
	// on disk would be a headerless or truncated file that looks like a render.
	const QString f = m_fileDev->outputFile();
	if( m_abort || writeFailed )
	{
		QFile( f ).remove();
	}
	else if( m_loudnessReport )
	{
		reportLoudness( f );
	}
}




bool ProjectRenderer::writeSurround( const SampleFrame* pair, f_cnt_t frames )
{
	const auto width = static_cast<std::size_t>(m_channels);
	frames = std::min(frames, static_cast<f_cnt_t>(m_interleaved.size() / width));
	for( f_cnt_t f = 0; f < frames; ++f )
	{
		m_interleaved[f * width] = pair[f][0];
		m_interleaved[f * width + 1] = pair[f][1];
	}
	for( int c = 2; c < m_channels; ++c )
	{
		const float* side = surroundexport::readPlane(c);
		for( f_cnt_t f = 0; f < frames; ++f ) { m_interleaved[f * width + c] = side[f]; }
	}
	return m_fileDev->writeInterleaved(m_interleaved.data(), frames);
}




void ProjectRenderer::abortProcessing()
{
	m_abort = true;
	wait();
}


void ProjectRenderer::reportLoudness( const QString& renderedFile )
{
	const QString report = m_loudnessReport->reportText( renderedFile );

	// The user-visible surface is the sidecar file beside the render (the GUI
	// shows the same text on the export dialog; the console line is a pointer to
	// both, not the only place the result exists).
	QString error;
	if( m_loudnessReport->writeSidecar( renderedFile, &error ) )
	{
		m_loudnessReportPath = m_loudnessReport->sidecarPathFor( renderedFile );
		printf( "\n%s\n", m_loudnessReport->summary().toUtf8().constData() );
		printf( "Loudness report written to %s\n", m_loudnessReportPath.toUtf8().constData() );
	}
	else
	{
		m_loudnessReportError = error;
		fprintf( stderr, "\n%s\n", m_loudnessReport->summary().toUtf8().constData() );
		fprintf( stderr, "Loudness report could not be written: %s\n", error.toUtf8().constData() );
	}
	fflush( stdout );
	fflush( stderr );

	emit loudnessReportReady( report );
}



void ProjectRenderer::updateConsoleProgress()
{
	constexpr int cols = 50;
	static int rot = 0;
	auto buf = std::array<char, 80>{};
	auto prog = std::array<char, cols + 1>{};
	const int progress = m_progress.load( std::memory_order_relaxed );

	for( int i = 0; i < cols; ++i )
	{
		prog[i] = ( i*100/cols <= progress ? '-' : ' ' );
	}
	prog[cols] = 0;

	const auto activity = "|/-\\";
	std::fill(buf.begin(), buf.end(), 0);
	std::snprintf(buf.data(), buf.size(), "\r|%s|    %3d%%   %c  ", prog.data(), progress,
							activity[rot] );
	rot = ( rot+1 ) % 4;

	fprintf( stderr, "%s", buf.data() );
	fflush( stderr );
}


} // namespace lmms
