/*
 * SelfProcess.h - every child process this binary starts of ITSELF (a render, a stem export, a bounce, a
 *                 freeze, a mastering run) goes through here, so the child inherits the instance's --config.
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

#ifndef LMMS_SELF_PROCESS_H
#define LMMS_SELF_PROCESS_H

#include <QStringList>

#include "lmms_export.h"

class QProcess;

namespace lmms
{

/*! @a arguments plus the `-c <file>` the running instance was started with (controlInheritedConfigArguments), unless
 *  @a arguments already name a config. A child started without it does not run with a default config: in a build
 *  tree it adopts the tree's development config, whose working directory is the user's real one, and writes its
 *  session markers there - out of a sandboxed instance (Q050-513 for render.render; Rune W5 for render.stems,
 *  range.bounce, bounce in place and freeze, which still started without it). */
LMMS_EXPORT QStringList selfChildArguments(QStringList arguments);

//! Starts @a process as a child of this same binary with selfChildArguments(@a arguments). The ONE way the tree
//! starts itself: tests/self-exec-config-gate.py fails on any other start of QCoreApplication::applicationFilePath().
LMMS_EXPORT void startSelfChild(QProcess& process, const QStringList& arguments);

//! The renderer arguments a TOOL that starts this binary itself must pass (tools/mmpz-git's
//! MMPZ_GIT_RENDERER_ARGS): the inherited `-c <file>`, as one shell-quoted string; empty without --config.
LMMS_EXPORT QString selfChildConfigShellArguments();

} // namespace lmms

#endif // LMMS_SELF_PROCESS_H
