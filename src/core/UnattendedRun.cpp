/*
 * UnattendedRun.cpp - "can a human answer a dialog in this process?"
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

#include "UnattendedRun.h"
#include "lmmsconfig.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QString>

namespace lmms
{

namespace
{

bool isHeadlessPlatformName(const QString& name)
{
	return name == QLatin1String("offscreen") || name == QLatin1String("minimal") ||
		name == QLatin1String("vnc");
}

//! True when a platform string (an environment value or a `-platform`
//! value, possibly a `;`-separated fallback list) names a displayless
//! platform Qt can start a GUI on without any display at all.
bool namesDisplaylessPlatform(const QByteArray& name)
{
	return name.contains("offscreen") || name.contains("minimal") || name.contains("vnc");
}

//! True when Qt is on a platform with no display a human could click on.
//! Both sources are consulted: QT_QPA_PLATFORM is set before an application
//! object exists (main() asks that early) and platformName() is authoritative
//! once it does.
bool s_engineServe = false;
bool s_engineServeEditors = false;

bool platformHasNoDisplay()
{
	// A served engine has no display unless it was started for editors and got one (Q050-522).
	if (s_engineServe && !s_engineServeEditors) { return true; }
	const QByteArray requested = qgetenv("QT_QPA_PLATFORM");
	if (namesDisplaylessPlatform(requested))
	{
		return true;
	}
	if (auto* guiApp = qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
	{
		return isHeadlessPlatformName(guiApp->platformName());
	}
	return false;
}

bool s_agentInstance = false;

} // namespace

bool isAgentInstance()
{
	return s_agentInstance;
}

void setAgentInstance(bool agent)
{
	s_agentInstance = agent;
}

bool isEngineServe()
{
	return s_engineServe;
}

void setEngineServe(bool serve)
{
	s_engineServe = serve;
}

bool isEngineServeEditors()
{
	return s_engineServeEditors;
}

void setEngineServeEditors(bool editors)
{
	s_engineServeEditors = editors;
}

bool hasNoDisplay()
{
	return platformHasNoDisplay();
}

bool isUnattendedRun()
{
	return s_agentInstance || platformHasNoDisplay();
}

bool hasDisplay()
{
	return !platformHasNoDisplay();
}

ControlSocketStartup currentControlSocketStartup(int argc, const char* const* argv)
{
	ControlSocketStartup startup;
	startup.qpaPlatform = qgetenv("QT_QPA_PLATFORM");
	startup.display = qgetenv("DISPLAY");
	startup.waylandDisplay = qgetenv("WAYLAND_DISPLAY");
	for (int i = 1; i < argc; ++i)
	{
		const QByteArray arg(argv[i]);
		if (arg == "--control-socket")
		{
			startup.controlSocketGiven = true;
			if (i + 1 < argc) { ++i; } // the socket path is its value, never an option
		}
		else if (arg == "-platform" || arg == "--platform")
		{
			if (i + 1 < argc) { startup.platformArgument = argv[++i]; }
		}
		else if (arg.startsWith("-platform="))
		{
			startup.platformArgument = arg.mid(qstrlen("-platform="));
		}
		else if (arg.startsWith("--platform="))
		{
			startup.platformArgument = arg.mid(qstrlen("--platform="));
		}
	}
	return startup;
}

bool decideControlSocketHeadless(const ControlSocketStartup& startup)
{
	if (!startup.controlSocketGiven) { return false; }
	// The `-platform` argument is Qt's own override of the environment.
	const QByteArray& platform = !startup.platformArgument.isEmpty()
		? startup.platformArgument : startup.qpaPlatform;
	// A named displayless platform (offscreen/minimal/vnc, alone or as a
	// fallback in a list) starts a GUI fine - that is how every headless
	// harness drives the window - so it is never forced core-only.
	if (namesDisplaylessPlatform(platform)) { return false; }
	return startup.display.isEmpty() && startup.waylandDisplay.isEmpty();
}

bool controlSocketStartsHeadless(int argc, const char* const* argv)
{
#if defined(LMMS_BUILD_WIN32) || defined(LMMS_BUILD_APPLE)
	Q_UNUSED(argc);
	Q_UNUSED(argv);
	return false;
#else
	return decideControlSocketHeadless(currentControlSocketStartup(argc, argv));
#endif
}

} // namespace lmms
