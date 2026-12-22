/*
 * EngineServe.cpp - the engine as a process of its own (`zene --engine`)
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
 */

#include "EngineServe.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include <QApplication>
#include <QCoreApplication>
#include <QSocketNotifier>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "ControlRegistry.h"
#include "CrashReporter.h"
#include "Engine.h"
#include "ImportFilter.h"
#include "PluginNativeEditor.h"
#include "PluginWindowPlatform.h"
#include "ProjectRecovery.h"
#include "SafeStart.h"
#include "Song.h"
#include "UnattendedRun.h"
#include "lmmsconfig.h"

#ifndef LMMS_BUILD_WIN32
#include <csignal>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace lmms::engineserve
{

namespace
{

//! The prompt the application asks ("create the working directory?") has nobody to answer it here, so
//! it takes the prompt's own default - yes - and says so, exactly as an unattended application start
//! does (GuiApplication's constructor, task #625).
void ensureWorkingDir()
{
	ConfigManager* config = ConfigManager::inst();
	if (config->hasWorkingDir()) { return; }
	const QString workingDir = config->workingDir();
	config->createWorkingDir();
	if (config->hasWorkingDir())
	{
		std::fprintf(stderr, "engine: working-directory path=%s state=created\n", qUtf8Printable(workingDir));
	}
	else
	{
		std::fprintf(stderr, "engine: working-directory-error path=%s reason=create-failed\n",
			qUtf8Printable(workingDir));
	}
	std::fflush(stderr);
}

//! The engine fell back to the dummy device: say so on the log, in the two lines the application's
//! unattended start writes (MainWindow::finalize) - the sentence control.ping reports, and the
//! structured line a log reader parses. There is nobody to show a dialog to.
void announceAudioDeviceFailure()
{
	const AudioEngine* audio = Engine::audioEngine();
	const QString requested = ConfigManager::inst()->value("audioengine", "audiodev");
	const bool known = AudioEngine::isAudioDevNameValid(requested);
	if (!audio->audioDevStartFailed() && known) { return; }
	std::fprintf(stderr, "engine: audio device setup failed: %s\n", qUtf8Printable(audio->audioDevStartReason()));
	std::fprintf(stderr, "engine: audio-device-setup backend=\"%s\" device_start_failed=%d name_known=%d "
		"device=\"%s\" (unattended run: no dialog, the engine continues)\n", qUtf8Printable(requested),
		audio->audioDevStartFailed() ? 1 : 0, known ? 1 : 0, qUtf8Printable(audio->audioDevName()));
	std::fflush(stderr);
}

void followProjectPath()
{
	const std::string path = Engine::getSong()->projectFileName().toStdString();
	crashreporter::setProjectPath(path);
	safestart::setProjectPath(path);
}

//! A recovery file that belongs to this launch is recovered without a prompt - the answer an
//! unattended application start gives (main(), task #625) - so the two ways of starting the same
//! engine cannot disagree about what a crash left behind. Returns the file to load, or empty.
QString recoveryToLoad(const QString& fileToLoad)
{
	const QString recoveryFile = ConfigManager::inst()->recoveryFile();
	const ProjectRecovery::RecoveryInfo info = ProjectRecovery::readRecoveryInfo(recoveryFile);
	const ProjectRecovery::RecoveryDecision decision = ProjectRecovery::decideRecovery(info, fileToLoad);
	if (decision.offered())
	{
		std::fprintf(stderr, "engine: recovering %s without a prompt (the prompt's default answer)\n",
			qUtf8Printable(recoveryFile));
		return recoveryFile;
	}
	if (info.fileExists)
	{
		std::fprintf(stderr, "engine: not offering recovery file %s: %s\n", qUtf8Printable(recoveryFile),
			qUtf8Printable(decision.detail));
	}
	return QString();
}

void loadInitialProject(const StartOptions& options)
{
	Song* song = Engine::getSong();
	const QString recovery = recoveryToLoad(options.fileToLoad);
	if (!recovery.isEmpty()) { song->createNewProjectFromTemplate(recovery); }
	else if (!options.fileToLoad.isEmpty()) { song->loadProject(options.fileToLoad); }
	else if (!options.fileToImport.isEmpty()) { ImportFilter::import(options.fileToImport, song); }
	else { song->createNewProject(); }

	followProjectPath();
	QObject::connect(song, &Song::projectFileNameChanged, song, [] { followProjectPath(); });
}

//! control.quit {save:true} is answered by MainWindow::closeEvent in the application. There is no
//! window here, so the save it promised is done as the event loop winds down. A failed save is said
//! on stderr: the reply to control.quit has already gone, and a silent loss is the worst outcome.
void saveOnQuit()
{
	Song* song = Engine::getSong();
	if (song == nullptr) { return; }
	const bool saveAnswer = ControlRegistry::quitPromptAnswer() == ControlRegistry::QuitPromptAnswer::Save;
	if (!quitShouldSave(ControlRegistry::quitPending(), saveAnswer, !song->projectFileName().isEmpty())) { return; }
	if (!song->guiSaveProject())
	{
		std::fprintf(stderr, "engine: control.quit save:true could NOT save %s\n",
			qUtf8Printable(song->projectFileName()));
		std::fflush(stderr);
	}
}

#ifndef LMMS_BUILD_WIN32
std::array<int, 2> s_signalFd = {-1, -1};

//! Async-signal-safe: one byte down a socket pair, read on the main thread by a QSocketNotifier.
void onTerminationSignal(int)
{
	const char byte = 1;
	const auto ignored = ::write(s_signalFd[0], &byte, sizeof(byte));
	static_cast<void>(ignored);
}

//! SIGTERM and SIGINT end a served engine the way control.quit {save:false} does: the normal quit,
//! with its bounded guard. A supervisor (a front end, systemd, a terminal's Ctrl+C) needs no socket
//! client to stop the process cleanly.
void installTerminationSignals(QCoreApplication* app)
{
	if (::socketpair(AF_UNIX, SOCK_STREAM, 0, s_signalFd.data()) != 0)
	{
		std::fprintf(stderr, "engine: could not create the signal socket pair; SIGTERM will not be clean\n");
		return;
	}
	auto* notifier = new QSocketNotifier(s_signalFd[1], QSocketNotifier::Read, app);
	QObject::connect(notifier, &QSocketNotifier::activated, app, [notifier] {
		notifier->setEnabled(false);
		std::fprintf(stderr, "engine: termination signal, quitting\n");
		std::fflush(stderr);
		ControlRegistry::requestQuit(ControlRegistry::QuitPromptAnswer::Discard);
	});
	std::signal(SIGTERM, onTerminationSignal);
	std::signal(SIGINT, onTerminationSignal);
}
#else
void installTerminationSignals(QCoreApplication*) {}
#endif

#ifndef LMMS_BUILD_WIN32
//! A connection to the unix socket at @a path; the Linux abstract namespace when @a abstract.
bool connectUnix(const QByteArray& path, bool abstract)
{
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	const std::size_t offset = abstract ? 1 : 0;
	if (static_cast<std::size_t>(path.size()) + offset >= sizeof(address.sun_path)) { return false; }
	std::memcpy(address.sun_path + offset, path.constData(), static_cast<std::size_t>(path.size()));
	const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + offset + static_cast<std::size_t>(path.size()));
	const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
	if (fd < 0) { return false; }
	const bool connected = ::connect(fd, reinterpret_cast<const sockaddr*>(&address), length) == 0;
	::close(fd);
	return connected;
}

//! A TCP connection to @a candidate inside @a timeoutMs.
bool connectWithin(const addrinfo* candidate, int timeoutMs)
{
	const int fd = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
	if (fd < 0) { return false; }
	::fcntl(fd, F_SETFL, O_NONBLOCK);
	bool connected = ::connect(fd, candidate->ai_addr, candidate->ai_addrlen) == 0;
	if (!connected && errno == EINPROGRESS)
	{
		pollfd wait{fd, POLLOUT, 0};
		int failure = 0;
		socklen_t size = sizeof(failure);
		connected = ::poll(&wait, 1, timeoutMs) == 1 && ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &failure, &size) == 0
			&& failure == 0;
	}
	::close(fd);
	return connected;
}

bool connectTcp(const QByteArray& host, int port)
{
	addrinfo hints{};
	hints.ai_socktype = SOCK_STREAM;
	addrinfo* found = nullptr;
	if (::getaddrinfo(host.constData(), QByteArray::number(port).constData(), &hints, &found) != 0) { return false; }
	bool connected = false;
	for (const addrinfo* candidate = found; candidate != nullptr && !connected; candidate = candidate->ai_next)
	{
		connected = connectWithin(candidate, 1000);
	}
	::freeaddrinfo(found);
	return connected;
}

//! The host and display number of @a display ("[host]:N[.screen]"); false when it is not that form.
bool splitDisplay(const QByteArray& display, QByteArray* host, int* number)
{
	const int colon = display.lastIndexOf(':');
	if (colon < 0) { return false; }
	*host = display.left(colon);
	QByteArray rest = display.mid(colon + 1);
	const int dot = rest.indexOf('.');
	if (dot >= 0) { rest = rest.left(dot); }
	bool ok = false;
	*number = rest.toInt(&ok);
	return ok && *number >= 0;
}
#endif // LMMS_BUILD_WIN32

//! Plain `--engine`'s application, after `--editors` found no display: the reason goes to stderr and control.ping.
QCoreApplication* coreWithoutEditors(int& argc, char** argv, const QString& reason)
{
	pluginwindow::setNoEditorsReason(QStringLiteral("zene --engine --editors started without editors: %1").arg(reason));
	std::fprintf(stderr, "engine: plug-in editors: off - %s\n", qUtf8Printable(reason));
	std::fflush(stderr);
	return new QCoreApplication(argc, argv);
}

} // namespace

EditorsDecision decideEditors(const DisplayEnvironment& environment)
{
	EditorsDecision decision;
	const QByteArray platform = environment.qpaPlatform.split(';').value(0).trimmed();
	if (environment.platformArgument)
	{
		decision.reason = QStringLiteral("-platform was given on the command line: with --editors, choose the platform "
			"with QT_QPA_PLATFORM=xcb instead");
	}
	else if (!platform.isEmpty() && platform != "xcb")
	{
		decision.reason = QStringLiteral("QT_QPA_PLATFORM=%1: plug-in editors embed only in X11 windows (Qt's xcb "
			"platform)").arg(QString::fromLocal8Bit(environment.qpaPlatform));
	}
	else if (environment.x11Display.isEmpty())
	{
		decision.reason = QStringLiteral("DISPLAY is not set: plug-in editors need an X server (XWayland on a Wayland "
			"desktop)");
	}
	else if (!environment.displayReachable)
	{
		decision.reason = QStringLiteral("no X server answers on DISPLAY=%1").arg(QString::fromLocal8Bit(environment.x11Display));
	}
	else
	{
		decision.editors = true;
		// Like the application on a Wayland desktop: editors go through XWayland, so the platform is xcb.
		if (platform.isEmpty()) { decision.qpaPlatform = QByteArrayLiteral("xcb"); }
	}
	return decision;
}

bool x11DisplayReachable(const QByteArray& display)
{
#ifdef LMMS_BUILD_WIN32
	Q_UNUSED(display)
	return false;
#else
	QByteArray host;
	int number = 0;
	if (!splitDisplay(display, &host, &number)) { return false; }
	if (host.startsWith('/')) { return connectUnix(display, false); }  // XQuartz's launchd socket is the whole name
	if (!host.isEmpty() && host != "unix") { return connectTcp(host, 6000 + number); }
	const QByteArray path = "/tmp/.X11-unix/X" + QByteArray::number(number);
	if (connectUnix(path, false)) { return true; }
#ifdef LMMS_BUILD_LINUX
	return connectUnix(path, true);
#else
	return false;
#endif
#endif
}

QCoreApplication* createApplication(int& argc, char** argv, bool editors)
{
	if (!editors) { return new QCoreApplication(argc, argv); }
#if defined(LMMS_BUILD_WIN32) || defined(LMMS_BUILD_APPLE)
	// The desktop session is the display there (unverified on hosted runners: Q050-524).
	EditorsDecision decision;
	decision.editors = true;
#else
	const pluginwindow::Session session = pluginwindow::currentSession(argc, argv);
	const EditorsDecision decision = decideEditors({session.qpaPlatform, session.x11Display, session.platformArgument,
		x11DisplayReachable(session.x11Display)});
	if (!decision.qpaPlatform.isEmpty()) { qputenv("QT_QPA_PLATFORM", decision.qpaPlatform); }
#endif
	if (!decision.editors) { return coreWithoutEditors(argc, argv, decision.reason); }
	auto* app = new QApplication(argc, argv);
	// The editors are the only windows: closing the last one must not end the engine.
	app->setQuitOnLastWindowClosed(false);
	setEngineServeEditors(true);
	if (const QString why = pluginwindow::editorUnavailableReason(); !why.isEmpty())
	{
		setEngineServeEditors(false);
		std::fprintf(stderr, "engine: plug-in editors: off - %s\n", qUtf8Printable(why));
	}
	else
	{
		std::fprintf(stderr, "engine: plug-in editors: on (window system %s, DISPLAY=%s)\n",
			qUtf8Printable(pluginwindow::windowSystemName()), qgetenv("DISPLAY").constData());
	}
	std::fflush(stderr);
	return app;
}

QString startRefusal(const StartOptions& options)
{
	if (options.controlSocket.isEmpty())
	{
		return QStringLiteral("--engine needs --control-socket <path>: with no interface, the control "
			"surface is the only way to reach or stop the engine");
	}
	if (!options.fileToLoad.isEmpty() && !options.fileToImport.isEmpty())
	{
		return QStringLiteral("--engine takes a project or --import, not both");
	}
	return QString();
}

bool quitShouldSave(bool quitPending, bool saveAnswer, bool hasProjectFile)
{
	return quitPending && saveAnswer && hasProjectFile;
}

bool start(const StartOptions& options, QString* error)
{
	const QString refusal = startRefusal(options);
	if (!refusal.isEmpty())
	{
		if (error != nullptr) { *error = refusal; }
		return false;
	}
	QCoreApplication* app = QCoreApplication::instance();

	ensureWorkingDir();
	// The directory may have just been created: give the crash reporter and the safe-start marker the
	// same second chance to attach that the application start gives them.
	crashreporter::install(ConfigManager::inst()->workingDir().toStdString());
	crashreporter::beginSession();
	safestart::install(ConfigManager::inst()->workingDir().toStdString());
	safestart::beginSession();

	// Not render-only: a served engine opens the configured audio and MIDI devices, as the application does.
	// A client that connects while the engine starts is answered (engine_ready:false, and why) rather
	// than left waiting: the application pumps events at each init step for its splash screen, and a
	// supervisor watching a served engine start needs the same honest answer.
	QObject::connect(Engine::inst(), &Engine::initProgress, app, [] { QCoreApplication::processEvents(); });
	Engine::init(false);
	if (!ConfigManager::inst()->value("app", "configured").toInt())
	{
		// The application's first start shows its setup dialog; nothing here can, and the config is
		// NOT marked configured, so the application still asks the first time a person starts it.
		std::fprintf(stderr, "engine: unattended run: skipping the first-run setup dialog; configure audio "
			"and MIDI in the --config file\n");
	}
	announceAudioDeviceFailure();
	loadInitialProject(options);

	QObject::connect(app, &QCoreApplication::aboutToQuit, app, [] { saveOnQuit(); });
	// Q050-522: editor windows go while their QApplication still exists; the engine (and the plug-ins that own
	// the editors) are destroyed after it.
	if (isEngineServeEditors())
	{
		QObject::connect(app, &QCoreApplication::aboutToQuit, app, [] { gui::PluginNativeEditor::closeAll(); });
	}
	installTerminationSignals(app);

	std::fprintf(stderr, "engine: serving on %s with no interface (pid %lld)\n",
		qUtf8Printable(options.controlSocket), static_cast<long long>(QCoreApplication::applicationPid()));
	std::fflush(stderr);
	return true;
}

} // namespace lmms::engineserve
