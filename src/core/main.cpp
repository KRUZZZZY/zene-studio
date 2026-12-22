/*
 * main.cpp - just main.cpp which is starting up app...
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 * Copyright (c) 2012-2013 Paul Giblock    <p/at/pgiblock.net>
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

#include "lmmsconfig.h"
#include "lmmsversion.h"
#include "versioninfo.h"

#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QTimer>
#include <QTranslator>
#include <QApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QTextStream>
#include <QThread>
#include <QUrl>

#ifdef LMMS_BUILD_WIN32
#include <fcntl.h>  // _O_BINARY, for the byte-exact stdout of --dump/--compress
#include <io.h>     // _setmode, _fileno
#include <windows.h>
#endif

#ifdef LMMS_HAVE_PROCESS_H
#include <process.h>
#endif

#ifdef LMMS_HAVE_UNISTD_H
#include <unistd.h>
#endif

#ifdef LMMS_HAVE_SYS_PRCTL_H
#include <sys/prctl.h>
#endif

#include <csignal>  // To register the signal handler
#include <cstdlib>  // std::getenv (the GUI-exit test seam below)

#include "MainApplication.h"
#include "CrashReporter.h"
#include "CrashReporterModules.h"
#include "SafeStart.h"
#include "SelfProcess.h"
#include "Appearance.h"
#include "PluginWindowPlatform.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "NotePlayHandle.h"
#include "embed.h"
#include "AudioDevice.h"
#include "AudioEngine.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "Hardware.h"
#include "ImportFilter.h"
#include "MainWindow.h"
#include "PluginQuarantineMenu.h"
#include "SafeStartPrompt.h"
#include "MainWindowGeometry.h"
#include "MixHelpers.h"
#include "Mixer.h"
#include "OutputSettings.h"
#include "ProjectContainer.h"
#include "ProjectRecovery.h"
#include "RecordingRecoveryMenu.h"
#include "ProjectRenderer.h"
#include "MasteringJob.h"
#include "MasteringReport.h"
#include "RenderManager.h"
#include "Song.h"
#include "SurroundExport.h"
#include "ScriptConsole.h"
#include "ScriptEngine.h"
#include "ControlRegistry.h"
#include "ControlRenderOptions.h"
#include "ControlServer.h"
#include "EngineServe.h"
#include "UnattendedRun.h"

#include <memory>

#ifdef LMMS_DEBUG_FPE
#include <fenv.h> // For feenableexcept
#include <execinfo.h> // For backtrace and backtrace_symbols_fd
#include <unistd.h> // For STDERR_FILENO
#endif


#ifdef LMMS_DEBUG_FPE
void sigfpeHandler(int signum)
{

	// Get a back trace
	void *array[10];
	size_t size;

	// get void*'s for all entries on the stack
	size = backtrace(array, 10);

	backtrace_symbols_fd(array, size, STDERR_FILENO);

	// cleanup and close up stuff here
	// terminate program

	exit(signum);
}
#endif

static inline QString baseName( const QString & file )
{
	return QFileInfo( file ).absolutePath() + "/" +
			QFileInfo( file ).completeBaseName();
}


#ifdef LMMS_BUILD_WIN32
// Workaround for old MinGW
#ifdef __MINGW32__
extern "C" _CRTIMP errno_t __cdecl freopen_s(FILE** _File,
	const char *_Filename, const char *_Mode, FILE *_Stream);
#endif

// For qInstallMessageHandler
void consoleMessageHandler(QtMsgType type,
	const QMessageLogContext &context, const QString &msg)
{
    QByteArray localMsg = msg.toLocal8Bit();
    fprintf(stderr, "%s\n", localMsg.constData());
}
#endif // LMMS_BUILD_WIN32

// The `--dump` and `--compress` verbs are byte transports: what they write to
// stdout must be exactly the bytes they were handed, because `--dump`'s output
// is the document `--compress` frames and a v1 round trip has to be the
// identity. The Windows CRT opens stdout in TEXT mode instead, where every '\n'
// becomes "\r\n". Measured in CI on msvc-x64 (run 35653413479, 2026-09-21):
// `--dump` printed 179 bytes where the same source prints 173 on POSIX - one
// '\r' per line - and the frame `--compress` wrote failed zlib's own stream
// check with "invalid literal/lengths set", while every POSIX job stayed green.
// Both verbs put stdout in binary mode before their first write; on POSIX there
// is no translation to switch off.
#ifdef LMMS_BUILD_WIN32
static void binaryStdout()
{
	_setmode( _fileno( stdout ), _O_BINARY );
}
#else
static inline void binaryStdout() {}
#endif


/*! GUI-exit test seam (ControlAbsentSocket): when ZENE_GUI_EXIT_SEAM_DIR is set
 *  to a directory, pause here - the caller places this immediately AFTER
 *  Engine::stopAudioEngine() and BEFORE `delete app` in main()'s GUI exit path -
 *  record whether the audio device was still running at this exact point in
 *  <dir>/after-audio-stop, and wait until <dir>/release appears (bounded at
 *  120 s so a died test driver cannot park a real shutdown forever). Unset, this
 *  is a single getenv at process exit and nothing else. The test reads the
 *  record while the process is paused at this synchronisation point, which
 *  makes the audio-stop ordering a deterministic assertion instead of a
 *  teardown race that only sometimes crashes. Runs on the main thread during
 *  shutdown; nothing here runs on the audio thread. */
static void pauseAtGuiExitSeam()
{
	const char * seamDir = std::getenv( "ZENE_GUI_EXIT_SEAM_DIR" );
	if( seamDir == nullptr || seamDir[0] == '\0' )
	{
		return;
	}
	const QString dir = QString::fromLocal8Bit( seamDir );
	lmms::AudioEngine * engine = lmms::Engine::audioEngine();
	const bool audioRunning = engine != nullptr && engine->audioDev() != nullptr &&
			engine->audioDev()->isRunning();
	QFile marker( dir + "/after-audio-stop" );
	if( marker.open( QIODevice::WriteOnly | QIODevice::Text ) )
	{
		marker.write( audioRunning ? "audio-device-running=1\n" : "audio-device-running=0\n" );
		marker.close();
	}
	const QString release = dir + "/release";
	for( int waitedMs = 0; waitedMs < 120000 && !QFile::exists( release ); waitedMs += 5 )
	{
		QThread::msleep( 5 );
	}
}


inline void loadTranslation( const QString & tname,
	const QString & dir = lmms::ConfigManager::inst()->localeDir() )
{
	auto t = new QTranslator(QCoreApplication::instance());
	QString name = tname + ".qm";

	if (t->load(name, dir))
	{
		QCoreApplication::instance()->installTranslator(t);
	}
}




void printVersion( char *executableName )
{
	printf("Zene Studio %s\n(%s %s, Qt %s, %s)\n\n"
		"Build options:\n%s\n\n"
		"Copyright (c) %s\n\n"
		"This program is free software; you can redistribute it and/or\n"
		"modify it under the terms of the GNU General Public\n"
		"License as published by the Free Software Foundation; either\n"
		"version 2 of the License, or (at your option) any later version.\n\n"
		"Try \"%s --help\" for more information.\n\n", LMMS_VERSION,
		LMMS_BUILDCONF_PLATFORM, LMMS_BUILDCONF_MACHINE, QT_VERSION_STR, LMMS_BUILDCONF_COMPILER_VERSION, LMMS_BUILD_OPTIONS,
		LMMS_PROJECT_COPYRIGHT, executableName);
}




void printHelp()
{
	printf( "Zene Studio %s\n"
		"Copyright (c) %s\n\n"
		"Usage: zene [global options...] [<action> [action parameters...]]\n\n"
		"Actions:\n"
		"  <no action> [options...] [<project>]  Start Zene Studio in normal GUI mode\n"
		"  dump <in>                             Dump XML of compressed file <in>\n"
		"  compress <in>                         Compress file <in>\n"
		"  render <project> [options...]         Render given project file\n"
		"  rendertracks <project> [options...]   Render each track to a different file\n"
		"  exportstems <project> [options...]    Export each track as its own stem file\n"
		"  master <project> [options...]         Render the mix once, then write a\n"
		"                                        set of mastered candidates\n"
		"  upgrade <in> [out]                    Upgrade file <in> and save as <out>\n"
		"                                        Standard out is used if no output file\n"
		"                                        is specified\n"
		"  makebundle <in> [out]                 Make a project bundle from the project\n"
		"                                        file <in> saving the resulting bundle\n"
		"                                        as <out>\n"
		"\nGlobal options:\n"
		"      --allowroot                Bypass root user startup check (use with\n"
		"          caution).\n"
		"  -c, --config <configfile>      Get the configuration from <configfile>\n"
		"  -h, --help                     Show this usage information and exit.\n"
		"  -v, --version                  Show version information and exit.\n"
		"\nOptions if no action is given:\n"
		"      --geometry <geometry>      Specify the size and position of\n"
		"          the main window\n"
		"          geometry is <xsizexysize+xoffset+yoffsety>.\n"
		"      --import <in> [-e]         Import MIDI or Hydrogen file <in>.\n"
		"          If -e is specified zene exits after importing the file.\n"
		"\nOptions for \"render\", \"rendertracks\" and \"exportstems\":\n"
		"  -a, --float                    Use 32bit float bit depth\n"
		"      --capture-channel <id>     Write mixer channel <id>'s output before\n"
		"          its fader instead of the master (the bus-freeze render)\n"
		"  -b, --bitrate <bitrate>        Specify output bitrate in KBit/s\n"
		"          Default: 160.\n"
		"      --bit-depth <bits>         Bit depth of the render: 16 (default),\n"
		"          24 or 32. 32 is the same as --float, which stays the\n"
		"          switch it always was.\n"
		"      --channels <mode>          'stereo' (default; a surround master is\n"
		"          folded with the ITU-R BS.775 downmix) or 'surround': one WAV\n"
		"          channel per speaker of the surround master (6 for 5.1, 8 for\n"
		"          7.1, WAVE_FORMAT_EXTENSIBLE). \"render\" and WAV only; refused\n"
		"          on a stereo master and with --loudness-report\n"
		"  -f, --format <format>         Specify format of render-output where\n"
		"          Format is either 'wav', 'flac', 'ogg' or 'mp3'.\n"
		"      --compression <level>      FLAC compression: 0 (fastest) to 8 (smallest).\n"
		"          Default: 5\n"
		"  -l, --loop                     Render as a loop\n"
		"      --loop-repeats <count>     Play the project's loop section, or the range\n"
		"          given, <count> times. Default: 1\n"
		"      --loudness-report          Also measure the render and write an\n"
		"          EBU R128 loudness report beside it\n"
		"          (<output>.loudness.txt); measure-only, the audio is\n"
		"          byte-identical to a render without this option\n"
		"      --dither                   Add TPDF dither before quantisation in\n"
		"          the integer WAV depths (16/24 bit). OFF by default: the\n"
		"          bundled projects render byte-identically without it. The\n"
		"          dither is deterministic, so a dithered render is still\n"
		"          reproducible\n"
		"      --dither-mode <m>          'off', 'tpdf' (what --dither selects) or\n"
		"          'noise_shaped': TPDF plus error-feedback noise shaping, which\n"
		"          moves the noise out of the band hearing is most sensitive to\n"
		"          (16-bit WAV; a 24-bit render uses plain TPDF)\n"
		"      --src-quality <q>          Sample-rate-conversion converter for the\n"
		"          render: 'linear' (default, the converter the engine has always\n"
		"          used), 'sinc_fastest', 'sinc_medium' or 'sinc_best'\n"
		"  -m, --mode                     Stereo mode used for MP3 export\n"
		"          Possible values: s, j, m\n"
		"            s: Stereo\n"
		"            j: Joint Stereo\n"
		"            m: Mono\n"
		"          Default: j\n"
		"  -o, --output <path>            Render into <path>\n"
		"          For \"render\", provide a file path\n"
		"          For \"rendertracks\", provide a directory path (required)\n"
		"          For \"exportstems\", provide a directory path (required)\n"
		"          If not specified, render will overwrite the input file\n"
		"      --tail-bars <bars>         Bars rendered past the project end so an\n"
		"          effect tail is not truncated. Default: 1 (the whole-project\n"
		"          render's convention). \"exportstems\" only.\n"
		"  -p, --profile <out>            Dump profiling information to file <out>\n"
		"      --run-script <file>        Run the Lua script <file> headless and exit\n"
		"          Prints the script's LuaLog output to stdout\n"
		"      --control-socket <path>    Listen for agent JSON-RPC commands on the\n"
		"          AF_UNIX socket <path>, or on the named pipe <path> on Windows\n"
		"          (\\\\.\\pipe\\<name>). Opt-in; off unless given.\n"
		"      --engine                   Run the engine alone: the control socket and\n"
		"          no interface, until control.quit or SIGTERM. Needs --control-socket.\n"
		"      --editors                  With --engine: plug-in editor windows may open\n"
		"          (an X11 display is needed; without one the engine starts without them).\n"
		"  -s, --samplerate <samplerate>  Specify output samplerate in Hz\n"
		"          Range: 44100 (default) to 192000\n"
		"          Possible values: 1, 2, 4, 8\n"
		"          Default: 2\n"
		"      --range-start <ticks>      Render only the span of the song from\n"
		"      --range-end <ticks>        <ticks> up to (but not including)\n"
		"          <ticks>: a time range instead of the whole project, which\n"
		"          is what a selection render is. Both are required together\n"
		"          and the span is rendered EXACTLY - no tail bar and no loop\n"
		"          repetition - so \"render what I selected\" is the audio of\n"
		"          the same span of a whole-project render.\n"
		"\nOptions for \"master\":\n"
		"  -o, --output <dir>             Directory the candidates are written into\n"
		"          Required: a candidate set is several files, never one\n"
		"  -f, --format <format>          Format of the candidates; wave-1 mastering\n"
		"          writes wav only\n"
		"  -s, --samplerate <samplerate>  Specify output samplerate in Hz\n"
		"  -a, --float                    Use 32bit float bit depth\n"
		"  -b, --bitrate <bitrate>        Accepted and ignored by \"master\" (wav)\n"
		"      --report <path>            Also write the run's measurements to <path>\n"
		"          as a JSON document: one row per candidate with its\n"
		"          LUFS-I, short-term maximum, measured true peak, crest\n"
		"          and the verdict against its own named target. The\n"
		"          printed table is unchanged\n"
		"      --genre <genre>            Label recorded in the --report document; one of\n"
		"          the genres mastering.list_candidates publishes. A label only:\n"
		"          it changes no measurement and picks, grades or reorders no candidate\n"
		"      --delivery-target <target> Label recorded in the --report document; one of\n"
		"          the delivery_targets mastering.list_candidates publishes. A label\n"
		"          only, as above\n\n",
		LMMS_VERSION, LMMS_PROJECT_COPYRIGHT );
}




void fileCheck( QString &file )
{
	QFileInfo fileToCheck( file );

	if( !fileToCheck.size() )
	{
		printf( "The file %s does not have any content.\n",
				file.toUtf8().constData() );
		exit( EXIT_FAILURE );
	}
	else if( fileToCheck.isDir() )
	{
		printf( "%s is a directory.\n",
				file.toUtf8().constData() );
		exit( EXIT_FAILURE );
	}
}

int usageError(const QString& message)
{
	// The refusal goes to stderr DIRECTLY, not through qCritical: where the toolchain's Qt
	// writes its log to the system journal rather than to stderr (stderr is not a console
	// there), the qCritical is swallowed and the operator is left with a non-zero exit and
	// no word about the option that caused it - Qt 6.12 on this box printed nothing for
	// `zene render -o out.wav --channels 9.1`. Every other CLI refusal in this file prints
	// the same way, and for the same reason.
	fprintf( stderr, "\n%s.\n\nTry \"%s --help\" for more information.\n\n",
			message.toUtf8().constData(), qApp->arguments()[0].toUtf8().constData() );
	return EXIT_FAILURE;
}

int noInputFileError()
{
	return usageError( "No input file specified" );
}


// Safe-start mode (docs/FEATURE-LIST-0.3.0.md row 77, board task #666): after a
// session that did not exit cleanly, the next launch loads with THIRD-PARTY
// plugin instances skipped, and this is the OFFER of the normal start. Where
// there is a window to carry it, the offer is ONE non-modal startup notice
// (gui::showSafeStartNotice, the MissingDevicesNotice pattern), shown once the
// main window is up and before any project is loaded, so its answer is in effect
// for that load. Being non-modal it never holds the startup path still, so an
// unattended run (--control-socket, or no display) gets the same notice - and the
// offer is also on stderr for a launch with no window at all, and on the control
// surface (safestart.get_state carries it and whether the notice was shown, and
// safestart.acknowledge accepts the normal start). GUI SWEEP gui-1129: before
// this, the stderr line was the only offer a person ever got.
void announceSafeStart( bool mayPrompt )
{
	if( !lmms::safestart::safeStartActive() )
	{
		return;
	}
	// Where there is a window, the notice IS the offer: on screen while the project
	// loads, its two buttons are the session switch, and nothing waits for a click
	// before app->exec() - which is why an agent instance gets it too. The stderr
	// lines below are the offer for a launch with no window at all. Only the GUI
	// startup point shows it: the marker is read twice on purpose (before and after
	// GuiApplication may create the working directory), and ONE notice is the
	// contract.
	if( mayPrompt && lmms::gui::getGUI() != nullptr )
	{
		lmms::gui::showSafeStartNotice( lmms::gui::getGUI()->mainWindow() );
		return;
	}
	fprintf( stderr, "Safe-start mode: the previous session did not exit cleanly, so this "
		"launch skips THIRD-PARTY plugin instances (the engine's dummy plugin stands in for "
		"each one). Accept the normal start with safestart.acknowledge - the NEXT launch loads "
		"them again - or clear the marker with safestart.clear.\n" );
	const lmms::safestart::SessionRecord previous = lmms::safestart::lastSession();
	if( !previous.projectPath.empty() )
	{
		fprintf( stderr, "Safe-start mode: the project that was open was %s\n",
			previous.projectPath.c_str() );
	}
}


// Q050-049: the safe-start marker names the plug-in the previous session died inside.
// A human gets ONE prompt; an unattended run (nobody can answer a modal before
// app->exec()) gets the offer on stderr and in safestart.get_state's crash_suspect.
void offerCrashQuarantineIfNamed( bool mayPrompt )
{
	const lmms::safestart::ActivePlugin suspect = lmms::safestart::crashSuspect();
	if( !suspect.present )
	{
		return;
	}
	if( !mayPrompt || lmms::isUnattendedRun() )
	{
		fprintf( stderr, "Safe-start mode: the previous session died while %s the plug-in %s. "
			"Quarantine it with plugin.scan_cache_quarantine_add (safestart.get_state carries "
			"crash_suspect).\n", suspect.phase == "scan" ? "scanning" : "instantiating",
			suspect.file.c_str() );
		fflush( stderr );
		return;
	}
	lmms::gui::offerCrashQuarantine();
}


// Offer a crash report left by an earlier session, if one is pending. This is the
// whole reporting UX: the user is given the file path and can attach it to a bug
// report by hand.  Nothing is sent anywhere.
//
// The box is a question for a human and it runs BEFORE app->exec(): in an
// unattended run (--control-socket, or no display at all) nobody can click it, so
// Qt parks the startup path in a nested event loop - the instance then answers
// control.ping with engine_ready=false forever (setReady() is below this call),
// every engine command is the typed 'busy' refusal, and a control.quit is answered
// and then dies on the shutdown guard ten seconds later. So ask only when a human
// is actually there; otherwise make the same offer on stderr, where the log and
// the operator can see it, and treat that as the one offer - exactly what the
// headless (coreOnly) path above already does. The file itself stays put so it can
// still be attached by hand, and crash.list_reports still reports it.
void offerPendingCrashReport()
{
	if( !lmms::crashreporter::hasPendingReport() )
	{
		return;
	}
	if( lmms::isUnattendedRun() )
	{
		fprintf( stderr, "A crash report from an earlier session is pending: %s\n",
			lmms::crashreporter::pendingReportPath().c_str() );
		fflush( stderr );
		lmms::crashreporter::acknowledgePendingReport();
		return;
	}

	using namespace lmms::gui;

	const QString reportPath = QString::fromStdString(
		lmms::crashreporter::pendingReportPath() );
	QMessageBox crashBox;
	crashBox.setWindowTitle( MainWindow::tr( "Crash report" ) );
	crashBox.setIcon( QMessageBox::Warning );
	crashBox.setWindowIcon( lmms::embed::getIconPixmap( "icon_small" ) );
	crashBox.setTextFormat( Qt::PlainText );
	crashBox.setText( MainWindow::tr( "The previous session ended "
		"unexpectedly and Zene Studio saved a crash report." ) );
	crashBox.setInformativeText( MainWindow::tr( "Zene Studio never "
		"sends anything on its own. To report this crash, attach the "
		"file below to your bug report.\n\n%1" ).arg( reportPath ) );
	auto keepReport = crashBox.addButton(
		MainWindow::tr( "Keep report" ), QMessageBox::AcceptRole );
	auto openFolder = crashBox.addButton(
		MainWindow::tr( "Open folder" ), QMessageBox::ActionRole );
	auto discardReport = crashBox.addButton(
		MainWindow::tr( "Discard" ), QMessageBox::DestructiveRole );
	crashBox.setDefaultButton( keepReport );
	crashBox.exec();
	if( crashBox.clickedButton() == discardReport )
	{
		lmms::crashreporter::discardPendingReport();
	}
	else
	{
		if( crashBox.clickedButton() == openFolder )
		{
			QDesktopServices::openUrl( QUrl::fromLocalFile(
				QFileInfo( reportPath ).absolutePath() ) );
		}
		lmms::crashreporter::acknowledgePendingReport();
	}
}


// Print one line per candidate: the three BS.1770-4 readings the task asks for,
// the verdict against that candidate's named target, and the file it was written
// to. Nothing here ranks the candidates or picks one - that is not measured.
//
// The printer itself MOVED to src/core/MasteringReport.cpp (printMasteringReport),
// beside the JSON document this action can write with --report: the two shapes of
// one report live in one translation unit, and this inherited file's line ratchet
// is not grown by a second copy. Behaviour is unchanged.


// Cluster 502: the project a headless control-socket instance starts with.
// The caller has already run Engine::init( true ), so this is the same load
// the --run-script branch does, plus the GUI branch's unattended recovery
// default: an explicit file wins, then an import, then the recovery file
// THIS session owns (nobody can answer the recovery prompt here, so take
// its default answer and say so), else a new project from the template.
// The GUI's "open last project" preference is deliberately not read: a
// socket instance starts the project it was asked for, deterministically.
static void loadHeadlessControlProject( const QString & fileToLoad,
	const QString & fileToImport, bool exitAfterImport )
{
	if( !fileToLoad.isEmpty() )
	{
		lmms::Engine::getSong()->loadProject( fileToLoad );
		lmms::crashreporter::setProjectPath(
			lmms::Engine::getSong()->projectFileName().toStdString() );
		lmms::safestart::setProjectPath(
			lmms::Engine::getSong()->projectFileName().toStdString() );
		return;
	}
	if( !fileToImport.isEmpty() )
	{
		lmms::ImportFilter::import( fileToImport, lmms::Engine::getSong() );
		if( exitAfterImport )
		{
			QTimer::singleShot( 0, qApp, &QCoreApplication::quit );
		}
		return;
	}
	const QString recoveryFile = lmms::ConfigManager::inst()->recoveryFile();
	const lmms::ProjectRecovery::RecoveryDecision recoveryDecision =
			lmms::ProjectRecovery::decideRecovery(
				lmms::ProjectRecovery::readRecoveryInfo( recoveryFile ), fileToLoad );
	if( recoveryDecision.offered() )
	{
		lmms::Engine::getSong()->loadProject( recoveryFile );
		lmms::crashreporter::setProjectPath(
			lmms::Engine::getSong()->projectFileName().toStdString() );
		lmms::safestart::setProjectPath(
			lmms::Engine::getSong()->projectFileName().toStdString() );
		fprintf( stderr, "main: unattended run: recovering %s without the "
			"\"Project recovery\" prompt (the prompt's default answer)\n",
			qPrintable( recoveryFile ) );
		return;
	}
	lmms::Engine::getSong()->createNewProject();
}


int main( int argc, char * * argv )
{
	using namespace lmms;

	bool coreOnly = false;
	bool serveEditors = false;  // --editors (Q050-522, EngineServe.h)
	bool fullscreen = true;
	bool exitAfterImport = false;
	bool allowRoot = false;
	bool renderLoop = false;
	int renderLoopRepeats = 1;  // --loop-repeats
	QString renderOptionError;
	bool renderTracks = false;
	bool renderStems = false;
	int stemTailBars = 1;
	bool stemTailBarsSpecified = false;
	// The render RANGE (feature row 71, "selection to audio"): the span of ticks
	// the render is limited to, or -1 for "the whole project" - which is what
	// every render this product has produced so far rendered. Both ends are
	// required together and are applied through the engine's OWN bounded render
	// (Song::setRenderBetweenMarkers with the timeline's loop points, the path
	// the GUI's "render between loop markers" checkbox drives), so a ranged
	// render and a whole-project render are the same renderer over a different
	// span rather than two renderers.
	tick_t renderRangeBegin = -1;
	tick_t renderRangeEnd = -1;
	// Q050-124: the mixer channel (stable id) a bus-freeze render writes in place of the master; -1 = the master.
	int captureChannelId = -1;
	bool mastering = false;
	// The machine-readable half of `master`: the JSON document the control
	// surface's mastering.run reads back from the child process it starts. Empty
	// unless the caller asks for it, so the CLI's printed output is unchanged.
	QString masteringReportPath;
	// The run's choice labels (--genre, --delivery-target): recorded in the --report
	// document, never used to pick, grade or reorder a candidate.
	QString masteringGenre;
	QString masteringDeliveryTarget;
	// Whether the --report option was GIVEN, which is a different fact from
	// the path it carries: `--report ''` gives an empty path, and that is a
	// refusal, not a request for no report. The first parsing stage records
	// it, because the second stage's actions (upgrade, makebundle, dump,
	// compress) return from there and would never see the option.
	bool reportGiven = false;
	// Whether the path the --report option carries is empty (the option was
	// given without one, or with an empty one).
	bool reportPathEmpty = true;
	// Whether --genre or --delivery-target was GIVEN, and which one named it: like
	// --report, a choice only `master` reads is refused before any other action runs.
	bool masteringChoiceGiven = false;
	const char* masteringChoiceFlag = "--genre";
	// One flag for "the user gave -o": the stem export's directory check and the
	// mastering job's candidate-directory check read the same fact. The two lanes
	// named it differently (outputSpecified / outputGiven); merge train 3C keeps
	// this single name so there is one place that sets it.
	bool outputGiven = false;
	// Cluster 502: whether a headless --control-socket start (no display to
	// build a GUI on) forces the core-only application below. Decided after
	// the first scan, before any application exists.
	bool controlSocketGiven = false;
	bool headlessControlSocket = false;
	// Carries the exit code of whichever headless action ran - the Lua script or
	// the mastering job. The process returns it in place of the event loop's.
	int headlessExitCode = EXIT_SUCCESS;
	QString fileToLoad, fileToImport, renderOut, profilerOutputFile, configFile,
			scriptFile, controlSocket;

	// first of two command-line parsing stages
	for (int i = 1; i < argc; ++i)
	{
		QString arg = argv[i];

		if (arg == "--config" || arg == "-c")
		{
			// Qt reads the interface scale before QApplication exists. Remember
			// the selected file in this pass so Appearance can read its ui/scale;
			// stage two still validates the option and loads the complete config.
			if (i + 1 < argc) { configFile = QString::fromLocal8Bit(argv[++i]); }
		}
		else if (arg == "--help" || arg == "-h")
		{
			printHelp();
			return EXIT_SUCCESS;
		}
		else if (arg == "--version" || arg == "-v")
		{
			printVersion(argv[0]);
			return EXIT_SUCCESS;
		}
		else if (arg == "render" || arg == "--render" || arg == "-r" )
		{
			coreOnly = true;
		}
		else if (arg == "rendertracks" || arg == "--rendertracks")
		{
			coreOnly = true;
			renderTracks = true;
		}
		else if (arg == "exportstems" || arg == "--exportstems")
		{
			coreOnly = true;
			renderStems = true;
		}
		else if (arg == "master" || arg == "--master")
		{
			// Offline auto-mastering: the mix is rendered once and every
			// candidate branches off that render (task #610, wave 1).
			coreOnly = true;
			mastering = true;
		}
		else if (arg == "--run-script")
		{
			// Scripts always run headless; the script's LuaLog output goes to
			// stdout and the process exit code reports success.
			coreOnly = true;
		}
		else if (arg == "--engine")
		{
			// Serve mode (Q050-517, EngineServe.h): the engine with no interface of its own.
			coreOnly = true;
			lmms::setEngineServe( true );
		}
		else if (arg == "--editors")
		{
			serveEditors = true;
		}
		else if (arg == "--control-socket")
		{
			// Cluster 502: noted in THIS stage because it chooses the
			// application type below, before the socket option is parsed
			// in stage two. The value is consumed so a path that reads
			// like an action keyword is not taken for that action.
			// Whether it also starts WITHOUT the GUI (no display to
			// build one on) is decided just before the application is
			// constructed, from the environment - see
			// decideControlSocketHeadless in UnattendedRun.
			controlSocketGiven = true;
			if (i + 1 < argc) { ++i; }
		}
		else if (arg == "--report")
		{
			// The report option belongs to "master" alone, so this stage - the
			// one that runs before ANY action - is where it is noticed. The
			// value belongs to the option, so it is consumed here as well: a
			// path that reads like an action keyword ("master") must not be
			// taken for that action.
			reportGiven = true;
			++i;
			reportPathEmpty = ( i >= argc ) || QString::fromLocal8Bit( argv[i] ).isEmpty();
		}
		else if (arg == "--genre" || arg == "--delivery-target")
		{
			// Stage-1 record only (see reportGiven): the option's value is consumed here too.
			masteringChoiceGiven = true;
			masteringChoiceFlag = ( arg == "--genre" ) ? "--genre" : "--delivery-target";
			if( i + 1 < argc ) { ++i; }
		}
		else if (arg == "--allowroot")
		{
			allowRoot = true;
		}
		else if (arg == "--geometry" || arg == "-geometry")
		{
			if (arg == "--geometry") { argv[i]++; } // Delete the first "-" so Qt recognize the option
			// option -geometry is filtered by Qt later,
			// so we need to check its presence now to
			// determine, if the application should run in
			// fullscreen mode (default, no -geometry given).
			fullscreen = false;
		}
	}

#ifdef LMMS_DEBUG_FPE
	// Enable exceptions for certain floating point results
	// FE_UNDERFLOW is disabled for the time being
	feenableexcept( FE_INVALID   |
			FE_DIVBYZERO |
			FE_OVERFLOW  /*|
			FE_UNDERFLOW*/);

	// Install the trap handler
	// register signal SIGFPE and signal handler
	signal(SIGFPE, sigfpeHandler);
#endif
	signal(SIGINT, gui::GuiApplication::sigintHandler);

#ifdef LMMS_BUILD_WIN32
	// Don't touch redirected streams here
	// GetStdHandle should be called before AttachConsole
	HANDLE hStdIn = GetStdHandle(STD_INPUT_HANDLE);
	HANDLE hStdOut = GetStdHandle(STD_OUTPUT_HANDLE);
	HANDLE hStdErr = GetStdHandle(STD_ERROR_HANDLE);
	FILE *fIn, *fOut, *fErr;
	// Enable console output if available
	if (AttachConsole(ATTACH_PARENT_PROCESS))
	{
		if (!hStdIn)
		{
			freopen_s(&fIn, "CONIN$", "r", stdin);
		}
		if (!hStdOut)
		{
			freopen_s(&fOut, "CONOUT$", "w", stdout);
		}
		if (!hStdErr)
		{
			freopen_s(&fErr, "CONOUT$", "w", stderr);
		}
	}
	// Make Qt's debug message handlers work
	qInstallMessageHandler(consoleMessageHandler);
#endif

#if defined(LMMS_HAVE_SYS_PRCTL_H) && defined(PR_SET_CHILD_SUBREAPER)
	// Set the "child subreaper" attribute so that plugin child processes remain as lmms'
	// children even when some wrapper process exits, as it may happen with wine
	if (prctl(PR_SET_CHILD_SUBREAPER, 1))
	{
		perror("prctl(PR_SET_CHILD_SUBREAPER)");
	}
#endif

	// initialize memory managers
	NotePlayHandleManager::init();

	// initialize RNG
	srand( getpid() + time( 0 ) );

	disableDenormals();

#if !defined(LMMS_BUILD_WIN32) && !defined(LMMS_BUILD_HAIKU)
	if ( ( getuid() == 0 || geteuid() == 0 ) && !allowRoot )
	{
		printf( "Zene Studio cannot be run as root.\nUse \"--allowroot\" to override.\n\n" );
		return EXIT_FAILURE;
	}
#endif

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
	// High-DPI scaling is always enabled in Qt >= 6.0
	QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
#endif

	// The --report path belongs to "master": the report is the machine-readable
	// half of that action's measurements, and no other action writes one. An
	// ordinary command that accepted the option would store the path and then
	// ignore it - the action would succeed and the requested report would never
	// appear, which a caller cannot detect.
	//
	// The refusal is here, before the second parsing stage and before the
	// application exists, because that stage's actions (upgrade, makebundle,
	// dump, compress) return from it: a --report they never looked at would be
	// accepted and then ignored, and the action would have run already. The
	// order of the arguments does not matter - the first stage saw the option
	// wherever it stood.
	//
	// The message goes to stderr DIRECTLY, not through usageError()'s Qt
	// message handler: where the toolchain's Qt writes its log to the system
	// journal rather than to stderr (stderr is not a console there), the
	// qCritical is swallowed and the operator is left with a non-zero exit and
	// no word about the option that caused it. The other CLI refusals in this
	// file (dump:, compress:, master:, the control socket) print the same way.
	if( reportGiven )
	{
		if( !mastering )
		{
			fprintf( stderr, "\n--report is only valid with master.\n\nTry \"%s --help\" for more "
				"information.\n\n", argv[0] );
			return EXIT_FAILURE;
		}
		if( reportPathEmpty )
		{
			fprintf( stderr, "\nNo report path specified.\n\nTry \"%s --help\" for more "
				"information.\n\n", argv[0] );
			return EXIT_FAILURE;
		}
	}
	// --genre / --delivery-target: the same defect class as --report. Only master reads
	// these labels, so any other action would succeed and silently ignore them.
	if( masteringChoiceGiven && !mastering )
	{
		fprintf( stderr, "\n%s is only valid with master.\n\nTry \"%s --help\" for more "
			"information.\n\n", masteringChoiceFlag, argv[0] );
		return EXIT_FAILURE;
	}

	// Cluster 502: `--control-socket` on a machine with no display must not
	// construct the GUI. MainApplication is a QApplication, and on the
	// xcb/wayland platform with neither DISPLAY nor WAYLAND_DISPLAY set Qt
	// aborts ("could not connect to display") at its construction - before
	// stage two parses the socket option, so the socket never becomes
	// usable. A named displayless platform (offscreen/minimal/vnc) and a
	// present display both keep the GUI start exactly as before; only the
	// no-display socket start goes core-only, like render/--run-script.
	// Serve mode has no GUI to leave out and chooses its own application (EngineServe.h).
	if( controlSocketGiven && !lmms::isEngineServe() && lmms::controlSocketStartsHeadless( argc, argv ) )
	{
		headlessControlSocket = true;
		coreOnly = true;
		lmms::setAgentInstance( true );
		fprintf( stderr, "control socket: no display detected; starting "
			"without a GUI (core only) so the socket can be served headlessly\n" );
	}

	// 0.5.0 L14 (WF-131): the interface scale the user chose; Qt reads it only before the application exists.
	if (!coreOnly) { lmms::appearance::applyStoredScale(configFile); }
	// Q050-502: plug-in editors embed only in X11 windows, so a Wayland desktop runs the GUI on XWayland
	// unless the user chose a platform (include/PluginWindowPlatform.h). Qt reads it only before the application exists.
	if (!coreOnly)
	{
		const QString platformNote = pluginwindow::describe(pluginwindow::chooseStartupPlatform(argc, argv));
		if (!platformNote.isEmpty()) { fprintf(stderr, "%s\n", qPrintable(platformNote)); }
	}

	if( serveEditors && !lmms::isEngineServe() )
	{
		fprintf( stderr, "\n--editors is only valid with --engine.\n\nTry \"%s --help\" for more information.\n\n", argv[0] );
		return EXIT_FAILURE;
	}
	QCoreApplication * app = lmms::isEngineServe() ? engineserve::createApplication( argc, argv, serveEditors ) :
			coreOnly ? new QCoreApplication( argc, argv ) : new gui::MainApplication(argc, argv);

	OutputSettings os(44100, 160, OutputSettings::BitDepth::Depth16Bit, OutputSettings::StereoMode::JointStereo);
	ProjectRenderer::ExportFileFormat eff = ProjectRenderer::ExportFileFormat::Wave;

	// second of two command-line parsing stages
	for( int i = 1; i < argc; ++i )
	{
		QString arg = argv[i];

		if (arg == "upgrade" || arg == "--upgrade" || arg  == "-u")
		{
			++i;

			if( i == argc )
			{
				return noInputFileError();
			}


			DataFile dataFile( QString::fromLocal8Bit( argv[i] ) );

			if( argc > i+1 ) // output file specified
			{
				dataFile.writeFile( QString::fromLocal8Bit( argv[i+1] ) );
			}
			else // no output file specified; use stdout
			{
				QTextStream ts( stdout );
				dataFile.write( ts );
				fflush( stdout );
			}

			return EXIT_SUCCESS;
		}
		else if (arg == "makebundle")
		{
			++i;

			if (i == argc)
			{
				return noInputFileError();
			}

			DataFile dataFile(QString::fromLocal8Bit(argv[i]));

			if (argc > i+1) // Project bundle file name given
			{
				printf("Making bundle\n");
				dataFile.writeFile(QString::fromLocal8Bit(argv[i+1]), true);
				return EXIT_SUCCESS;
			}
			else
			{
				return usageError("No project bundle name given");
			}
		}
		else if( arg == "--allowroot" )
		{
			// Ignore, processed earlier
#ifdef LMMS_BUILD_WIN32
			if( allowRoot )
			{
				printf( "\nOption \"--allowroot\" will be ignored on this platform.\n\n" );
			}
#endif

		}
		else if( arg == "dump" || arg == "--dump" || arg  == "-d" )
		{
			++i;

			if( i == argc )
			{
				return noInputFileError();
			}


			QFile f( QString::fromLocal8Bit( argv[i] ) );
			// An input this process could not read is REFUSED, not answered with
			// the empty document a failed read leaves behind: `--dump` on a
			// missing file printed one bare newline and returned EXIT_SUCCESS,
			// which is the one answer a caller cannot detect (the same shape the
			// v2 refusal below exists to end).
			if( !f.open( QIODevice::ReadOnly ) )
			{
				fprintf( stderr, "dump: %s: %s\n", argv[i],
					f.errorString().toUtf8().constData() );
				return EXIT_FAILURE;
			}
			const QByteArray stored = f.readAll();
			if( lmms::projectcontainer::isContainer( stored ) )
			{
				// A `.mmpz` v2 container is a ZIP, and qUncompress() answers one
				// with an empty string - which this verb then printed as a bare
				// newline while returning EXIT_SUCCESS (measured 2026-09-21: one
				// byte of stdout, exit 0). A script reading that stdout got an
				// empty document and a zero exit, so the container is refused by
				// name instead.
				//
				// Refused rather than rendered on purpose: what --dump prints is
				// the document's XML, and this build cannot yet reassemble one
				// from a container's entries - the skeleton's shape is the
				// writer's to define and no writer emits v2 yet
				// (ProjectContainer.h:138-154).
				fprintf( stderr, "%s is a .mmpz v2 container (a ZIP of the document's "
					"sections); --dump does not read one. Use --dump on a v1 .mmpz "
					"or on a .mmp.\n", argv[i] );
				return EXIT_FAILURE;
			}
			// qUncompress() answers an empty string for input it cannot decode,
			// and an empty document is not a document: refusing here is what
			// keeps a corrupt or truncated file from reading as a successful
			// dump of an empty project.
			const QByteArray d = qUncompress( stored );
			if( d.isEmpty() )
			{
				fprintf( stderr, "dump: %s is not a compressed project document\n",
					argv[i] );
				return EXIT_FAILURE;
			}
			binaryStdout();
			// The document IS the output: the bytes are written as they are and
			// nothing is appended to them. printf("%s\n") added a newline of its
			// own, so `--compress` then `--dump` returned one byte more than it
			// was given and the v1 round trip was not the identity (cluster
			// new-p12-122). A document that ends in '\n' keeps that '\n' because
			// it is one of the document's bytes, not one the writer adds.
			fwrite( d.constData(), sizeof( char ), d.size(), stdout );

			return EXIT_SUCCESS;
		}
		else if( arg == "compress" || arg == "--compress" )
		{
			++i;

			if( i == argc )
			{
				return noInputFileError();
			}

			QFile f( QString::fromLocal8Bit( argv[i] ) );
			// This verb is a WRITER: framing the zero bytes a failed read leaves
			// behind would emit a valid-looking empty stream on stdout, so an
			// input that did not open is refused instead.
			if( !f.open( QIODevice::ReadOnly ) )
			{
				fprintf( stderr, "compress: %s: %s\n", argv[i],
					f.errorString().toUtf8().constData() );
				return EXIT_FAILURE;
			}
			const QByteArray stored = f.readAll();
			// cluster new-p12-123: a zero-byte input is the same empty document a
			// failed read would have left behind, and the sibling `--dump` refuses
			// one by design - qUncompress() answers an empty string both for an
			// empty document and for a payload it cannot decode, so the reader
			// cannot tell a legitimate one apart (the `--dump` branch above). Framing it
			// here wrote a four-byte stream nothing in this build reads back
			// (measured 2026-12-04: stdout 4 bytes, exit 0; `--dump` on it exit 1),
			// so the writer refuses first, like the container refusal below.
			if( stored.isEmpty() )
			{
				fprintf( stderr, "compress: %s is empty; there is no project "
					"document to frame.\n", argv[i] );
				return EXIT_FAILURE;
			}
			if( lmms::projectcontainer::isContainer( stored ) )
			{
				// Compressing a v2 container wraps a ZIP inside v1's qCompress
				// frame: the result is neither format, and nothing reads it back
				// (measured 2026-09-21 - the output's inflated body begins
				// PK\x03\x04). Silent downgrade replaced with a refusal by name.
				fprintf( stderr, "%s is already a .mmpz v2 container (a ZIP of the "
					"document's sections); refusing to wrap it in a v1 frame.\n",
					argv[i] );
				return EXIT_FAILURE;
			}
			QByteArray d = qCompress( stored ) ;
			binaryStdout();
			fwrite( d.constData(), sizeof(char), d.size(), stdout );

			return EXIT_SUCCESS;
		}
		else if( arg == "render" || arg == "--render" || arg == "-r" ||
			arg == "rendertracks" || arg == "--rendertracks" ||
			arg == "exportstems" || arg == "--exportstems" ||
			arg == "master" || arg == "--master" )
		{
			++i;

			if( i == argc )
			{
				return noInputFileError();
			}


			fileToLoad = QString::fromLocal8Bit( argv[i] );
			renderOut = fileToLoad;
		}
		else if( arg == "--loop" || arg == "-l" )
		{
			renderLoop = true;
		}
		else if( readRenderOptionFlag( argc, argv, &i, &os, &renderLoopRepeats, &renderOptionError ) )
		{
			if( !renderOptionError.isEmpty() ) { return usageError( renderOptionError ); }
		}
		else if( arg == "--output" || arg == "-o" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No output file specified" );
			}

			outputGiven = true;
			renderOut = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--tail-bars" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No tail length specified" );
			}

			bool ok = false;
			const int bars = QString( argv[i] ).toInt( &ok );
			if( !ok || bars < 0 )
			{
				return usageError( QString( "Invalid tail length %1" ).arg( argv[i] ) );
			}
			stemTailBars = bars;
			stemTailBarsSpecified = true;
		}
		else if( arg == "--range-start" || arg == "--range-end" )
		{
			// The two ends of the render range, in ticks. Named separately rather
			// than as one "a,b" value so a caller that gets one of them wrong is
			// told which one, and so the control surface can pass the tick the
			// transport reports without reformatting it.
			++i;

			if( i == argc )
			{
				return usageError( QString( "No tick position given for %1" ).arg( arg ) );
			}

			bool ok = false;
			const int ticks = QString( argv[i] ).toInt( &ok );
			if( !ok || ticks < 0 )
			{
				return usageError( QString( "Invalid tick position %1" ).arg( argv[i] ) );
			}

			if( arg == "--range-start" )
			{
				renderRangeBegin = ticks;
			}
			else
			{
				renderRangeEnd = ticks;
			}
		}
		else if( arg == "--bit-depth" )
		{
			// The integer bit depths, so a stored export preset's depth can reach
			// the render. --float (-a) stays the 32-bit switch it always was.
			++i;

			if( i == argc )
			{
				return usageError( "No bit depth specified" );
			}

			QString const depth( argv[i] );

			if( depth == "16" )
			{
				os.setBitDepth( OutputSettings::BitDepth::Depth16Bit );
			}
			else if( depth == "24" )
			{
				os.setBitDepth( OutputSettings::BitDepth::Depth24Bit );
			}
			else if( depth == "32" )
			{
				os.setBitDepth( OutputSettings::BitDepth::Depth32Bit );
			}
			else
			{
				return usageError( QString( "Invalid bit depth %1" ).arg( argv[i] ) );
			}
		}
		else if( arg == "--report" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No report path specified" );
			}

			masteringReportPath = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--genre" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No genre specified" );
			}

			masteringGenre = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--delivery-target" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No delivery target specified" );
			}

			masteringDeliveryTarget = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--format" || arg == "-f" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No output format specified" );
			}


			const QString ext = QString( argv[i] );

			if( ext == "wav" )
			{
				eff = ProjectRenderer::ExportFileFormat::Wave;
			}
#ifdef LMMS_HAVE_OGGVORBIS
			else if( ext == "ogg" )
			{
				eff = ProjectRenderer::ExportFileFormat::Ogg;
			}
#endif
#ifdef LMMS_HAVE_MP3LAME
			else if( ext == "mp3" )
			{
				eff = ProjectRenderer::ExportFileFormat::MP3;
			}
#endif
			else if (ext == "flac")
			{
				eff = ProjectRenderer::ExportFileFormat::Flac;
			}
			else
			{
				return usageError( QString( "Invalid output format %1" ).arg( argv[i] ) );
			}
		}
		else if( arg == "--samplerate" || arg == "-s" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No samplerate specified" );
			}


			sample_rate_t sr = QString( argv[i] ).toUInt();
			if( sr >= 44100 && sr <= 192000 )
			{
				os.setSampleRate(sr);
			}
			else
			{
				return usageError( QString( "Invalid samplerate %1" ).arg( argv[i] ) );
			}
		}
		else if( arg == "--bitrate" || arg == "-b" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No bitrate specified" );
			}


			int br = QString( argv[i] ).toUInt();

			if( br >= 64 && br <= 384 )
			{
				os.setBitrate(br);
			}
			else
			{
				return usageError( QString( "Invalid bitrate %1" ).arg( argv[i] ) );
			}
		}
		else if( arg == "--mode" || arg == "-m" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No stereo mode specified" );
			}

			QString const mode( argv[i] );

			if( mode == "s" )
			{
				os.setStereoMode(OutputSettings::StereoMode::Stereo);
			}
			else if( mode == "j" )
			{
				os.setStereoMode(OutputSettings::StereoMode::JointStereo);
			}
			else if( mode == "m" )
			{
				os.setStereoMode(OutputSettings::StereoMode::Mono);
			}
			else
			{
				return usageError( QString( "Invalid stereo mode %1" ).arg( argv[i] ) );
			}
		}
		else if( arg =="--float" || arg == "-a" )
		{
			os.setBitDepth(OutputSettings::BitDepth::Depth32Bit);
		}
		else if( arg == "--capture-channel" )
		{
			// Q050-124: BounceInPlace::renderBus's child - the bus's pre-fader output instead of the master.
			++i;
			bool ok = false;
			captureChannelId = i < argc ? QString::fromLocal8Bit( argv[i] ).toInt( &ok ) : -1;
			if( !ok || captureChannelId < 0 )
			{
				return usageError( "--capture-channel takes a mixer channel id" );
			}
		}
		else if( arg == "--loudness-report" )
		{
			// Ask the render for an EBU R128 loudness report: the measured
			// values are printed to stdout and written beside the render as
			// <output>.loudness.txt. Measure-only; the audio is unchanged.
			// Set process-wide as well as on `os`, exactly as --dither does:
			// ExportRenderSettings is what export.get_settings reads and what
			// export.set_loudness_report writes, so the CLI flag and the
			// control surface must not disagree about the current selection.
			os.setLoudnessReport(true);
			ExportRenderSettings::setLoudnessReport(true);
		}
		else if( arg == "--channels" )
		{
			// 0.5.0 F7 (MX-060): a surround master written as it is (include/SurroundExport.h).
			++i;
			OutputSettings::ChannelMode mode = OutputSettings::ChannelMode::Stereo;
			if( i == argc || !surroundexport::channelModeFromName( argv[i], &mode ) )
			{
				return usageError( "--channels takes 'stereo' or 'surround'" );
			}
			os.setChannelMode( mode );
		}
		else if( arg == "--dither" )
		{
			// TPDF dither in the integer WAV depths (include/ExportDither.h).
			// OFF unless this flag - or export.set_dither over the control
			// socket - asks for it, because this release's reproducibility
			// claim is byte-identical renders. It is set on `os` (the settings
			// this render was handed) AND process-wide, because the control
			// surface reads the process-wide selection.
			os.setDither(true);
			ExportRenderSettings::setDither(true);
		}
		else if( arg == "--dither-mode" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No dither mode specified" );
			}

			DitherMode mode = DitherMode::Off;
			if( !ditherModeFromName( argv[i], &mode ) )
			{
				return usageError( QString( "Invalid dither mode %1 (expected off, tpdf or "
					"noise_shaped)" ).arg( argv[i] ) );
			}
			os.setDitherMode( mode );
			ExportRenderSettings::setDitherMode( mode );
		}
		else if( arg == "--src-quality" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No SRC quality specified" );
			}

			SrcQuality quality = SrcQuality::Linear;
			if( !srcQualityFromName( argv[i], &quality ) )
			{
				return usageError( QString( "Invalid SRC quality %1 (expected linear, "
					"sinc_fastest, sinc_medium or sinc_best)" ).arg( argv[i] ) );
			}
			os.setSrcQuality( quality );
			if (!ExportRenderSettings::setSrcQuality(quality))
			{
				return usageError("The requested SRC converter could not be created");
			}
		}
		else if( arg == "--import" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No file specified for importing" );
			}

			fileToImport = QString::fromLocal8Bit( argv[i] );

			// exit after import? (only for debugging)
			if( QString( argv[i + 1] ) == "-e" )
			{
				exitAfterImport = true;
				++i;
			}
		}
		else if( arg == "--profile" || arg == "-p" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No profile specified" );
			}


			profilerOutputFile = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--config" || arg == "-c" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No configuration file specified" );
			}

			configFile = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--run-script" )
		{
			++i;

			if( i == argc )
			{
				return usageError( "No Lua script specified" );
			}

			scriptFile = QString::fromLocal8Bit( argv[i] );
		}
		else if( arg == "--control-socket" )
		{
			// Opt-in agent control socket (SPEC-zene-studio.md A12). Off unless
			// this flag is given; the socket is AF_UNIX, mode 0600, local only -
			// on Windows it is a named pipe (\\.\pipe\<name>), which is local
			// only too (CODE-9, docs/CONTROL-NAMED-PIPE.md).
			++i;

			if( i == argc )
			{
				return usageError( "No control socket path specified" );
			}

			controlSocket = QString::fromLocal8Bit( argv[i] );
			// An empty path is this option's MISSING value, not "no socket
			// requested": the flag below turns agent mode on, and the server is
			// created only for a non-empty path, so accepting one would leave an
			// instance that believes it is agent-driven with no socket to drive
			// it. Printed directly, like the --report refusal above and the
			// listen failure below: usageError()'s qCritical is swallowed where
			// Qt logs to the journal instead of stderr, and a refusal the caller
			// cannot see is the defect this check exists to end.
			if( controlSocket.isEmpty() )
			{
				fprintf( stderr, "\nNo control socket path specified.\n\nTry \"%s --help\" for "
					"more information.\n\n", argv[0] );
				return EXIT_FAILURE;
			}
			// Mark the whole process as agent-driven before the GUI or the
			// engine exists: from here on no modal dialog may be opened, and
			// the commands that raise one answer with a typed result instead
			// (task #625, SPEC A13).
			lmms::setAgentInstance( true );
		}
		else if( arg != "--engine" && arg != "--editors" )  // taken by the first stage
		{
			if( argv[i][0] == '-' )
			{
				return usageError( QString( "Invalid option %1" ).arg( argv[i] ) );
			}
			fileToLoad = QString::fromLocal8Bit( argv[i] );
		}
	}

	// `--tail-bars` feeds exportStems() only, so accepting it for another action
	// would silently drop it. Refuse it before the project is loaded or an
	// output is opened, including the explicit zero that still names the option.
	if( stemTailBarsSpecified && !renderStems )
	{
		return usageError( "--tail-bars is only valid for exportstems" );
	}

	// Test file argument before continuing
	if( !fileToLoad.isEmpty() )
	{
		fileCheck( fileToLoad );
	}
	else if( !fileToImport.isEmpty() )
	{
		fileCheck( fileToImport );
	}

	// A candidate set is several files; scattering them beside the project by
	// default is never what the user meant, so "master" requires -o.
	if( mastering && !outputGiven )
	{
		return usageError( "No output directory specified for master (use -o)" );
	}

	// A per-track render is several files too, written INTO a directory. Without
	// -o the project's own path stood in for that directory, so the render asked
	// for "<project>.mmp/<n>_<track>.wav" and died on the write error instead of
	// saying what was missing. Refused here, with master's rule and at master's
	// place: before a project is loaded and before any session marker is armed.
	if( renderTracks && !outputGiven )
	{
		fprintf( stderr, "No output directory specified for rendertracks (use -o).\n" );
		return EXIT_FAILURE;
	}

	// A surround export is one whole-project file: per-track renders, stems and the mastering
	// candidates stay stereo, so asking for it there is refused rather than ignored.
	if( os.channelMode() == OutputSettings::ChannelMode::Surround && ( renderTracks || renderStems || mastering ) )
	{
		return usageError( "--channels surround is for \"render\" (one whole-project file); rendertracks, "
			"exportstems and master write stereo" );
	}

	// A render range is a PAIR: one end alone is a span with a missing side, and
	// it is refused here - before a project is loaded, before a child is spawned
	// and before a destination is opened - rather than rendering something the
	// caller did not ask for.
	if( ( renderRangeBegin >= 0 ) != ( renderRangeEnd >= 0 ) )
	{
		return usageError( "A render range needs BOTH --range-start and --range-end" );
	}
	if( renderRangeBegin >= 0 && renderRangeEnd <= renderRangeBegin )
	{
		return usageError( QString( "Empty render range: --range-start %1 is not before "
			"--range-end %2" ).arg( renderRangeBegin ).arg( renderRangeEnd ) );
	}

	ConfigManager::inst()->loadConfigFile(configFile);

	// Stem output is known from the CLI arguments. Validate it before arming the
	// session markers or starting the engine, since this is a normal refusal.
	if (renderStems)
	{
		if (!outputGiven)
		{
			return usageError( "exportstems needs an output directory (-o <dir>)" );
		}
		if (!QDir().mkpath( renderOut ))
		{
			return usageError( QString( "Could not create output directory %1" ).arg( renderOut ) );
		}
	}

	// Install the local crash reporter as soon as the user's working directory
	// is known.  It writes ONE bounded text file and dies exactly as the
	// process would have without it; the next launch offers the file.  There is
	// no upload, no network and no telemetry anywhere in this path (see
	// include/CrashReporter.h and docs/CRASH-REPORTER.md).
	// A child this binary started of itself (a render, a bounce, a freeze) shares its parent's
	// working directory and is not a session of its own: it keeps the crash handler, and neither
	// module's marker is read, written or unlinked by it (SelfProcess.h).
	const bool ownSession = !isSelfChild();
	crashreporter::install( ConfigManager::inst()->workingDir().toStdString() );
	if( ownSession )
	{
		crashreporter::beginSession();
		// Name the modules in the previous run's report (if it has raw frames) BEFORE
		// anything offers it: the post-processing step of Q050-224.3, off the signal.
		crashreporter::resolvePendingReport();
	}
	// Safe-start mode's crash marker, read and rewritten in the same place and for
	// the same reason: the working directory is known here, and the marker has to
	// be on disk before anything can die (feature row 77, board task #666).
	if( ownSession ) { safestart::install( ConfigManager::inst()->workingDir().toStdString() ); }
	safestart::beginSession();
	announceSafeStart( false );
	// Core-only runs have no later GUI startup point, so make their offer here.
	// GUI runs keep the suspect latched and offer once after GuiApplication exists.
	if( coreOnly )
	{
		offerCrashQuarantineIfNamed( false );
	}
	if( coreOnly && ownSession && crashreporter::hasPendingReport() )
	{
		// A headless run (render / --run-script) cannot show a dialog; offer
		// the report on stderr instead, and treat that as the one offer so
		// every later render does not repeat it.  The file itself stays put so
		// it can still be attached by hand.
		fprintf( stderr, "A crash report from an earlier session is pending: %s\n",
			crashreporter::pendingReportPath().c_str() );
		crashreporter::acknowledgePendingReport();
	}

	// set language
	QString pos = ConfigManager::inst()->value( "app", "language" );
	if( pos.isEmpty() )
	{
		pos = QLocale::system().name().left( 2 );
	}

	// load actual translation for LMMS
	loadTranslation( pos );

	// load translation for Qt-widgets/-dialogs
#ifdef QT_TRANSLATIONS_DIR
	// load from the original path first
	loadTranslation(QString("qt_") + pos, QT_TRANSLATIONS_DIR);
#endif
	// override it with bundled/custom one, if exists
	loadTranslation(QString("qt_") + pos, ConfigManager::inst()->localeDir());

#if _POSIX_C_SOURCE >= 1 || _XOPEN_SOURCE || _POSIX_SOURCE
	struct sigaction sa;
	sa.sa_handler = SIG_IGN;
	sa.sa_flags = SA_SIGINFO;
	if ( sigemptyset( &sa.sa_mask ) )
	{
		fprintf( stderr, "Signal initialization failed.\n" );
	}
	if ( sigaction( SIGPIPE, &sa, nullptr ) )
	{
		fprintf( stderr, "Signal initialization failed.\n" );
	}
#endif

	bool destroyEngine = false;

	// Opt-in agent control surface (SPEC A12). The socket is started before the
	// engine so that a client can connect and probe (control.ping) while the
	// instance is still initialising; commands that need the model return the
	// typed 'busy' refusal until Engine::init() has run.
	std::unique_ptr<ControlServer> controlServer;
	if( !controlSocket.isEmpty() )
	{
		ControlRegistry* registry = ControlRegistry::instance();
		controlServer = std::make_unique<ControlServer>( registry );
		QString controlError;
		if( !controlServer->listen( controlSocket, &controlError ) )
		{
			fprintf( stderr, "control socket: %s\n", controlError.toUtf8().constData() );
			crashreporter::endSession();
			safestart::endSession();
			return EXIT_FAILURE;
		}
		printf( "control socket listening on %s\n", controlSocket.toUtf8().constData() );
		fflush( stdout );
	}

	// if we have an output file for rendering, just render the song
	// without starting the GUI
	if( !renderOut.isEmpty() )
	{
		Engine::init( true );
		destroyEngine = true;

		printf( "Loading project...\n" );
		Engine::getSong()->loadProject( fileToLoad );
		crashreporter::setProjectPath(
			Engine::getSong()->projectFileName().toStdString() );
		safestart::setProjectPath(
			Engine::getSong()->projectFileName().toStdString() );
		if( Engine::getSong()->isEmpty() )
		{
			printf("The project %s is empty, aborting!\n", fileToLoad.toUtf8().constData() );
			crashreporter::endSession();
			safestart::endSession();
			exit( EXIT_FAILURE );
		}
		printf( "Done\n" );

		QString captureError;
		if( captureChannelId >= 0 && !busfreeze::armCapture( *Engine::mixer(), captureChannelId, &captureError ) )
		{
			fprintf( stderr, "Render refused: %s\n", captureError.toUtf8().constData() );
			crashreporter::endSession();
			safestart::endSession();
			exit( EXIT_FAILURE );
		}

		// 0.5.0 F7: what the master's format and the file format allow is known now that the
		// project is loaded; a surround export they cannot carry is refused before a file opens.
		const QString surroundRefusal = surroundexport::refusal( os, eff == ProjectRenderer::ExportFileFormat::Wave );
		if( !surroundRefusal.isEmpty() )
		{
			fprintf( stderr, "Render refused: %s\n", surroundRefusal.toUtf8().constData() );
			crashreporter::endSession();
			safestart::endSession();
			exit( EXIT_FAILURE );
		}

		Engine::getSong()->setExportLoop( renderLoop );
		Engine::getSong()->setLoopRenderCount( renderLoopRepeats );

		// The RANGE, when one was asked for. It rides the engine's own bounded
		// render rather than a second renderer: the timeline's loop points are
		// the span and Song::setRenderBetweenMarkers turns startExport into
		// "render exactly [loopBegin, loopEnd)" - the path the GUI's "render
		// between loop markers" checkbox has always driven. Two consequences
		// worth stating where the code is: the span is rendered EXACTLY (no
		// tail bar is added - a selection render is the selection), and the loop
		// points are set in THIS process only, which is a headless render child
		// that then exits, never the session a caller is editing.
		if( renderRangeBegin >= 0 )
		{
			auto& timeline = Engine::getSong()->getTimeline( Song::PlayMode::Song );
			timeline.setLoopPoints( TimePos( renderRangeBegin ), TimePos( renderRangeEnd ) );
			Engine::getSong()->setRenderBetweenMarkers( true );
			printf( "Rendering ticks %d to %d\n", renderRangeBegin, renderRangeEnd );
		}

		if( mastering )
		{
			// Offline: ONE project render, then every candidate branches off it.
			// The job runs on this thread; the render runs on ProjectRenderer's.
			// Nothing here is reachable from the audio callback.
			MasteringJob job( os, eff, renderOut, MasteringJob::defaultCandidates() );
			job.setRunChoices( masteringGenre, masteringDeliveryTarget );
			QString error;
			if( job.run( &error ) )
			{
				printMasteringReport( job );
				// The machine-readable half of this action, when the caller asked
				// for it: the control surface's mastering.run reads this document
				// back instead of parsing the printed table. A run that measured
				// everything but could not write the report is a FAILURE, not a
				// silent success - the caller that asked for a file did not get
				// one.
				if( !masteringReportPath.isEmpty() &&
						!writeMasteringReport( job, masteringReportPath, &error ) )
				{
					fprintf( stderr, "master: %s\n", error.toUtf8().constData() );
					headlessExitCode = EXIT_FAILURE;
				}
			}
			else
			{
				fprintf( stderr, "master: %s\n", error.toUtf8().constData() );
				headlessExitCode = EXIT_FAILURE;
			}
			QTimer::singleShot( 0, qApp, &QCoreApplication::quit );
		}
		else
		{
			// when rendering multiple tracks, renderOut is a directory
			// otherwise, it is a file, so we need to append the file extension
			if ( !renderTracks && !renderStems )
			{
				renderOut = baseName( renderOut ) +
					ProjectRenderer::getFileExtensionFromFormat(eff);
			}

			// create renderer
			auto r = new RenderManager(os, eff, renderOut);
			// A render that produced no output file at all (a destination that cannot
			// be opened, a full disk) or one it could not write completely is a FAILED
			// render: the CLI's exit code is how a script watching this process sees
			// it, and the manager keeps the reason. Connected before the quit() below,
			// so the verdict is recorded while the event loop is still running.
			QObject::connect( r, &RenderManager::finished, QCoreApplication::instance(),
				[r, &headlessExitCode]()
				{
					if( r->hasWriteError() )
					{
						const QString why = r->renderError();
						fprintf( stderr, "render: %s\n", qUtf8Printable(
								why.isEmpty() ? QStringLiteral( "the export failed" ) : why ) );
						headlessExitCode = EXIT_FAILURE;
					}
				} );
			QCoreApplication::instance()->connect( r,
					SIGNAL(finished()), SLOT(quit()));

			// timer for progress-updates
			auto t = new QTimer(r);
			r->connect( t, SIGNAL(timeout()),
					SLOT(updateConsoleProgress()));
			t->start( 200 );

			if( profilerOutputFile.isEmpty() == false )
			{
				Engine::audioEngine()->profiler().setOutputFile( profilerOutputFile );
			}

			// start now!
			if ( renderStems )
			{
				StemExportOptions stemOptions;
				stemOptions.tailBars = stemTailBars;
				r->exportStems( stemOptions );
			}
			else if ( renderTracks )
			{
				r->renderTracks();
			}
			else
			{
				r->renderProject();
			}
		}
	}
	else if( !scriptFile.isEmpty() )
	{
		Engine::init( true );
		destroyEngine = true;

		if( !fileToLoad.isEmpty() )
		{
			Engine::getSong()->loadProject( fileToLoad );
			crashreporter::setProjectPath(
				Engine::getSong()->projectFileName().toStdString() );
			safestart::setProjectPath(
				Engine::getSong()->projectFileName().toStdString() );
		}

		QString error;
		// This action's contract is the script's LuaLog output on stdout (see
		// printHelp). The engine's console streams the same lines onto Qt's
		// message log, so leaving it on would emit every line twice.
		ScriptConsole::setEnabled( false );
		const auto result = ScriptEngine::instance()->runFile( scriptFile, &error );
		ScriptEngine::instance()->processCommands();

		for( const QString& line : ScriptEngine::instance()->takeLogMessages() )
		{
			printf( "%s\n", line.toUtf8().constData() );
		}
		if( result != ScriptEngine::RunResult::Ok )
		{
			fprintf( stderr, "lua: %s\n", error.toUtf8().constData() );
			headlessExitCode = EXIT_FAILURE;
		}

		QTimer::singleShot( 0, qApp, &QCoreApplication::quit );
	}
	else if( lmms::isEngineServe() )
	{
		// Serve mode: the engine, the control server above and the event loop below - no GuiApplication.
		QString serveError;
		if( !engineserve::start( { controlSocket, fileToLoad, fileToImport }, &serveError ) )
		{
			fprintf( stderr, "\n%s\n\nTry \"%s --help\" for more information.\n\n",
				serveError.toUtf8().constData(), argv[0] );
			crashreporter::endSession();
			safestart::endSession();
			return EXIT_FAILURE;
		}
		destroyEngine = true;
	}
	else if( headlessControlSocket )
	{
		// Cluster 502: a --control-socket start with no display to build
		// a GUI on. coreOnly already made the application a
		// QCoreApplication above; here the engine starts core-only
		// (the Dummy devices, as render/--run-script) instead of
		// GuiApplication, and serves project commands over the socket
		// that is already listening. Interface commands refuse typed
		// ("requires an interface") through their own guards.
		Engine::init( true );
		destroyEngine = true;

		loadHeadlessControlProject( fileToLoad, fileToImport, exitAfterImport );
	}
	else // otherwise, start the GUI
	{
		using namespace lmms::gui;

		new GuiApplication();

		// GuiApplication may have just created the working directory after the
		// first-run prompt, so give the crash reporter another chance to attach
		// to it; if the directory already existed this is a re-point, and if it
		// still does not exist the reporter stays off for this session.
		crashreporter::install( ConfigManager::inst()->workingDir().toStdString() );
		if( ownSession ) { crashreporter::beginSession(); }
		// Safe-start mode's marker, for the reason above and with the same
		// lifecycle: beginSession() reads what the last run left and writes this
		// session's own marker (feature row 77, board task #666).
		if( ownSession ) { safestart::install( ConfigManager::inst()->workingDir().toStdString() ); }
		safestart::beginSession();

		// Offer a crash report written by a previous session, if one is
		// pending - the box only where a human can answer it (see
		// offerPendingCrashReport above, which is also where the unattended
		// offer goes). The offer is made once (acknowledging keeps the file).
		offerPendingCrashReport();
		// Q050-049: the marker may name the plug-in that killed the last run;
		// offer to quarantine exactly that file (a prompt for a human, one
		// stderr line plus safestart.get_state for an unattended run).
		offerCrashQuarantineIfNamed( true );

		// re-intialize RNG - shared libraries might have srand() or
		// srandom() calls in their init procedure
		srand( getpid() + time( 0 ) );

		// recover a file?
		QString const recoveryFile = ConfigManager::inst()->recoveryFile();

		// A recovery file is offered only when it is THIS session's. Upstream
		// offers any recover.mmp, so a stale file left by an unrelated project is
		// offered forever (and suppresses "open last project" until discarded),
		// and an explicit project named on the command line is hijacked by a
		// recovery of something else. decideRecovery() is the whole rule, as a
		// pure function, unit-tested headless in tests/src/core/ProjectRecoveryTest.cpp.
		const ProjectRecovery::RecoveryInfo recovery =
				ProjectRecovery::readRecoveryInfo( recoveryFile );
		const ProjectRecovery::RecoveryDecision recoveryDecision =
				ProjectRecovery::decideRecovery( recovery, fileToLoad );
		const bool recoveryFilePresent = recoveryDecision.offered();
		const bool autoSaveEnabled =
			ConfigManager::inst()->value( "ui", "enableautosave" ).toInt();

		// Say why a recovery file that IS on disk was not offered, so a report can
		// show it instead of describing a dialog that never appeared.
		if( recovery.fileExists && !recoveryFilePresent )
		{
			fprintf( stderr, "zene: not offering recovery file %s: %s\n",
					recoveryFile.toUtf8().constData(),
					recoveryDecision.detail.toUtf8().constData() );
		}

		if( recoveryFilePresent && lmms::isUnattendedRun() )
		{
			// A modal here runs BEFORE app->exec(): in an unattended run
			// (--control-socket, or no display at all) nobody can click it, so
			// the instance would never become ready (task #625).  Take the
			// box's own default button - "Recover", the non-destructive answer
			// - and say so on stderr.
			fileToLoad = recoveryFile;
			getGUI()->mainWindow()->setSession( MainWindow::SessionState::Recover );
			fprintf( stderr, "main: unattended run: recovering %s without the "
				"\"Project recovery\" prompt (the prompt's default answer)\n",
				recoveryFile.toUtf8().constData() );
			fflush( stderr );
		}
		else if( recoveryFilePresent )
		{
			QMessageBox mb;
			mb.setWindowTitle( MainWindow::tr( "Project recovery" ) );
			// Name the project the recovery actually belongs to. Upstream's dialog
			// says "the project of this session", which a user cannot check. The
			// paragraph is built by ProjectRecovery::recoveryProjectParagraph,
			// which treats the label as the file name it is rather than as markup
			// in the dialog's rich text.
			mb.setText( QString(
				"<html>"
				"<p style=\"margin-left:6\">%1</p>"
				"<table cellpadding=\"3\">"
				"  <tr>"
				"    <td><b>%2</b></td>"
				"    <td>%3</td>"
				"  </tr>"
				"  <tr>"
				"    <td><b>%4</b></td>"
				"    <td>%5</td>"
				"  </tr>"
				"</table>"
				"</html>" ).arg(
				MainWindow::tr( "There is a recovery file present. "
					"It looks like the last session did not end "
					"properly or another instance of Zene Studio is "
					"already running. Do you want to recover the "
					"project of this session?" ),
				MainWindow::tr( "Recover" ),
				MainWindow::tr( "Recover the file. Please don't run "
					"multiple instances of Zene Studio when you do this." ),
				MainWindow::tr( "Discard" ),
				MainWindow::tr( "Launch a default session and delete "
					"the restored files. This is not reversible." )
							) + ProjectRecovery::recoveryProjectParagraph(
								recoveryDecision.projectLabel,
								MainWindow::tr( "Project it belongs to: %1" ),
								MainWindow::tr( "It is a project that has not "
									"been saved yet." ) ) );

			mb.setIcon( QMessageBox::Warning );
			mb.setWindowIcon( embed::getIconPixmap( "icon_small" ) );
			mb.setWindowFlags( Qt::WindowCloseButtonHint );

			// setting all buttons to the same roles allows us
			// to have a custom layout
			auto discard = mb.addButton(MainWindow::tr("Discard"), QMessageBox::AcceptRole);
			auto recover = mb.addButton(MainWindow::tr("Recover"), QMessageBox::AcceptRole);

			// have a hidden exit button
			auto exit = mb.addButton("", QMessageBox::RejectRole);
			exit->setVisible(false);

			// set icons
			recover->setIcon( embed::getIconPixmap( "recover" ) );
			discard->setIcon( embed::getIconPixmap( "discard" ) );

			mb.setDefaultButton( recover );
			mb.setEscapeButton( exit );

			mb.exec();
			if( mb.clickedButton() == discard )
			{
				getGUI()->mainWindow()->sessionCleanup();
			}
			else if( mb.clickedButton() == recover ) // Recover
			{
				fileToLoad = recoveryFile;
				getGUI()->mainWindow()->setSession( MainWindow::SessionState::Recover );
			}
			else // Exit
			{
				crashreporter::endSession();
				safestart::endSession();
				return EXIT_SUCCESS;
			}
		}

		// first show the Main Window and then try to load given file

		// [Settel] workaround: showMaximized() doesn't work with
		// FVWM2 unless the window is already visible -> show() first
		getGUI()->mainWindow()->show();
		if( fullscreen )
		{
			// 0.5.0 theme 22: where the user left it (ui/main.geometry), else maximised as before. An
			// unattended run keeps the old start and never reads the user's place.
			if (isUnattendedRun()) { getGUI()->mainWindow()->showMaximized(); }
			else { gui::mainwindowgeometry::showRestored(getGUI()->mainWindow()); }
		}

		// Safe-start's offer, now that there is a window to carry it: a non-modal
		// notice on the main window, on screen while the project below loads - the
		// load its "Load Plug-ins Anyway" answer changes.
		announceSafeStart( true );

		// Handle macOS-style FileOpen QEvents
		QString queuedFile = static_cast<MainApplication *>( app )->queuedFile();
		if ( !queuedFile.isEmpty() ) {
			fileToLoad = queuedFile;
		}

		if( !fileToLoad.isEmpty() )
		{
			if( fileToLoad == recoveryFile )
			{
				Engine::getSong()->createNewProjectFromTemplate( fileToLoad );
			}
			else
			{
				Engine::getSong()->loadProject( fileToLoad );
				// Set the hint here as well as at the end of the block: a
				// modal dialog raised during the load (missing plugins, for
				// instance) can leave the process sitting before the later
				// call, and a crash at that moment should still name the file.
				crashreporter::setProjectPath(
					Engine::getSong()->projectFileName().toStdString() );
				safestart::setProjectPath(
					Engine::getSong()->projectFileName().toStdString() );
			}
		}
		else if( !fileToImport.isEmpty() )
		{
			ImportFilter::import( fileToImport, Engine::getSong() );
			if( exitAfterImport )
			{
				crashreporter::endSession();
				safestart::endSession();
				return EXIT_SUCCESS;
			}
		}
		// Safe start (cluster gui-1211): this launch runs safe, so the project
		// it loads is the one the crashed session had open - the marker's
		// project (include/SafeStart.h: "loads the project with THIRD-PARTY
		// PLUGIN INSTANCES SKIPPED"). The open-last-project preference must
		// not gate it: with the preference off the crashed session's project
		// was named in the notice and then a default project opened instead.
		// An explicit file, an import, a queued file and an offered recovery
		// all outrank it (they are the branches above and in the condition),
		// and a marker naming a missing file or a template falls through to
		// the preference exactly as the recent-projects branch does. An
		// acknowledged crash is not a safe start, so it never forces the
		// reopen.
		else if( safestart::safeStartActive() &&
			!safestart::lastSession().projectPath.empty() &&
			!recoveryFilePresent )
		{
			const QString crashedProject = QString::fromStdString(
				safestart::lastSession().projectPath );
			const QFileInfo crashedFile( crashedProject );

			if( crashedFile.exists() &&
				crashedFile.suffix().toLower() != "mpt" )
			{
				Engine::getSong()->loadProject( crashedProject );
			}
			else if( ConfigManager::inst()->
					value( "app", "openlastproject" ).toInt() &&
				!ConfigManager::inst()->
					recentlyOpenedProjects().isEmpty() )
			{
				QString f = ConfigManager::inst()->
						recentlyOpenedProjects().first();
				QFileInfo recentFile( f );

				if ( recentFile.exists() &&
					recentFile.suffix().toLower() != "mpt" )
				{
					Engine::getSong()->loadProject( f );
				}
				else
				{
					Engine::getSong()->createNewProject();
				}
			}
			else
			{
				Engine::getSong()->createNewProject();
			}
		}
		// If enabled, open last project if there is one. Else, create
		// a new one.
		else if( ConfigManager::inst()->
				value( "app", "openlastproject" ).toInt() &&
			!ConfigManager::inst()->
				recentlyOpenedProjects().isEmpty() &&
				!recoveryFilePresent )
		{
			QString f = ConfigManager::inst()->
					recentlyOpenedProjects().first();
			QFileInfo recentFile( f );

			if ( recentFile.exists() &&
				recentFile.suffix().toLower() != "mpt" )
			{
				Engine::getSong()->loadProject( f );
			}
			else
			{
				Engine::getSong()->createNewProject();
			}
		}
		else
		{
			Engine::getSong()->createNewProject();
		}

		// Keep the crash reporter's "project that was open" hint current: set
		// it for whatever was just loaded, then follow later changes (Open,
		// Save As, New) so a crash names the file the user was working on.
		crashreporter::setProjectPath(
			Engine::getSong()->projectFileName().toStdString() );
		// The safe-start marker carries the same hint, so a crash names the file
		// the user was working on in the next launch's report as well.
		safestart::setProjectPath(
			Engine::getSong()->projectFileName().toStdString() );
		QObject::connect( Engine::getSong(), &Song::projectFileNameChanged,
			Engine::getSong(),
			[](){ crashreporter::setProjectPath(
				Engine::getSong()->projectFileName().toStdString() );
				safestart::setProjectPath(
					Engine::getSong()->projectFileName().toStdString() ); } );

		// Q050-046: offer the takes an abnormal exit left (only when record.recovery_get_state lists any).
		gui::offerRecordingRecoveryAtStartup( gui::getGUI()->mainWindow() );

		// Finally we start the auto save timer and also trigger the
		// autosave one time as recover.mmp is a signal to possible other
		// instances of LMMS.
		if( autoSaveEnabled )
		{
			gui::getGUI()->mainWindow()->autoSaveTimerReset();
		}
	}

	// The application is fully constructed and the initial project exists: from
	// here the agent surface may drive the model (before this point every
	// command returns the typed 'busy' refusal). Unconditional: the interface's own actions
	// reach the same registry (Q050-212), and without a socket nothing else would ever open it.
	ControlRegistry::setReady( true );
	if( controlServer )
	{
		// A client may have asked to quit before startup finished (the socket is
		// up first, by design). Apply it now that the normal shutdown path - and
		// the main event loop - actually exist (task #626).
		ControlRegistry::applyPendingQuit();
	}

	const int ret = app->exec();

	// The loop returned: the shutdown is doing its work, so disarm the
	// last-resort guard (it must only ever catch a shutdown that never returns).
	ControlRegistry::cancelShutdownGuard();

	// Unlink the control socket here rather than at the end of main: the shutdown
	// contract is "gone on exit", and this way it is gone before the engine
	// teardown, which the agent may be watching (task #626).
	if( controlServer )
	{
		controlServer->close();
	}

	// A clean exit: clear the "session was open" marker so the next launch
	// knows the difference between a crash and a deliberate quit.
	crashreporter::endSession();
	// ... and the safe-start marker with it: a clean exit is exactly what clears
	// it, so the next launch is a normal one (feature row 77, board task #666).
	safestart::endSession();

	// Join the audio device thread before anything is torn down. The GUI path never
	// reaches Engine::destroy() below (destroyEngine stays false for it, so the
	// engine is deliberately leaked to the process exit), and that left
	// AudioDummy::run() rendering while `delete app` and then main's return ran the
	// teardown: exit()'s static destructors freed
	// AudioEngineWorkerThread::workerThreads while the render thread was iterating
	// it in drainDeferredPlayHandleEdits() -> SIGSEGV in
	// QArrayDataPointer::reallocateAndGrow, fault_addr=0, exit status -11 and a
	// crash report after a clean "Shutting down..." (measured intermittently:
	// 2 of 8 ControlAbsentSocket runs, and only 1 of 5 in a later ctest round
	// despite MALLOC_PERTURB_=165 - which is why the pauseAtGuiExitSeam
	// synchronisation point below, not the crash, is the regression check;
	// gdb showed the main thread already inside libc exit()).
	Engine::stopAudioEngine();

	// ControlAbsentSocket seam: paused here (only when armed by the test) the
	// audio-stop ordering above can be inspected deterministically.
	pauseAtGuiExitSeam();

	delete app;

	if( destroyEngine )
	{
		Engine::destroy();
	}

	// ProjectRenderer::updateConsoleProgress() doesn't return line after render
	if( coreOnly && !lmms::isEngineServe() )
	{
		printf( "\n" );
	}

#ifdef LMMS_BUILD_WIN32
	// Cleanup console
	HWND hConsole = GetConsoleWindow();
	if (hConsole)
	{
		SendMessage(hConsole, WM_CHAR, (WPARAM)VK_RETURN, (LPARAM)0);
		FreeConsole();
	}
#endif


	NotePlayHandleManager::free();

	return headlessExitCode != EXIT_SUCCESS ? headlessExitCode : ret;
}
