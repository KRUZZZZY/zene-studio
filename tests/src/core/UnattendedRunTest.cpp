/*
 * UnattendedRunTest.cpp - cluster 502: when a --control-socket start has no
 * display to build a GUI on and must go core-only instead
 *
 * Copyright (c) 2026 Zene Studio contributors
 *
 * This file is part of Zene Studio - https://github.com/KRUZZZZY/zene-studio
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either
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

/*! A `--control-socket` start with neither DISPLAY nor WAYLAND_DISPLAY set
 *  and no displayless Qt platform named must start without the GUI (QApplication
 *  on xcb/wayland aborts before the socket option is parsed); a start that
 *  names offscreen/minimal/vnc, or that has a display, keeps the GUI, and a
 *  start without the socket is never forced core-only. The decision is pure,
 *  so it is exercised here with no compositor and no display. */

#include <QtTest>

#include "UnattendedRun.h"
#include "lmmsconfig.h"

using namespace lmms;

namespace
{

ControlSocketStartup noDisplaySocket()
{
	ControlSocketStartup startup;
	startup.controlSocketGiven = true;
	return startup;
}

} // namespace

class UnattendedRunTest : public QObject
{
	Q_OBJECT

private slots:
	void aSocketStartWithNoDisplayGoesHeadless()
	{
		QVERIFY(decideControlSocketHeadless(noDisplaySocket()));
		// Naming a display platform does not conjure a display up.
		ControlSocketStartup xcb = noDisplaySocket();
		xcb.qpaPlatform = "xcb";
		QVERIFY(decideControlSocketHeadless(xcb));
		ControlSocketStartup wayland = noDisplaySocket();
		wayland.qpaPlatform = "wayland";
		QVERIFY(decideControlSocketHeadless(wayland));
	}

	void aSocketStartWithADisplayKeepsTheGui()
	{
		ControlSocketStartup x11 = noDisplaySocket();
		x11.display = ":0";
		QVERIFY(!decideControlSocketHeadless(x11));
		ControlSocketStartup wayland = noDisplaySocket();
		wayland.waylandDisplay = "wayland-0";
		QVERIFY(!decideControlSocketHeadless(wayland));
		// XWayland behind a Wayland session is a display too.
		wayland.display = ":0";
		QVERIFY(!decideControlSocketHeadless(wayland));
	}

	void aNamedDisplaylessPlatformKeepsTheGui()
	{
		// offscreen/minimal/vnc start a GUI with no display at all - every
		// headless harness drives the window that way - alone or as the
		// fallback of a platform list.
		for (const char* platform : {"offscreen", "minimal", "vnc", "xcb;offscreen"})
		{
			ControlSocketStartup startup = noDisplaySocket();
			startup.qpaPlatform = platform;
			QVERIFY2(!decideControlSocketHeadless(startup), platform);
		}
	}

	void thePlatformArgumentOverridesTheEnvironment()
	{
		ControlSocketStartup byArgument = noDisplaySocket();
		byArgument.qpaPlatform = "xcb";
		byArgument.platformArgument = "offscreen";
		QVERIFY(!decideControlSocketHeadless(byArgument));
		ControlSocketStartup forcedDisplay = noDisplaySocket();
		forcedDisplay.qpaPlatform = "offscreen";
		forcedDisplay.platformArgument = "xcb";
		QVERIFY(decideControlSocketHeadless(forcedDisplay));
	}

	void withoutTheSocketNothingIsForcedCoreOnly()
	{
		ControlSocketStartup bare;
		QVERIFY(!decideControlSocketHeadless(bare));
		bare.qpaPlatform = "xcb";
		QVERIFY(!decideControlSocketHeadless(bare));
	}

	void argvScanningFindsTheSocketAndThePlatform()
	{
		const char* plain[] = {"zene", "--control-socket", "/tmp/zene.sock"};
		const ControlSocketStartup scanned = currentControlSocketStartup(3, plain);
		QVERIFY(scanned.controlSocketGiven);
		QVERIFY(scanned.platformArgument.isEmpty());

		// The socket path is the option's value: a path that reads like
		// `-platform` must not be taken for the platform argument.
		const char* tricky[] = {"zene", "--control-socket", "-platform",
			"-platform", "offscreen"};
		const ControlSocketStartup trickyScanned = currentControlSocketStartup(5, tricky);
		QVERIFY(trickyScanned.controlSocketGiven);
		QCOMPARE(trickyScanned.platformArgument, QByteArray("offscreen"));

		const char* equals[] = {"zene", "--platform=offscreen", "--control-socket", "s"};
		QCOMPARE(currentControlSocketStartup(4, equals).platformArgument,
			QByteArray("offscreen"));
		const char* noSocket[] = {"zene", "song.mmpz"};
		QVERIFY(!currentControlSocketStartup(2, noSocket).controlSocketGiven);
	}

#if !defined(LMMS_BUILD_WIN32) && !defined(LMMS_BUILD_APPLE)
	//! The process-level step: with the display environment cleared and no
	//! displayless platform named, this process would start headless.
	void theStartupStepReadsTheEnvironment()
	{
		class EnvGuard
		{
		public:
			explicit EnvGuard(const char* name)
				: m_name(name), m_had(qEnvironmentVariableIsSet(name)), m_value(qgetenv(name)) {}
			~EnvGuard()
			{
				if (m_had) { qputenv(m_name, m_value); }
				else { qunsetenv(m_name); }
			}
			EnvGuard(const EnvGuard&) = delete;
			EnvGuard& operator=(const EnvGuard&) = delete;

		private:
			const char* m_name;
			bool m_had;
			QByteArray m_value;
		};
		const EnvGuard qpa("QT_QPA_PLATFORM");
		const EnvGuard display("DISPLAY");
		const EnvGuard waylandDisplay("WAYLAND_DISPLAY");
		const char* argv[] = {"zene", "--control-socket", "/tmp/zene.sock"};
		qunsetenv("QT_QPA_PLATFORM");
		qunsetenv("DISPLAY");
		qunsetenv("WAYLAND_DISPLAY");
		QVERIFY(controlSocketStartsHeadless(3, argv));

		qputenv("QT_QPA_PLATFORM", "offscreen");
		QVERIFY(!controlSocketStartsHeadless(3, argv));

		qunsetenv("QT_QPA_PLATFORM");
		qputenv("DISPLAY", ":0");
		QVERIFY(!controlSocketStartsHeadless(3, argv));

		const char* bare[] = {"zene"};
		qunsetenv("DISPLAY");
		QVERIFY(!controlSocketStartsHeadless(1, bare));
	}
#endif
};

QTEST_GUILESS_MAIN(UnattendedRunTest)
#include "UnattendedRunTest.moc"
