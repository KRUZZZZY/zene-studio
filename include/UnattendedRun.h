/*
 * UnattendedRun.h - "can a human answer a dialog in this process?"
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

#ifndef LMMS_UNATTENDED_RUN_H
#define LMMS_UNATTENDED_RUN_H

#include <QByteArray>

#include "lmms_export.h"

namespace lmms
{

//! True when this process was started with --control-socket: the instance is
//! driven by an agent, so no modal dialog may be opened (SPEC-zene-studio.md
//! A13).  Set by main() while parsing the command line - before the GUI, the
//! engine or the command registry exist.
LMMS_EXPORT bool isAgentInstance();
LMMS_EXPORT void setAgentInstance(bool agent);

//! True when Qt runs on a platform with no display (offscreen/minimal/vnc).  Unlike
//! isUnattendedRun() this is false for a visible GUI started with --control-socket: a
//! command that "requires a display" (app.help, window.*) can open its window there.
LMMS_EXPORT bool hasNoDisplay();

//! True when nobody can answer a dialog in this process: it was started with
//! --control-socket, or Qt runs on a platform with no display
//! (offscreen/minimal/vnc, i.e. a CI run).  A QMessageBox::exec() /
//! QDialog::exec() here is a wait on a click that never comes: Qt keeps
//! dispatching events inside the dialog's nested loop, so the instance stays
//! alive, answers `control.ping` with `engine_ready:false`, and never becomes
//! usable (task #625, measured on the base commit 6b01b98eb).
LMMS_EXPORT bool isUnattendedRun();

//! True when Qt runs on a platform a window can be shown on (not offscreen/minimal/vnc), whether or not an
//! agent drives the instance. A command that declares `requires: display` needs this, not a person: an
//! agent instance on a real display can open a non-modal window (the Help Center); `human` is what keeps a
//! modal screen away from an agent.
LMMS_EXPORT bool hasDisplay();

//! True when this process is the engine alone (`zene --engine`, Q050-517): the control server and an
//! event loop over a QCoreApplication, with no interface of its own. It has no display by definition -
//! hasDisplay() is false and isUnattendedRun() is true whatever the desktop offers - because nothing
//! in such a process can put a pixel on one. Set by main() in its first parsing stage.
LMMS_EXPORT bool isEngineServe();
LMMS_EXPORT void setEngineServe(bool serve);

//! Q050-522: true when a served engine (`zene --engine --editors`) got a display its plug-in editors can open on: it
//! then runs a QApplication with no window but those editors, and hasDisplay() is true so `requires: display` lets
//! plugin.editor_* through (the other display commands refuse typed: there is no main window). False otherwise,
//! including every plain `--engine`. Set by engineserve::createApplication() before the registry exists.
LMMS_EXPORT bool isEngineServeEditors();
LMMS_EXPORT void setEngineServeEditors(bool editors);

//! What the headless control-socket start-up decision reads: whether
//! `--control-socket` was given, the display environment and the Qt
//! platform the user named (environment, or `-platform`/`--platform`).
struct ControlSocketStartup
{
	bool controlSocketGiven = false;
	QByteArray qpaPlatform;      //!< QT_QPA_PLATFORM as the user left it
	QByteArray display;          //!< DISPLAY (X11)
	QByteArray waylandDisplay;   //!< WAYLAND_DISPLAY
	QByteArray platformArgument; //!< the `-platform` value, empty when none was given
};

//! The start-up inputs of this process: its environment and @a argv.
LMMS_EXPORT ControlSocketStartup currentControlSocketStartup(int argc, const char* const* argv);

//! Whether a `--control-socket` start described by @a startup has no display
//! to build a GUI on: the socket was given, no displayless Qt platform was
//! named (offscreen/minimal/vnc start fine, as a GUI), and neither DISPLAY
//! nor WAYLAND_DISPLAY is set. Pure.
LMMS_EXPORT bool decideControlSocketHeadless(const ControlSocketStartup& startup);

//! The same decision for this process, from its environment and @a argv.
//! False where a GUI needs no display environment (Windows, macOS): there a
//! visible GUI started with `--control-socket` stays a visible GUI.
LMMS_EXPORT bool controlSocketStartsHeadless(int argc, const char* const* argv);

} // namespace lmms

#endif // LMMS_UNATTENDED_RUN_H
